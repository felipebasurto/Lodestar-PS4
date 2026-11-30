"""Host exercise of the production restore path (REST-8)."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / "src/main.c").read_text()
functions = []
for name in ("clean_name", "restore_pkg", "unlink_in", "restore_files"):
    functions.append(re.search(rf"^static [^\n]+ {name}\([^\n]*\) \{{.*?^\}}", src, re.M | re.S)[0])

harness = r"""
#include "origin.h"
#include "restore.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define RESTORED_LIST "state/restored.txt"
#define HOLD_DIR "internal"
static int exists(const char *path) { return access(path, F_OK) == 0; }
static void rm_tree(const char *p) { (void)p; }

static const char *drive_rel(const char *r, const char *p) { return p + strlen(r) + 1; }
"""
cases = r"""
static void put_byte(const char *path, int value) {
    FILE *f = fopen(path, "wb");
    assert(f && fputc(value, f) == value && !fclose(f));
}

static void put(const char *path) { put_byte(path, 'P'); }

int main(int argc, char **argv) {
    const char *game = "drive/ps4/CUSA00001";
    assert(argc == 2 && !mkdir("drive", 0700) && !mkdir("drive/ps4", 0700) && !mkdir(game, 0700));
    put("drive/ps4/CUSA00001/app.pkg");
    assert(!origin_add(game, "app.pkg", "base.pkg"));
    if (!strcmp(argv[1], "updates")) {
        assert(!mkdir("state", 0700));
        for (int i = 0; i < 3; i++) {
            char name[32];
            snprintf(name, sizeof(name), "original-%d.pkg", i);
            if (i)
                assert(!origin_archive_patch(game, 17));
            assert(!origin_add(game, "patch.pkg", name));
            put_byte("drive/ps4/CUSA00001/patch.pkg", 'A' + i);
        }
        int moved = 0, failed = 0;
        restore_files("drive", "CUSA00001", "Title", &moved, &failed, 1);
        assert(moved == 4 && failed == 0);
        for (int i = 0; i < 3; i++) {
            char name[32], path[64];
            snprintf(name, sizeof(name), "original-%d.pkg", i);
            snprintf(path, sizeof(path), "drive/%s", name);
            FILE *f = fopen(path, "rb");
            assert(f && fgetc(f) == 'A' + i && fgetc(f) == EOF && !fclose(f));
            assert(restored_has(RESTORED_LIST, name, 1));
        }
    }
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "restore.c").write_text(harness + "\n".join(functions) + cases)
    subprocess.run([os.environ.get("CC", "cc"), "-I", ROOT / "src", tmp / "restore.c",
                    ROOT / "src/origin.c", "-o", tmp / "restore"], check=True)
    results = []
    for case in ("updates",):
        (tmp / case).mkdir()
        results.append(subprocess.run([tmp / "restore", case], cwd=tmp / case).returncode)
    assert results == [0], results
