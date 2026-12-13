# Library panel

### PANEL-1: the library is one column of games

The web panel and the PS4 app present the library as a single column, one game per row, in title
order. A row shows small artwork, the title, and the state only when it differs from ready to play.
The chosen game's row grows in place to show larger artwork and its details: no side inspector or
separate shelf. In the PS4 app that row also shows what can be done with the game; in the web panel
choosing it opens its details, which hold those actions. Keyboard/controller focus and the current section
survive library refreshes. Moving focus keeps the chosen row visible: when its bottom is clipped below
the viewport the page scrolls downward by the hidden bottom amount, even if a tall row's top is already
above the sticky header. Moving focus or opening a game's details makes no write request.
Check: test for focus, details requests and filtering (`test/web/panel.test.js`), read for layout.
Source: user (2026-11-27): the header-and-grid layout copied the project Lodestar started from and
was awkward with a controller; they chose the one-column prototype. Replaces the artwork grid.

### PANEL-2: every action in the console app is one button away

In the PS4 app the controller moves along one axis. Up and Down walk the library, Left and Right
jump to the previous or next initial, L1 and R1 change section (needs attention, all, running).
Holding L2 opens a wheel with the app-wide actions (scan, send packages, transfers, settings,
search by name, exit); the stick or the arrows point and releasing L2 chooses. Releasing without
pointing, or Circle, closes it and does nothing. There is no menu to travel to. Circle closes the
wheel, the current page or the search before it exits the app. The web panels keep their own
keyboard route and Back handling.
Check: test for the web keyboard route and fallback (`test/web/panel.test.js`), read for gamepad input.
Source: user request for TV and controller operation; user (2026-11-27): a new way to move and act.

### PANEL-3: state that needs attention stands out

Ready games carry no label. Games that wait for a restart, are running, or whose drive or copy is a
problem say so in colour. The section for games that need attention holds those waiting for a
restart or to be added, with a disconnected drive, with another active copy, or in an unknown state.
The modern web panel keeps the search field, the state/platform filters and the drives' free space
above the list, the frequent actions (scan, send packages, import from URL, notifications) in the
header, and the rest (settings, remove several, log, stop) in one menu. Back closes an open menu
before leaving the PS4 panel, and in the PS4 browser Up/Down move out of the search field so it
never traps the controller.
Check: test for reaching details, filtering and Back (`test/web/panel.test.js`), read for hierarchy.
Source: user (2026-11-26): a clean, well organised interface; user (2026-11-27): lighter.

### PANEL-9: the same words everywhere, and every notice says what to do

The web panels and the PS4 app give each game state the same name. Opening a game that waits for a
restart, whose drive is away, that has another active copy, that is still to be added or that is
installed on the console says what that means and what to do. While any game waits for a restart,
both panels' libraries say so at the top: restart the console (rest mode does not count) and have
Lodestar loaded afterwards. While the system database is flagged as damaged (`db_corrupt`), both
web panels show an explicit top-level warning telling the user not to continue registering and to
restart/recover before continuing (`REG-7`). The console's notification for it asks to load Lodestar again unless it
starts with GoldHEN. A warning says what happened and, when the user can do something, what.
Check: test for the web names and restart notices (`test/web/panel.test.js`), read for the app and
the notifications.
Source: user (2026-11-27): do what is best for the user with the state names, warnings and restart
notices.

Re-add restored packages is successful only when the exclusion list is absent. If clearing it fails,
show the error and keep the count and action available for retry.

### PANEL-4: write requests come only from local network addresses

A write request must carry the panel header and come from loopback, a private LAN range,
link-local, carrier-grade NAT space, or a local socket. Public IPv4 addresses are refused before
any file or settings write. The optional PIN of PANEL-16 is an additional boundary, never a
replacement for this network boundary.
Check: test (keep bar 2: security boundary). Test: `test/unit.c` › `test_web_net`.
Source: existing panel threat model.

### PANEL-16: an optional per-run PIN protects writes without storing a secret

PIN protection is off by default, so existing extensions and scripts keep working until the user
turns it on. `GET /api/config` exposes only the boolean `pin`; `POST /api/config` accepts
`pin=0|1`. The secret itself is six digits generated from the operating system's random source
the first time protection is enabled in a payload run, is kept only in memory for that run, and
is never written to `config.txt`, the log, notices, the API, or the repository. When protection
is active at startup, and again when it is enabled later, the console shows it in a popup-only
notification (`record=0`) in English or Spanish; because it is not recorded, that notification
does not leak through `/api/status`, `/api/games`, or `/api/log`.

