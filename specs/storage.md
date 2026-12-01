# Internal storage hygiene spec

Governs: `src/stage.h`, and in `src/main.c` the functions that receive, install and clean up pkgs
sent from the panel (`install_received`, `install_cleanup`) and that remove a game's own folders
(`clean_holds`).
Sources: user (2026-11-24: "optimize internal storage", "do not break my console"),
README (external storage first), AI-WORKFLOW.md rules 2 and 5.

## Purpose

The console's own drive is small and shared with the system. PS4Mount puts a few files there:
copies of pkgs sent with "Send and install", its records for each game, its log. This area says
when PS4Mount may delete such a file. A wrong deletion costs a game or an upload; a missing one
costs gigabytes, so every deletion is bounded, logged, and limited to PS4Mount's own files.

## Rules

### STORE-1: only PS4Mount's own files are deleted, except on a user's delete of a game
Lodestar deletes files in its own folders (`/data/lodestar`, `/system_data/lodestar`), the working
folders and part files it makes on a drive, and records it wrote for a game. It never deletes anything
the system installed (`/user/app`, `/user/patch`, `/user/addcont`). A file the user put on a drive or in
the internal library is deleted in one case only: the user deletes a game on the console and the file is in
that game's library folder `<root>/ps4/<TID>`, which goes whole (`specs/delete.md`, DEL-1, DEL-2 and DEL-6).
Check: read. Source: AI-WORKFLOW.md rule 2.

### STORE-2: a received pkg waits at least 10 minutes before it is looked at
Before that age it is left alone. At 10 minutes the system's side is checked (STORE-3); the file
is deleted only if that check passes.
Check: test (keep bar 2: data deletion). Test: `test/unit.c` › `test_stage`.
Source: user (2026-11-24); the 10 minutes are the value of the version before this PR.

| Age of `game.pkg` | Action |
|---|---|
| 0 s, 599 s | keep |
| 600 s to 3 days minus 1 s | verify (STORE-3) |
| 3 days | delete (STORE-4) |
| -5 s (the clock went back) | keep |

### STORE-3: a received pkg is deleted once positive evidence says the system has the whole app
The title id must be valid, the title must be installed on the internal drive rather than merely mounted
there, a successful fresh read of the system's database must confirm registration, and the installed file
for the package kind must be a regular file with the same nonzero size as the copy: `app.pkg` under
`/user/app/<TID>` for a game, `patch.pkg` under `/user/patch/<TID>` for an update, and the matching
`ac.pkg` under `/user/addcont/<TID>` for an add-on. A failed database read, stale cache, mounted target,
missing file, wrong size, malformed content id, or malformed title id is not deletion evidence.
Check: test (keep bar 2: data deletion; positive evidence). Test: `test/unit.c` › `test_stage`.
Source: staged-install verification audit 2026-11-25.

### STORE-4: a pkg the system never installed is deleted after 3 days
Whatever else is true, unless the shorter rejected-copy limit in STORE-7 applies. A paused install of a
big game can wait days; 3 days is the limit.
Check: test (keep bar 2). Test: `test/unit.c` › `test_stage`. Source: user (2026-11-24), value chosen in this PR.

### STORE-5: an unfinished transfer is deleted after 2 hours, and never while one runs
`.ps4mount-upload.part`, `lodestar-panel.part` and the legacy `ps4mount-panel.part` belong to Lodestar's uploads and panel download.
Check: test (keep bar 2). Test: `test/unit.c` › `test_stage`. Source: user (2026-11-24), value chosen in this PR.

### STORE-6: anything else in the install folder is left alone
Keep any file other than a staged `*.pkg` or one of the temporary names in STORE-5. The retry state
file in STORE-7 is one of these files Lodestar keeps while it is needed.
Check: test (keep bar 2). Test: `test/unit.c` › `test_stage`. Source: AI-WORKFLOW.md rule 2.

