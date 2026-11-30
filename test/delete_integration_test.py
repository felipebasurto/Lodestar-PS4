"""Check the payload wiring outside the host-buildable delete policy (DEL-3/DEL-9)."""
import re
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

MAIN = (Path(__file__).resolve().parents[1] / "src/main.c").read_text()


def definition(name):
    return re.search(rf"^\w[^\n]*\b{name}\([^;\n]*\) \{{\n(.*?)^\}}", MAIN, re.M | re.S)


def function(name):
    return definition(name)[1]


def run_payload_harness(source, functions, cases):
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path / "delete.c").write_text(source + "\n".join(definition(name)[0] for name in functions) + cases)
        subprocess.run([os.environ.get("CC", "cc"), "-I", root / "src", path / "delete.c",
                        "-o", path / "delete"], check=True)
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

    def test_offline_remove_requires_dlc_evidence(self):
        self.assertIn("if (!m && !root_found)", function("app_remove"))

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

    def test_event_loss_and_shutdown_take_mounts_away(self):
        pump = function("pump_events")
        self.assertIn("!g_cfg.klog", pump)
        self.assertRegex(pump, r"if \(n <= 0\) \{[^{}]*klog_reader_lost\(\);")
        self.assertIn("protect_game_mounts()", function("klog_reader_lost"))
        self.assertIn("protect_game_mounts()", function("shutdown_daemon"))


if __name__ == "__main__":
    unittest.main()
