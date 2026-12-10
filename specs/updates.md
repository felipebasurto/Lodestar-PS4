# Updates from GitHub releases spec

Governs: `src/update.c`, `src/update.h`, the update routes in `src/web.c` (`/api/update`), the
"Lodestar updates" box of `web/index.html`, and the SHA256SUMS of `.github/workflows/build.yml`.
Sources: user request 2026-12-10 ("people who already run Lodestar can update it from the panel,
without FTP"); the release checksum of `docs/updates.md`.

## Purpose

A console that runs Lodestar can take the new payload (`lodestar-ps4.bin`) and the panel app
(`lodestar-panel.pkg`) from the project's latest GitHub release, without FTP. The console asks
GitHub only when the user presses "Check for updates". A file replaces the old one only after its
SHA-256 matches the release's `SHA256SUMS`, and a failed step never leaves the console without a
working payload.

## Rules

### UPDATE-1: nothing is checked on its own
A check starts only from `POST /api/update/check`, which only the panel's button sends. Opening the
Settings reads the state the payload kept (`GET /api/update`), which makes no network request. There
is no timer, no start-up check, and no check in any other thread.
Check: test (policy: the update steps are started only from the panel's POST route in `src/web.c`, and
the GitHub API address lives only in `src/update.h`; the page's test checks that opening the settings
sends no network request). Tests: `test/policy.sh`, `test/web/panel.test.js` ("opening the settings
contacts nothing").
Source: user request 2026-12-10.

### UPDATE-2: the check compares versions as semver
The check reads GitHub's latest release (the API's `releases/latest`, which excludes drafts and
prereleases; a draft or prerelease answer is refused anyway). A release is offered only when it is
newer than `LODESTAR_VERSION`. Prereleases sort below their release (`3.2.0-rc1` < `3.2.0`), numeric
identifiers compare as numbers, and build metadata is ignored.
Check: test. Test: `test/update_test.c` (version order table, release parsing).
Source: user request 2026-12-10 (3.1.1 vs 3.2.0-rc1; rc vs stable).

### UPDATE-3: only the release's own files, and only with a checksum
Each asset URL must start with `https://github.com/felipebasurto/Lodestar-PS4/releases/download/`
(the test server uses its own prefix through the parameter). A redirect of a download may not lead
from `https://` to `http://`: the bytes of the file are checked by SHA-256, but an https address
is not sent over plain HTTP to be read or replaced on the way. A release that is newer but lacks
`lodestar-ps4.bin` or `SHA256SUMS` is not offered. The checksum is the line for the file's exact name
in `SHA256SUMS` (a name is matched whole; `*name` and `  name` both count).
Check: test. Test: `test/update_test.c` (the asset refused elsewhere, the name matched whole, the
release without checksums refused, the missing line, a redirect from https to http refused).
Source: user request 2026-12-10 (no checksum means abort).

### UPDATE-4: the new payload goes where the running one is
The new file is `lodestar-ps4.bin` in the folder of the running payload's `.bin`
(`payload_file()` in `src/main.c`). When the running payload is an ELF, or none is found, the default
`/data/payloads/lodestar-ps4.bin` is used and the status says so (`target_known: false`).
Check: test. Test: `test/update_test.c` ("where the payload's file is").
Source: user request 2026-12-10 ("if the real path is unknown, use that one and say so").

### UPDATE-5: the replacement is verified, then renamed; the old file stays until then
The download goes to `<target>.part` in the target's folder, following redirects (the redirect's
own body is dropped). The file is refused, and the `.part` removed, when: the transfer stops or is
cut, the size differs from the release's asset size, it is under 4096 bytes, it does not start with
the payload's loader bytes (`UH`) (pkg: its `\x7fCNT` magic), or its SHA-256 differs. Only a file
that passed all checks is fsynced and renamed over the target (`update_commit`): the old file is
served until the rename, and the rename replaces it in one step. The directory is synced after it.
Check: test. Test: `test/update_test.c` (the old file read by the server during the transfer, a
checksum mismatch, a cut, a short file, a commit with no new file, the replacement is a new inode).
Source: user request 2026-12-10 (write temp, fsync, rename; never leave the console without a .bin).

### UPDATE-6: the panel app is a second, confirmed step through the installer queue
`POST /api/update/app` runs only after the user confirms in the panel. The pkg is verified like the
payload and written to the install folder; it is then handed to the same queue as "Send and install"
(`upload_install_done`), and refused while another pkg is being received or prepared. The status
says `queued`; whether BGFT installs it over the installed app is a console question.
Check: test (the queue hand-off and the busy refusal with a stub in `test/update_test.c`; the
confirmation in `test/web/panel.test.js`). The install itself: console test only.
Source: user request 2026-12-10.

### UPDATE-7: one job at a time, and the panel follows its state
Check, Update and panel-app steps run on their own threads, one at a time. A refused start says why
(`check for updates first`, or that a step is already running) and leaves nothing busy. The state is
read from `GET /api/update` under a lock; the page polls it only while a step runs.
Check: test. Test: `test/update_test.c` (starts refused before a check, no busy leftover).
Source: WEBAPI-6 (the routes are worker-safe because `update.c` has its own lock).

### UPDATE-8: what leaves the console is a GET of the release, nothing else
Requests are `GET` with the HTTP client's own headers (`Host`, `User-Agent: Lodestar`,
`Connection`). No identifier, no counter, no panel data is sent. Each step logs one `[update]` line
at its start, a line per megabyte downloaded, and its end or its reason, to `/data/lodestar/log.txt`.
Check: read (`src/update.c` sends no header or body of its own; `src/https.c` sets the headers).
Source: user request 2026-12-10 ("no telemetry, no extra data sent").

### UPDATE-9: each release carries SHA256SUMS for the files it offers
`build.sh` builds the payload; the release job in `.github/workflows/build.yml` writes `SHA256SUMS`
for `lodestar-ps4.bin` and `lodestar-panel.pkg` next to the other checksums and uploads it with the
release. The release keeps `lodestar-ps4.sha256` so existing links still work.
Check: read (CI runs the workflow on a tag; no host test).
Source: user request 2026-12-10; `docs/updates.md`.