While enabled, every POST on the panel port from a peer other than AF_INET loopback must both
pass PANEL-4 and authenticate with either the exact `X-Lodestar-PIN: <six digits>` header or a
valid `lodestar_session` cookie. AF_INET loopback is exempt so the native PS4 panel app, which
is itself a local console process outside the LAN threat model, can keep using the loopback API;
Unix sockets are not exempt because they exist only in the host-test harness. A missing or wrong
credential is refused before the body or application dispatch with `401 Unauthorized`,
`WWW-Authenticate: Lodestar-PIN`, and JSON `{"ok":false,"error":"pin_required"}`. Reads remain
unauthenticated. PIN authentication never weakens the panel-header or local-network requirements.

`POST /api/pin` (itself requiring the panel header and a local peer, but exempt from already
having a credential) takes the form field `pin=<six digits>`. When protection is off it returns
`{"ok":true,"pin_required":false}`; when the PIN is correct it returns
`{"ok":true,"pin_required":true}` and a session cookie
`lodestar_session=<32 lowercase hex characters>; Path=/; HttpOnly; SameSite=Strict`. A request
that already carries the valid session cookie also returns `{"ok":true,"pin_required":true}`
without rotating or reissuing that cookie; otherwise the route returns the same 401
`pin_required` response. The session token is random per payload run, compared exactly, never
logged, and invalid after reload. The browser panel first probes this bootstrap route without a
PIN, asks the user only when that probe is refused, validates the answer through the same
endpoint, relies on the HttpOnly session cookie for later writes and reloads, and does not
persist the PIN in browser storage. When a later write is refused with `pin_required` anyway
(for example because Lodestar restarted and the session died with it), the panel runs the same
probe-and-ask flow once more and retries that write once instead of dead-ending on the error;
if the user cancels the prompt or the panel cannot verify the PIN, the write fails.

Machine clients and the browser extension may instead send `X-Lodestar-PIN` on every write.
The links relay port uses the same optional PIN rule for `/claim`, `/put` and `/drop` (without a
loopback exemption, because the native app does not use the relay). The extension sends the PIN
the user configured.

Because six digits are otherwise cheap to guess online, PIN verification is throttled wherever
it happens (the panel port and the links relay share one counter): after five wrong PINs inside
a sixty-second window, every further PIN comparison fails — even a correct one — until the
window ends. The refusal is the same `pin_required` response, so the throttle itself is not an
oracle. A correct PIN inside budget resets the counter, reconfiguring or disabling protection
resets it, and session-cookie checks are not throttled (the token is a 128-bit random value, so
guessing it is already out of reach). This is a casual LAN access barrier over plaintext HTTP,
not a strong authentication system: users who need stronger isolation must stop the payload or
keep it off untrusted networks.
Check: test (keep bar 2: security boundary; public HTTP contract). Tests: `test/http_test.c`,
`test/links_test.c`, `test/web/panel.test.js`, `test/web/extension.test.js`; read for popup-only
notification wiring and native-loopback use.
Source: GitHub issue #10 (optional panel PIN), 2026-12-01.

### PANEL-5: the PS4 tile opens a native controller interface

The standalone PS4 app uses VideoOut and Pad. It renders the library (PANEL-1), a game's details
and the commonly used settings in the Lodestar identity (PANEL-7), with a controller legend. It can
also queue one download link at a time and show download progress and recent jobs. It reads data
and submits actions exclusively through the same loopback HTTP API used by the web panel. Network
requests and artwork decoding run off the input/render loop. Library refreshes preserve selection by
title ID. Adding, removing and restoring use the existing API and are confirmed by holding the
button (PANEL-8). Cross adds or removes, Square restores the original files, Triangle opens the
details (title ID, version, add-ons, firmware, size, location). The mobile/desktop HTML panel
remains the place for local file uploads, bulk download management and advanced administration.
At phone widths, search spans the content, the header controls can wrap, and the connection
indicator stays visible. The legacy HTML URL and close route remain compatible with older clients.
Check: test for the native client's response parsing and HTTP boundary; read for render,
focus, process ownership and route use. VideoOut, Pad and the system keyboard require a
real PS4 smoke test before release.
Source: user approval of the native PS4 requirement (2026-11-26); user chose the one-column
prototype (2026-11-27).

### PANEL-6: package and URL transfer copy describes the user's files

