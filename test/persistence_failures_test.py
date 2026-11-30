"""REG-10 and P4N-10 failure injection at the persistence boundary."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.c").read_text()
LINKS = (ROOT / "src/links.c").read_text()


def extract(text, name):
    return re.search(rf"^\w[^\n]*\b{name}\([^;]*?\) \{{\n.*?^\}}", text, re.M | re.S)[0]


INVENTORY = r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include "inventory.h"
static int sync_fails;
static int test_fsync(int fd) { return sync_fails ? (errno = EIO, -1) : fsync(fd); }
#define fsync test_fsync
#include "inventory.c"
#undef fsync
#define INV_FILE "inventory.tsv"
typedef struct { char tid[10]; } title_t;
typedef struct {
    const char *title_id, *app_path, *dir, *game_ver, *ver;
    int has_patch, ndlc;
} title_info_t;
typedef struct { title_info_t info; } title_info_copy_t;
static struct { int dlc_mode; } g_cfg;
static int title_info_fp_copy(const char *root, const char *tid, uint64_t fp, const void *cfg,
                              const void *unused, title_info_copy_t *out, const void *metrics) {
    (void)fp; (void)cfg; (void)unused; (void)metrics;
    out->info = (title_info_t){tid, root, root, "1", "1", 0, 0};
    return 0;
}
static int installed_internally(const char *tid) { (void)tid; return 0; }
static int removed(const char *tid) { (void)tid; return 0; }
static int db_is_registered(const char *tid) { (void)tid; return 0; }
static int in_place(void) { return 1; }
static const char *dlc_mode_name(int mode) { (void)mode; return "external"; }
""" + extract(MAIN, "inventory_record_root") + r"""
int main(void) {
    const title_t incoming = {"CUSA99999"};
    const uint64_t fingerprint = 0;
    int registered = 0;
    assert(!mkdir(INV_FILE, 0700));
    assert(inventory_record_root("usb0", &incoming, &fingerprint, 1, "pending") < 0);
    struct stat st;
    assert(!stat(INV_FILE, &st) && S_ISDIR(st.st_mode) && !rmdir(INV_FILE));
    inv_list_t *list = inv_alloc();
    assert(list);
    for (int i = 0; i < INV_MAX; i++) {
        inv_entry_t e = {.source = "offline"};
        snprintf(e.title_id, sizeof(e.title_id), "CUSA%05d", i);
        assert(!inv_upsert(list, &e));
    }
    assert(!inv_save(list, INV_FILE));
    if (!inventory_record_root("usb0", &incoming, &fingerprint, 1, "pending"))
        registered++;
    assert(!registered && inv_load(list, INV_FILE) == INV_MAX);
    assert(!inv_find(list, incoming.tid) && !strcmp(inv_find(list, "CUSA00001")->source, "offline"));
    list->count = 1;
    assert(!inv_save(list, INV_FILE));
    sync_fails = 1;
    if (!inventory_record_root("usb0", &incoming, &fingerprint, 1, "pending"))
        registered++;
    assert(!registered && inv_load(list, INV_FILE) == 1);
    assert(!inv_find(list, incoming.tid) && !strcmp(inv_find(list, "CUSA00000")->source, "offline"));
    sync_fails = 0;
    assert(!inventory_record_root("usb0", &incoming, &fingerprint, 1, "pending"));
    assert(inv_load(list, INV_FILE) == 2 && inv_find(list, incoming.tid));
    inv_free(list);
}
"""

QUEUE = r"""
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static int close_fails;
static int test_fclose(FILE *f) {
    int rc = fclose(f);
    return close_fails ? (errno = EIO, -1) : rc;
}
#define fclose test_fclose
enum { S_QUEUED, S_RUNNING };
static const char *const k_states[] = {"queued", "running"};
typedef struct { int named; const char *name, *url; } volume_t;
typedef struct {
    int id, state, started, kind, locked, nvol;
    char error[64], dest[16], name[64], password[16];
    volume_t vol[1];
} ljob_t;
static int g_njobs = 1;
static char g_queue_path[PATH_MAX] = "state/queue";
static ljob_t g_jobs[] = {{.id = 1, .dest = "usb0", .name = "Game", .nvol = 1,
                           .vol = {{1, "Game.pkg", "https://example.invalid/game.pkg"}}}};
""" + extract(LINKS, "save_queue_locked") + r"""
#undef fclose
int main(void) {
    assert(save_queue_locked() < 0);
    assert(!mkdir("state", 0700));
    assert(!mkdir(g_queue_path, 0700));
    assert(save_queue_locked() < 0 && !rmdir(g_queue_path));
    FILE *old = fopen(g_queue_path, "w");
    assert(old && fputs("old queue\n", old) >= 0 && !fclose(old));
    close_fails = 1;
    assert(save_queue_locked() < 0);
    char line[100];
    old = fopen(g_queue_path, "r");
    assert(old && fgets(line, sizeof(line), old) && !strcmp(line, "old queue\n") && !fclose(old));
    close_fails = 0;
    assert(!save_queue_locked());
    FILE *saved = fopen(g_queue_path, "r");
    assert(saved && fgets(line, sizeof(line), saved) && strstr(line, "queued"));
    assert(fgets(line, sizeof(line), saved) && strstr(line, "example.invalid") && !fclose(saved));
}
"""

for name, source, extras in (("inventory", INVENTORY, ["src/mem.c"]), ("queue", QUEUE, [])):
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        file = directory / f"{name}_harness.c"
        file.write_text(source)
        exe = directory / name
        subprocess.run([os.environ.get("CC", "cc"), "-I", ROOT / "src", file,
                        *(ROOT / extra for extra in extras), "-o", exe], check=True)
        subprocess.run([exe], cwd=directory, check=True)
