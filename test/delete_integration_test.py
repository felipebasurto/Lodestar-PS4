"""Check the payload wiring outside the host-buildable delete policy (DEL-3/DEL-9)."""
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

MAIN = (Path(__file__).resolve().parents[1] / "src/main.c").read_text()


def definition(name):
    return re.search(rf"^\w[^\n]*\b{name}\([^;\n]*\) \{{\n(.*?)^\}}", MAIN, re.M | re.S)


def function(name):
    return definition(name)[1]


def run_payload_harness(source, functions, cases, extra=()):
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path / "delete.c").write_text(source + "\n".join(definition(name)[0] for name in functions) + cases)
        subprocess.run([os.environ.get("CC", "cc"), "-I", root / "src", path / "delete.c",
                        *(root / name for name in extra), "-o", path / "delete"], check=True)
        subprocess.run([path / "delete"], cwd=path, check=True)


class DeleteIntegration(unittest.TestCase):
    def test_maintenance_checks_after_events(self):
        scan = function("scan_root")
        self.assertRegex(scan, r"pump_now\(\);\s*if \(!game_mounts_allowed\(\)\)")
        self.assertIn("!game_mounts_allowed()", function("mount_paths"))
        self.assertIn("!game_mounts_allowed()", function("install_all"))

    def test_uninstall_timeout_keeps_mount_suppressed(self):
        run_payload_harness(r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define STATE_DIR "."
#define TR(en, es) en
#define NOTIFY_READY 0
#define NOTIFY_WARN 1
#define SCAN_TRIG_ROUTINE 0
#define notify_kind(...) ((void)0)
static char g_panel_uninstall_tid[10], g_uninstall_dlc_tids[1][10];
static int g_uninstall_busy, g_uninstall_rc, g_uninstall_ndlc;
static int registered, unregistered, committed, scans;
static int db_confirms_registered(const char *tid) { (void)tid; return registered; }
static int db_confirms_unregistered(const char *tid) { (void)tid; return unregistered; }
static int panel_uninstall_commit(const char *tid, char (*dlc)[10], int count) {
    (void)tid; (void)dlc; (void)count;
    committed++;
    return 0;
}
static void scan_request_why(int hard, int why) { (void)hard; (void)why; scans++; }
""", ("panel_uninstall_path", "panel_uninstall_held", "panel_uninstall_release",
      "panel_uninstall_resolve", "panel_uninstall_step"), r"""
int main(void) {
    for (int status = 0; status < 2; status++) {
        const char *tid = "CUSA00001";
        strcpy(g_panel_uninstall_tid, tid);
        FILE *marker = fopen("CUSA00001.uninstall", "w");
        assert(marker && !fclose(marker));
        g_uninstall_busy = 1;
        g_uninstall_rc = status;
        registered = unregistered = committed = scans = 0;
        panel_uninstall_step();
        assert(panel_uninstall_held(tid) && !committed && !scans);
        g_uninstall_busy = 0;
        panel_uninstall_step();
        assert(panel_uninstall_held(tid) && !committed && !scans);
        registered = status != 0;
        unregistered = status == 0;
        panel_uninstall_step();
        assert(!panel_uninstall_held(tid) && committed == !status && scans == 1);
    }
}
""")

    def test_offline_src_marker_alone_cannot_remove_in_either_mode(self):
        run_payload_harness(r"""
#include <assert.h>
#include <limits.h>
#include "delete.h"
#define STATE_DIR "."
#define MAX_DLC_TIDS 2
#define TR(en, es) en
typedef struct { int running; } managed_t;
static int inplace, mounts, uninstalls;
static char g_panel_uninstall_tid[10], g_uninstall_dlc_tids[MAX_DLC_TIDS][10];
static int g_uninstall_ndlc, g_uninstall_rc;
static int dbguard_halt_active(void) { return 0; }
static int panel_uninstall_held(const char *t) { return 0; }
static managed_t *managed_by(const char *t, const char *c) { return NULL; }
static int find_root(const char *t, char *p, size_t n) { return -1; }
static int exists(const char *p) { return !strcmp(p, "./CUSA00001.src"); }
static int installed_internally(const char *t) { return 0; }
static int title_running(const char *t) { return 0; }
static int db_confirms_registered(const char *t) { return 1; }
static int db_confirms_unregistered(const char *t) { return 0; }
static int removal_dlc_tids(const char *r, const char *t, const managed_t *m, char (*out)[10]) {
    assert(!"No DLC lookup may begin without a source");
    return inplace;
}
static void unmount_title(const char *t, char (*d)[10], int n) { mounts++; }
static int title_detached(const char *t, char (*d)[10], int n) { return 0; }
static void panel_uninstall_path(char *p, const char *t) {}
static int write_file(const char *p, const void *data, size_t len, int mode) { return 0; }
static int uninstall_title(const char *t, int *rc) { uninstalls++; return 1; }
static int panel_uninstall_resolve(int rc) { return 0; }
static int panel_uninstall_commit(const char *t, char (*d)[10], int n) { return 0; }
""", ("app_remove",), r"""
int main(void) {
    for (inplace = 0; inplace <= 1; inplace++) {
        char message[200];
        assert(app_remove("CUSA00001", message, sizeof(message)) < 0);
        assert(strstr(message, "Reconnect the source drive"));
    }
    assert(!mounts && !uninstalls);
}
""")

    def test_live_scene_controls_mount_admission(self):
        run_payload_harness(r"""
#include <assert.h>
#include "delete.h"
#define SCAN_TRIG_ROUTINE 0
static int g_deleting, g_safe_scene, g_mounts_protected, enabled, live, scans;
static void protect_game_mounts(void) { g_mounts_protected = 1; }
static int game_mounts_allowed(void) {
    return delete_mount_allowed(enabled, live, g_safe_scene, g_deleting, g_mounts_protected);
}
static void scan_request_why(int hard, int why) { (void)hard; (void)why; scans++; }
""", ("end_delete_window", "start_delete_window", "invalidate_delete_scene", "apply_live_delete_scene"), r"""
int main(void) {
    protect_game_mounts();
    assert(!game_mounts_allowed());
    enabled = live = 1;
    assert(!game_mounts_allowed()); /* replay ended, but no safe live scene */
    apply_live_delete_scene("Home : Parent_Home]");
    assert(game_mounts_allowed() && scans == 1);
    apply_live_delete_scene("storage_data#application : Parent_NormalStack]");
    assert(!game_mounts_allowed());
    apply_live_delete_scene("ReactPopupMenu : Dialog]");
    apply_live_delete_scene("Home : Parent_Home");
    assert(!game_mounts_allowed() && scans == 1);
    apply_live_delete_scene("Home : Parent_Home] trailing ConfirmContentDeleteScene");
    assert(game_mounts_allowed() && scans == 2);
    apply_live_delete_scene(NULL);
    assert(!game_mounts_allowed());
    enabled = 0;
    assert(!game_mounts_allowed());
}
""")

    def test_delete_reports_the_filesystem_outcome(self):
        run_payload_harness(r"""
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <limits.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>
#include "delete.h"
#define NROOTS 1
#define STATE_DIR "."
#define NOTIFY_READY 1
#define NOTIFY_WARN 2
#define TR(en, es) (spanish ? es : en)
typedef struct { char tid[10], dir[128], name[16], dlc_tids[1][10]; int ndlc_tids; } managed_t;
static int outcome, spanish, partial, disconnected, suppress_fail, g_will_state_warned;
static char message[200];
static int present_calls;
static void root_path(int i, char *path, size_t n) { (void)i; snprintf(path, n, "usb"); }
static int root_present(const char *r) { (void)r; return !disconnected || present_calls++ == 0; }
static const char *root_label(const char *r) { return r; }
static void notify_kind(int kind, const char *fmt, ...) {
    outcome = kind;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);
}
static int write_file(const char *path, const void *data, size_t len, mode_t mode) {
    if (suppress_fail) return -1;
    int fd = open(path, O_WRONLY | O_CREAT, mode);
    if (fd < 0) return -1;
    int ok = write(fd, data, len) == (ssize_t)len;
    return close(fd) || !ok ? -1 : 0;
}
static void clean_holds(const char *tid, char (*d)[10], int n) { (void)tid; (void)d; (void)n; }
static void bgft_remove(const char *tid) { (void)tid; }
static void managed_mark_unused(managed_t *m) { (void)m; }
static int test_unlinkat(int fd, const char *name, int flags) {
    if (partial && !strcmp(name, "locked.pkg")) {
        errno = EACCES;
        return -1;
    }
    return unlinkat(fd, name, flags);
}
#define unlinkat test_unlinkat
""", ("delete_library_tree", "delete_game_files", "title_deleted"), r"""
static void put(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT, 0600);
    assert(fd >= 0 && !close(fd));
}
int main(void) {
    assert(!mkdir("usb", 0700) && !mkdir("usb/ps4", 0700));
    managed_t m = {"CUSA00001", "usb/ps4/CUSA00001", "Game", {{0}}, 0};
    for (int mode = 0; mode < 4; mode++) {
        suppress_fail = mode == 0;
        partial = mode == 1;
        disconnected = mode == 2;
        spanish = mode % 2;
        present_calls = g_will_state_warned = 0;
        assert(!mkdir(m.dir, 0700));
        put("CUSA00001.src");
        put("usb/ps4/CUSA00001/locked.pkg");
        put("usb/ps4/CUSA00001/other.pkg");
        assert(title_deleted(&m) == (suppress_fail ? -1 : 0));
        assert(outcome == (mode == 3 ? NOTIFY_READY : NOTIFY_WARN));
        assert(!strstr(message, "GB"));
        if (partial) assert(strstr(message, "No se pudo verificar"));
        if (disconnected) assert(strstr(message, "Could not verify"));
        assert((access("CUSA00001.src", F_OK) == 0) == (mode != 3));
        assert((access("CUSA00001.removed", F_OK) == 0) == (mode == 1 || mode == 2));
        assert((access("usb/ps4/CUSA00001/locked.pkg", F_OK) == 0) == (mode <= 1));
        assert((access("usb/ps4/CUSA00001/other.pkg", F_OK) == 0) == (mode == 0));
        if (mode <= 1) {
            assert(!unlink("usb/ps4/CUSA00001/locked.pkg"));
            if (!mode) assert(!unlink("usb/ps4/CUSA00001/other.pkg"));
            assert(!rmdir(m.dir));
        }
    }
}
""")

    def test_one_pilot_for_two_connected_roots(self):
        # Use the production root discovery and the exact completion decision from scan_root.
        scan = function("scan_root")
        decision = re.search(r"int bres = breaker_after_pilot\([^;]+;", scan)[0]
        run_payload_harness(r"""