In English and Spanish, the public interface describes sending packages and importing
files from a URL the user supplies. A package rejected for its format reports that format
as unsupported. The compatibility check and transfer behavior follow their existing rules.
Check: read for copy and technical accuracy; the existing panel and upload tests cover
the transfer controls and the reason shown when a package cannot be used.
Source: repository owner's public copy request (2026-11-26).

### PANEL-7: one quiet identity, drawn from original art

The web panels, the PS4 app and the browser extension share one light look: dark neutral grounds,
orange for whatever is chosen, condensed type (Barlow Condensed, SIL OFL) written in sentence case,
bold only for what is focused or titled, few boxes and lines. Capitals are the wordmark's. The mark
is flat: a white flying wing under an orange four-point star it steers by (the Lodestar of Black Ops
II was a drone, and a lodestar is the star one steers by). The wordmark is outlined from Michroma
(SIL OFL) in one colour. Nothing is rendered in 3D or textured, and the console's launch picture is
the lockup on a dark ground with one soft light. `assets/render_icons.py` is the source of the mark, wordmark and
pictures. No game artwork, logo, typeface or name of its publisher appears in the product.
The panel pages stay self-contained: `build.sh` inlines their font.
Check: read.
Source: user direction (2026-11-27): redo the previous identity, heavily inspired by Black Ops II;
then make it lighter. User choice of the flat "wing under its star" mark, after rejecting a 3D one
(2026-11-27).

### PANEL-8: a hold acts only on what was under the button the whole time

In the PS4 app, adding, removing and restoring happen after the button is held for 700 ms. Releasing
earlier does nothing. The hold is dropped if the focused game changes (for example after a library
refresh) or the action stops being available for it, and one press performs at most one action.
Check: test (data loss: restore moves files; ordering: refreshes arrive mid-hold).
Test: `test/panel_lane_test.c`.
Source: user chose hold-to-confirm in the one-column prototype (2026-11-27).

### PANEL-10: the native PS4 app exits only through SystemService

Every exit path of `LODS00001` — normal close (Circle on the library or Exit on the L2 wheel) and
early initialization failures — tears down initialized resources in order (wait bounded time for any
pending VideoOut flip, close an open IME dialog, cooperatively cancel and join the worker thread,
unregister and close VideoOut, unmap and release direct memory, close Pad, free caches and fonts,
flush the app log) and terminates via `sceSystemServiceLoadExec("exit", NULL)`. The app never returns
from `main`, never calls `exit`, `_exit`, `_Exit` or `abort`, and never detaches its worker thread.
If `sceSystemServiceLoadExec` returns, it logs the status, requests navigation home, and parks in an
idle sleep loop rather than returning to libc CRT teardown (which invokes `libkernel` `_exit` and
triggers `SIGSYS` / `ExceptionCode 12`).
Check: test (policy check in `test/policy.sh` for exit path, no `return` in `main`, no `exit`/`abort`,
and no `pthread_detach`; host worker/shutdown tests in `test/panel_app_test.c`; the whole `main.c`
run against fake system libraries in `test/panel_lane_test.c`, which counts the balanced opens and closes
and the `sceSystemServiceLoadExec` call). Real console exit still requires a PS4 smoke test.
Source: real PS4 rc.3 crash report (`ExceptionCode 12` / `SIGSYS` in `libkernel`), OpenOrbis v0.5.4
`crt1.o`/`libc.a` inspection, and upstream `PS4Mount-PS4` termination path (2026-11-27).

### PANEL-11: the native PS4 app keeps a bounded, redacted diagnostic log

The PS4 app records init, high-level input, L2 wheel actions, holds, API task lifecycle, errors and
exit to a bounded rotated log (`/data/lodestar/panel-app.log` with one `.old` backup) and an
in-memory ring buffer so failures remain recoverable even if file I/O fails. Full download URLs and
passwords are never written to the log.
Check: test (privacy/redaction boundary and rotation cap in `test/panel_app_test.c`).
Source: PS4 rc.3 crash investigation (2026-11-27).

### PANEL-12: rendering composites in CPU RAM and updates only damaged double-buffered regions

