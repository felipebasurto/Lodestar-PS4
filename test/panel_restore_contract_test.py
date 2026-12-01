"""Exercised payload boundaries for PANEL-15, REG-6 and P4N-28."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.c").read_text()
VIEW = (ROOT / "panel-app/view.c").read_text()


def extract(text, name):
    return re.search(rf"^\w[^\n]*\b{name}\([^;]*?\) \{{.*?^\}}", text, re.M | re.S)[0]


COMMON = r"""
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "bootplan.h"
#include "restore.h"
#include "view.h"
#define TR(en, es) (spanish ? es : en)
#define NOTIFY_WARN 1
#define NOTIFY_READY 2
#define RESTORED_LIST "restored.txt"
#define STATE_DIR "."
#define SCAN_TRIG_RESTORE 1
#define NROOTS 3
#define MAX_TITLES 3
#define BATCH_QUIET 1
static int spanish, scans, query_rc, query_id, queued, warnings;
static uint32_t g_app_user, queued_user;
static char first_notice[256], last_notice[256], progress[48], g_inst_path[PATH_MAX];
static pthread_mutex_t g_inst_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t now;
static struct { int restore_batch; } g_cfg = {2};
static void scan_request_why(int hard, int trigger) { assert(!hard && trigger == SCAN_TRIG_RESTORE); scans++; }
static void notify(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(first_notice, sizeof(first_notice), fmt, ap);
    va_end(ap);
}
#define notify_detail notify /* panel only (P4N-9): same record */
static void notify_kind(int kind, const char *fmt, ...) {
    warnings += kind == NOTIFY_WARN;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_notice, sizeof(last_notice), fmt, ap);
    va_end(ap);
}
static int sceUserServiceGetForegroundUser(int32_t *user) {
    assert(*user == -1);
    *user = query_id;
    return query_rc;
}
static int dbguard_halt_active(void) { return 0; }
static uint64_t mono_ms(void) { return now; }
static int pkg_id_title(const char *path, char *tid, char *title, size_t n) {
    assert(!strcmp(path, "pending.pkg"));
    snprintf(tid, 10, "CUSA00001");
    snprintf(title, n, "Game");
    return 0;
}
static const char *pkg_url(const char *tid, const char *kind, const char *path, char *url, size_t n) {
    (void)tid; (void)kind; (void)url; (void)n;
    return path;
}
static int install_retry_next(char *out, size_t n) {
    (void)out; (void)n;
    return 0;
}
static const char *install_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}
static int staged_install_complete(const char *path, uint64_t copy_size) {
    (void)path; (void)copy_size;
    return 0;
}
static int install_retry_mark_path(const char *path, time_t when) {
    (void)path; (void)when;
    return 1;
}
static void install_retry_forget(const char *name) { (void)name; }
static int install_pkg(const char *path, const char *title, uint32_t user, char *msg, size_t n) {
    assert(!strcmp(path, "pending.pkg") && !strcmp(title, "Game"));
    assert(user == (query_rc ? g_app_user : 0x1b41e6e4u));
    queued++;
    queued_user = user;
    snprintf(msg, n, "queued");
    return 1;
}
static void activity_set(const char *phase, const char *drive, const char *title, const char *tid,
                         int done, int total, int group, int groups) {
    (void)phase; (void)title; (void)tid; (void)done; (void)total; (void)group; (void)groups;
    if (drive) snprintf(progress, sizeof(progress), "%s", drive);
}
static void activity_clear(void) {}
static int close_open_games(void) { return 0; }
static void wait_db_quiet(int quiet, int seconds) { (void)quiet; (void)seconds; }
static void pump_events(int ms) { (void)ms; }
static int restore_unregister(const char *root, const char *tid) { (void)root; (void)tid; return 0; }
static void restore_clear_state(const char *tid) { (void)tid; }
static int only_internal_moved;
static int write_file(const char *path, const void *data, size_t len, mode_t mode) {
    (void)mode;
    FILE *f = fopen(path, "w");
    assert(f && fwrite(data, 1, len, f) == len);
    return fclose(f);
}
static void restore_files(const char *root, const char *tid, const char *name, int *moved, int *failed, int remember) {
    (void)tid; (void)name; (void)remember;
    if (only_internal_moved && strcmp(root, "/data")) (*failed)++;
    else (*moved)++;
}
static int is_internal(const char *root) { return !strcmp(root, "/data"); }
static const char *tr(const panel_view *v, const char *en, const char *es) { return v->spanish ? es : en; }
"""
RESTORE_TYPES = re.search(r"typedef struct \{\n    char root\[PATH_MAX\], tid\[10\], name\[128\];\n\} restore_item_t;", MAIN)[0]
COLLECT = r"""
static int scenario;
static int restore_collect(char (*only)[10], int nonly, restore_item_t *items, int max) {
    (void)only; (void)nonly; (void)max;
    int n = scenario == 2 ? 2 : 1;
    for (int i = 0; i < n; i++) {
        snprintf(items[i].root, sizeof(items[i].root), "%s", i || scenario == 1 ? "/mnt/usb0" : "/data");
        snprintf(items[i].tid, sizeof(items[i].tid), "CUSA%05d", i + 1);
        snprintf(items[i].name, sizeof(items[i].name), "Game");
    }
    return n;
}
"""
CASES = r"""
static void put(const char *path) {
    FILE *f = fopen(path, "w");
    assert(f && !fclose(f));
}
int main(void) {
    char msg[256];
    for (spanish = 0; spanish < 2; spanish++) {
        scans = 0;
        assert(!app_restored_forget(msg, sizeof(msg)) && scans == 1);
        put(RESTORED_LIST);
        assert(!app_restored_forget(msg, sizeof(msg)) && scans == 2 && access(RESTORED_LIST, F_OK));
        assert(!mkdir(RESTORED_LIST, 0700));
        assert(app_restored_forget(msg, sizeof(msg)) < 0 && scans == 2 && !access(RESTORED_LIST, F_OK));
        assert(strstr(msg, spanish ? "No se pudo borrar" : "Could not clear"));
        assert(!rmdir(RESTORED_LIST));
        const char *internal = spanish ? "memoria interna" : "internal storage";
        for (scenario = 0; scenario < 3; scenario++) {
            run_restore(NULL, 0, 1);
            assert((strstr(first_notice, internal) != NULL) == (scenario != 1));
            assert((strstr(first_notice, "usb0") != NULL) == (scenario != 0));
            assert((strstr(last_notice, internal) != NULL) == (scenario != 1));
            assert((strstr(last_notice, "usb0") != NULL) == (scenario != 0));
            activity_info a = {.busy = 1, .done = 1, .total = 2};
            snprintf(a.phase, sizeof(a.phase), "restoring");
            snprintf(a.title, sizeof(a.title), "Game");
            snprintf(a.drive, sizeof(a.drive), "%s", progress);
            panel_view v = {.spanish = spanish, .activity = &a};
            format_activity_line(&v, msg, sizeof(msg));
            assert(strstr(msg, scenario == 0 ? internal : "usb0"));
            assert(!strcmp(action_name(&v, RESTORE), spanish ? "Restaurar archivos originales" : "Restore original files"));
        }
        scenario = 2;
        only_internal_moved = 1;
        run_restore(NULL, 0, 1);
        assert(strstr(last_notice, internal) && !strstr(last_notice, "usb0"));
        assert(access("CUSA00001.restore", F_OK) && !access("CUSA00002.restore", F_OK));
        game g = {.state = REMOVED, .restore_pending = 1};
        enum action actions[2];
        assert(available_actions(&g, 1, actions) == 1 && actions[0] == RESTORE);
        only_internal_moved = 0;
        run_restore(NULL, 0, 1);
        assert(access("CUSA00002.restore", F_OK));
    }
    put("pending.pkg");
    snprintf(g_inst_path, sizeof(g_inst_path), "pending.pkg");
    int before = warnings;
    query_rc = (int)0x80020001u;
    query_id = 0x1b41e6e4; /* stale but plausible ID supplied by a failed call */
    install_received();
    assert(!queued && *g_inst_path && !access("pending.pkg", F_OK) && warnings == before + 1);
    query_rc = (int)0x80960007u;
    now += 10000;
    install_received();
    assert(!queued && *g_inst_path && warnings == before + 1);
    query_rc = 0;
    query_id = 0;
    now += 10000;
    install_received();
    assert(!queued && *g_inst_path);
    query_id = 0x1b41e6e4;
    now += 10000;
    install_received();
    assert(queued == 1 && !*g_inst_path);
    install_received();
    assert(queued == 1);

    /* REG-6: the query is refused for good (EPERM): only the panel app's user installs, and
     * never a pseudo user. */
    put("pending.pkg");
    snprintf(g_inst_path, sizeof(g_inst_path), "pending.pkg");
    query_rc = (int)0x80020001u;
    query_id = -1;
    g_app_user = 0xFF;
    install_received();
    assert(queued == 1 && *g_inst_path);
    g_app_user = 0x1a2b3c4d;
    now += 10000;
    install_received();
    assert(queued == 2 && queued_user == 0x1a2b3c4du && !*g_inst_path);
}
"""

parts = [
    COMMON, RESTORE_TYPES, COLLECT,
    *(extract(MAIN, name) for name in ("foreground_user_id", "install_user_id", "install_received", "app_restored_forget",
                                      "root_label", "restore_pending_path", "restore_track", "restore_untrack",
                                      "restore_destinations", "run_restore")),
    *(extract(VIEW, name) for name in ("action_name", "format_activity_line")),
    CASES,
]
with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    src = directory / "test.c"
    src.write_text("\n".join(parts))
    exe = directory / "test"
    subprocess.run([os.environ.get("CC", "cc"), "-I", ROOT / "src", "-I", ROOT / "panel-app",
                    src, ROOT / "panel-app/lane.c", "-pthread", "-o", exe], check=True)
    subprocess.run([exe], cwd=directory, check=True)
