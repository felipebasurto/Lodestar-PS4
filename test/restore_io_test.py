"""Host exercise of the production restore path (REST-3 and REST-7)."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / "src/main.c").read_text()
functions = [re.search(r"^typedef enum \{ RESTORE_NONE,.*?restore_source_t;", src, re.M)[0]]
for name in ("clean_name", "restore_pkg", "unlink_in", "restore_open_dir", "restore_files", "folder_dlc_tids",
             "restore_candidate", "restore_on_connected_drive", "restore_unregister", "app_restore", "walk_skip"):
    functions.append(re.search(rf"^\w[^\n]*\b{name}\([^\n]*\) \{{.*?^\}}", src, re.M | re.S)[0])

harness = r"""
#include "origin.h"
#include "restore.h"
#include "pkg.h"
#include <fcntl.h>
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
#define NROOTS 1
#define MAX_TITLES 8
#define MAX_DLC_TIDS 8
#define TR(en, es) en
static const char *g_walk_root = "drive";
static int g_walk_restored = 1;
static char g_restore_tids[MAX_TITLES][10];
static int g_restore_all, g_restore_n, confirmed, detached = 1, remove_calls;
static struct { int organize, restore_batch; } g_cfg = {1, 5};
static int removed(const char *tid) {
    char path[64];
    snprintf(path, sizeof(path), "state/%s.removed", tid);
    return access(path, F_OK) == 0;
}
static int root_present(const char *path) { return access(path, F_OK) == 0; }
static void root_path(int index, char *path, size_t size) {
    (void)index;
    snprintf(path, size, "drive");
}
static int dbguard_halt_active(void) { return 0; }
static int panel_uninstall_held(const char *tid) { (void)tid; return 0; }
static int db_confirms_unregistered(const char *tid) { (void)tid; return confirmed; }
static void unmount_title(const char *tid, char (*ids)[10], int n) { (void)tid; (void)ids; (void)n; }
static int title_detached(const char *tid, char (*ids)[10], int n) {
    (void)tid; (void)ids; (void)n; return detached;
}
static int installed_internally(const char *tid) { (void)tid; return 0; }
static int app_remove(const char *tid, char *msg, size_t size) {
    (void)tid; (void)msg; (void)size; remove_calls++; return -1;
}
static void rm_tree(const char *p) { (void)p; }

static const char *drive_rel(const char *r, const char *p) { return p + strlen(r) + 1; }
"""
cases = r"""
static int exists(const char *p) { return access(p, F_OK) == 0; }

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
    if (!strcmp(argv[1], "exclusion")) {
        assert(restore_pkg("drive", game, "app.pkg", "unused", 1) == -1);
        assert(exists("drive/ps4/CUSA00001/app.pkg") && !exists("drive/base.pkg"));
        assert(!mkdir("state", 0700));
        assert(restore_pkg("drive", game, "app.pkg", "unused", 1) == 1);
        assert(exists("drive/base.pkg") && walk_skip("drive/base.pkg", 1));
    } else if (!strcmp(argv[1], "updates")) {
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
    } else {
        assert(!mkdir("state", 0700));
        put("drive/ps4/CUSA00001/patch.pkg");
        put("drive/updates");
        put("drive/downloaded-dlc");
        assert(!mkdir("drive/ps4/CUSA00001/addcont", 0700));
        assert(!mkdir("drive/ps4/CUSA00001/addcont/CUSA00001", 0700));
        assert(!mkdir("drive/ps4/CUSA00001/addcont/CUSA00001/DLC", 0700));
        put("drive/ps4/CUSA00001/addcont/CUSA00001/DLC/ac.pkg");
        assert(!origin_add(game, "addcont/CUSA00001/DLC/ac.pkg", "downloaded-dlc/dlc.pkg"));
        assert(!origin_add(game, "patch.pkg", "updates/patch.pkg"));
        int moved = 0, failed = 0;
        restore_files("drive", "CUSA00001", "Title", &moved, &failed, 1);
        assert(moved == 1 && failed == 2 && exists("drive/base.pkg"));
        char origin[128];
        assert(!origin_find(game, "patch.pkg", origin, sizeof(origin)) && !strcmp(origin, "updates/patch.pkg"));
        assert(!unlink("drive/updates") && !unlink("drive/downloaded-dlc"));
        char msg[256];
        assert(app_restore("CUSA00001", msg, sizeof(msg)) < 0);
        put("state/CUSA00001.removed");
        assert(!app_restore("CUSA00001", msg, sizeof(msg)) && g_restore_n == 1);
        assert(restore_unregister("drive", g_restore_tids[0]) < 0);
        confirmed = 1;
        detached = 0;
        assert(restore_unregister("drive", g_restore_tids[0]) < 0);
        detached = 1;
        assert(!restore_unregister("drive", g_restore_tids[0]) && !remove_calls);
        moved = failed = 0;
        restore_files("drive", "CUSA00001", "Title", &moved, &failed, 1);
        assert(moved == 2 && failed == 0 && exists("drive/updates/patch.pkg"));
        assert(exists("drive/downloaded-dlc/dlc.pkg") && origin_find(game, "patch.pkg", origin, sizeof(origin)) != 0);
        assert(restored_has(RESTORED_LIST, "updates/patch.pkg", 1));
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
    for case in ("exclusion", "origin", "updates"):
        (tmp / case).mkdir()
        results.append(subprocess.run([tmp / "restore", case], cwd=tmp / case).returncode)
    assert results == [0, 0, 0], results