The PS4 app composites into a cached CPU-RAM shadow framebuffer and caches rasterized glyphs,
background ground, scaled covers, anti-aliased ring masks, the focused row's tinted backdrop and
dimmed wheel backdrops. Display-buffer damage is tracked independently for both VideoOut buffers
across flips so that neither back buffer retains stale pixels from two frames ago; only damaged
rectangles are streamed write-only to the target display buffer with zero reads from VideoOut
memory. Navigation inside the library (scrolling closed rows by tight drawn spans, section switches),
settings (sidebar, category, row and value changes), downloads (destination and progress updates) and
phone IP arrival update only their changed regions rather than redrawing the full screen. Input
handling, holds and wheel pointing never wait on HTTP requests or artwork decoding. Held directional
input repeats after a short initial delay with smooth acceleration on long library lists and analog
stick hysteresis; holds and scans show immediate visual feedback on press; returning from sub-views,
sections, search or web detail views preserves the user's selection and scroll position.
Check: test (pixel-exact double-buffering equivalence, asserted per-scenario damage/cache budgets and
zero blocking calls on input/render in `test/panel_render_test.c`; interactive workload budgets and
zero NetCtl/IME loop blocking in `test/panel_lane_test.c`; key-repeat, hysteresis, immediate feedback
and position preservation in `test/panel_app_test.c` and `test/web/panel.test.js`). Real frame pacing
requires a PS4 smoke test.
Source: PS4 rc.3 performance report (slow L2 wheel and UI caused by full-frame redraws, per-frame
FreeType rasterization and alpha-blending reads on write-combining direct memory) (2026-11-27);
owner menu smoothness pass (2026-11-27).

### PANEL-13: web panels and the native PS4 app warn and offer a transition when PS4Mount coexistence holds registration