#include "dbguard.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#define NROOTS 2
static reg_breaker_t g_breaker;
static void root_path(int i, char *path, size_t n) { snprintf(path, n, "usb%d", i); }
static int root_present(const char *path) { return path[0] != 0; }
static int dbguard_halt_active(void) { return 0; }
static int user_app_masked(void) { return 0; }
""", ("roots_after",), r"""
static int finish_pilot(int rem, int more_roots) {
    int pilot_confirmed = 1;
    """ + decision + r"""
    return bres;
}
int main(void) {
    const int roots[][2] = {{1, 19}, {0, 20}, {20, 0}};
    for (int i = 0; i < 3; i++) {
        breaker_init(&g_breaker, 1, 0);
        int registered = 0;
        for (int root = 0; root < 2; root++) {
            int n = roots[i][root];
            int limit = breaker_batch_limit(&g_breaker, n, 5, 0);
            registered += limit;
            if (limit && g_breaker.mode == BREAKER_PILOT_REQUIRED)
                assert(finish_pilot(n - limit, roots_after(root)) == 1);
        }
        assert(registered == 1);
        assert(breaker_batch_limit(&g_breaker, 19, 5, 0) == 0);
        assert(breaker_resume(&g_breaker, 0) == 1);
        assert(breaker_batch_limit(&g_breaker, 19, 5, 0) == 5);
    }
}
""", ("src/dbguard.c",))

    def test_event_loss_and_shutdown_take_mounts_away(self):
        pump = function("pump_events")
        self.assertIn("!g_cfg.klog", pump)
        self.assertRegex(pump, r"if \(n <= 0\) \{[^{}]*klog_reader_lost\(\);")
        self.assertIn("protect_game_mounts()", function("klog_reader_lost"))
        self.assertIn("protect_game_mounts()", function("shutdown_daemon"))


if __name__ == "__main__":
    unittest.main()