### STORE-7: a pkg the system's installer refuses is kept for bounded retries
The copy is PS4Mount's (the user still has the original), so a refusal that may be transient does not
make the user send the pkg again. Lodestar records the copy's file name, the first and last refusal times
and the refusal count in its own `.install-retry` state file. The first retry is due 10 minutes after the
first refusal; after a later refusal the next retry is due one hour later. Once the installer accepts or
starts the copy, its retry state is cleared and the ordinary STORE-2 to STORE-4 rules apply. A copy still
refused 6 hours after its first refusal is deleted, with the `[clean]` line required by STORE-8.
Check: test (keep bar 2: data deletion; retry timing). Test: `test/unit.c` › `test_stage`.
Source: issue #8 (2026-12-01); the times are values chosen in this change.

### STORE-8: every deletion above writes one `[clean]` line to the log
The line says which file and why; for files, how many bytes. This is what lets a person see, in the
log, what PS4Mount removed.
Check: read; the analyzer (LOG-5) reports them. Source: user (2026-11-24: "good logs").

### STORE-9: a removed game's PlayGo records are deleted only if the game is neither installed nor registered
`/system_data/playgo/<TID>` is also written by the system for real installs; PS4Mount removes it only
when the title is not installed on the internal drive and a successful read of the system's database
confirms the title is absent.
Check: test for database confirmation (`test/db_test.c`), read for the deletion on console. Source: AI-WORKFLOW.md rule 2.

### STORE-10: the settings list what PS4Mount keeps on the console's drive, and only measure it
`GET /api/storage` gives the bytes of: pkgs waiting to be installed, the log, PS4Mount's settings and
records, the holds, and, for the games PS4Mount serves, their PlayGo records, icons and sounds, plus the
pkgs in the internal library and the room left. It counts links as links (a pkg on a drive is never
counted or touched) and deletes nothing.
Check: test for the page (`test/web/panel.test.js` › "settings list what PS4Mount keeps"); read for the
measuring in `app_storage_json` (it needs the console; `test/sdkcheck.sh` compiles it).
Source: user (2026-11-24: idea 3, the storage panel). The old page (`/legacy`) does not show it.


### STORE-11: Lodestar-created transfer/output files never follow link traps
Upload part files, download part files, extraction outputs, `.info`/queue/state files and cleanup paths
are filesystem boundaries. Lodestar creates new outputs exclusively where possible, uses `O_NOFOLLOW`,
treats dangling symlinks as occupied names, accepts append/part state only for regular files without extra
hard links, and cleanup removes symlink traps themselves rather than writing through them. Cleanup must walk
the selected scan folder, hidden download parent, job folder and output folder without following links,
and remove entries relative to the verified directory descriptors. If
a directory is a link or otherwise cannot be verified, leave its contents untouched.
Check: test (data-loss/security). Tests: `test/upload_test.c`, `test/links_test.c`.
Source: transfer file-creation audit 2026-11-29.

### STORE-12: download space requirements cannot wrap small
Server-supplied file sizes, block counts, volume totals and free-space requirements use saturating or
overflow-checked arithmetic. A malicious or malformed huge size is refused as not enough space or damaged
input; it must never wrap into a small requirement that causes wrong ranged requests, truncation or disk
exhaustion.
Check: test (large input space and storage safety). Test: `test/links_test.c` huge-size case.
Source: transfer size arithmetic audit 2026-11-29.

## Non-goals

- Freeing the space of installed games, or choosing where a game is installed.
- Deleting anything in `/user/app`, `/user/patch` or `/user/addcont`.
- Garbage-collecting macOS AppleDouble `._*` files on user drives. They are metadata garbage to
  Lodestar but not files Lodestar created; P4N-21 ignores them instead of deleting them.

## Open questions

- The 10 minutes, 3 days and 2 hours are choices made in this PR (the first is older). Are they right
  for the people who use it? (2026-11-24)
- STORE-7's 10 minute first retry, hourly later retries and 6 hour retention are first choices. Are they
  right for the people who use it? (2026-12-01)
- Whether app.db rows and kind-specific installed files become visible only after the installer no longer
  reads the source pkg is not proven without console evidence. Until hardware validation, STORE-3 is a
  conservative positive-evidence check, not proof about the installer's internal ordering. (2026-11-25)
- On removing a game, its `<TID>.restart` marker is kept on purpose (the panel's restart notice reads
  it). Does it ever need to go? (2026-11-24)