When `GET /api/games` or `GET /api/status` reports `coexist.auto_register_blocked: true`, the modern web panel
(`web/index.html`), the legacy web panel (`web/legacy.html`) and the native PS4 app (`LODS00001`) show a
prominent Spanish/English warning naming the detected manager (e.g. `PS4Mount`). When `coexist.can_ack` is true
(PS4Mount is installed without GoldHEN AutoRun), they explain that PS4Mount does not need to be deleted right
away (only avoid running both at once) and offer a direct **Use Lodestar / Usar Lodestar** confirmation action
that submits `POST /api/config` with `coexist_ack=1` (Lodestar still never deletes PS4Mount's files). When
`coexist.ps4mount_autorun` is true, no bypass action is shown and the user is instructed to disable PS4Mount in
GoldHEN AutoRun / `payloads.ini`. When `coexist.auto_register_blocked` is false or absent, the banner/prompt
stays hidden.
Check: test (`test/web/panel.test.js` in both modern and legacy panels, English and Spanish; `test/panel_app_test.c`
for the native app prompt and confirm action).
Source: environment coexistence hazard review (`hazards/environment`), 2026-11-27; owner UX transition request, 2026-11-29.

### PANEL-14: the native PS4 app uses the real PS4 monotonic clock, sandbox-safe TCP, and shows live registration progress

1. **Monotonic clock on PS4:** OpenOrbis headers define `CLOCK_MONOTONIC` as `1` (Linux), which maps to FreeBSD
   `CLOCK_VIRTUAL` (process CPU time) on the PS4 kernel and freezes cooldowns/timers while the loop sleeps.
   On PS4 builds (`PANEL_PS4`), `panel-app` reads monotonic milliseconds from `sceKernelGetProcessTime() / 1000`
   through `panel-app/clock.h` instead of calling `clock_gettime(CLOCK_MONOTONIC, ...)`.
2. **Sandbox-safe loopback HTTP:** Retail PS4 apps may reject `fcntl(fd, F_GETFL, ...)` or `fcntl(fd, F_SETFL, ...)`
   on sockets. `panel-app/api.c` enables nonblocking mode through a PS4-compatible fallback chain (`SO_NBIO` on PS4,
   `FIONBIO`, `fcntl` get+set, direct `fcntl` set), installs bounded socket timeouts, proceeds to `connect()` even if
   nonblocking configuration is unavailable, and records the failing stage and `errno` for diagnostic logging.
3. **Live registration/scan progress:** `panel-app` parses the `activity` object (`busy`, `phase`, `drive`, `title`,
   `done`, `total`, `group`, `groups`) from `/api/games` and `/api/status`, polls `/api/status` every second while
   activity is busy, displays the live group/count/title progress bar in the library view, and reloads `/api/games`
   as soon as activity finishes. It also surfaces `db_corrupt` warnings alongside the web panels.
Check: test (`test/policy.sh` forbids direct `clock_gettime(CLOCK_MONOTONIC` in `panel-app/*.c` and requires
`-DPANEL_PS4` in `panel-app/build.sh`; `test/panel_api_test.c` covers activity/coexist parsing and socket fallback;
`test/panel_app_test.c` and `test/panel_render_test.c` cover live progress polling/rendering and double-buffered exactness).
Source: real PS4 `v3.1.0-rc.4` hardware test and `panel-app.log` diagnosis, 2026-11-29.

### PANEL-15: the native PS4 app includes a built-in log viewer and unambiguous restore/offline guidance

1. **In-app log viewer:** Pressing Triangle in Settings (or on the offline screen) opens a scrollable
   log view (`LOGVIEW`) that fetches `GET /api/log` (falling back to local `/data/lodestar/log.txt` or
   `panel-app.log` when the daemon is not running), auto-scrolls to the newest lines, scrolls with Up/Down
   and L1/R1, refreshes with Cross, and returns with Circle.
2. **Unambiguous restore copy:** The Square action is labeled **Restore original files / Restaurar archivos originales**.
   Details explain that it removes the game from PS4 and returns its files to their original locations.
   TV notices and panel progress identify their actual drives (internal storage, USB or a mixed batch).
   Completion names only drives that received files. After a panel change (`/api/restore`, `/api/mount`, `/api/unmount`), the
   app polls `/api/status` every second while activity runs and reloads the library when done.
3. **Actionable offline USB guidance:** Offline state help and console notifications tell the user to check
   the drive cable/LED, reconnect it, or restart the PS4 if it still does not appear.
4. **Stop payload from Settings:** Under Settings → Console, a **Stop payload / Detener payload** row sends
   `POST /api/stop` so users can stop and reload the Lodestar payload without rebooting the PS4 or re-running
   GoldHEN. Settings also offers **Square (Re-add returned)** whenever `restored_count > 0` (`POST /api/restored/forget`).
Check: test (`test/panel_api_test.c` for `api_log` and `restored_count`, `test/panel_app_test.c` for log view,
restored forget, stop payload and post-change polling, `test/panel_restore_contract_test.py` for destination
notices and exclusion errors, `test/panel_render_test.c` for pixel-exact rendering).
Source: real PS4 `v3.1.0-rc.5` hardware test and owner feedback, 2026-11-29.
### PANEL-17: the web panels warn when itemzflow is installed alongside Lodestar

A user on 3.1.1 reported app.db flagged as corrupted and the console rebooting while scanning with
itemzflow, until `/data/Lodestar` was deleted; the suspected cause is itemzflow writing the system
database directly while games registered by Lodestar are present (not yet confirmed on a console).
Lodestar detects itemzflow read-only, never writing, locking or deleting anything: its title id
`ITEM00001` through the existing read-only app.db lookup (`db_confirms_registered`), or a
`/user/app/ITEM00001` folder. The probe runs at scan time. While either signal is present,
`/api/games` and `/api/status` report `"itemzflow":true`, and both web panels (`web/index.html`,
`web/legacy.html`) show a top-level warning, in English or Spanish, that itemzflow's game scan or
database repair can corrupt the console's game database while Lodestar games are added and must not
be run on Lodestar's folders. The first detection of a payload run writes one `[main]` line to the
log; there is never a popup notification for it, and nothing is written more than once per run.
Check: test (`test/itemzflow_test.c` for detection, `test/web/panel.test.js` for the banner in both
panels, English and Spanish); read for the once-per-run log line.
Source: user report on Lodestar 3.1.1 (2026-12-10); owner warning request.

### PANEL-18: package queue checks are bounded and precede the batch
The modern panel checks at most two files concurrently (WEBAPI-6). It sends the
whole file size and a prefix covering the header, table and padded key and param.sfo
entries, up to the previous 4 MiB limit. A layout the panel cannot inspect may use
that old limit. Only the console decides compatibility. No upload starts with checks
pending in the batch, even when an update finishes checking before its game. Removing
a file during a check discards its result, including any drive choices. A refusal or
failed check must not enable an upload. Retry still rechecks the file. Send applies
only to the files ready when pressed. Files dropped while sending wait for another
explicit Send. Eligible files keep their selection order within each kind (games,
then updates, then add-ons).

Progress changes only the active transfer's indicator and percentage. Other rows
retain their identity, and a late event after cancellation cannot affect a new upload.
Check: test (network, file format and ordering) in `test/web/transfer.test.js` and
`test/web/panel.test.js`.
Source: package transfer performance work, 2026-12-13.
