# Delete safety spec

Governs: console deletion flows, removal of generated holds, and deletion of library files.
Sources: AI-WORKFLOW.md rule 2; PR #11 compatibility work; testectomy audit 2026-11-25.

## Purpose

The console's delete flows must be able to remove what the system owns, and PS4Mount may remove only what
it owns: its generated files and the library folder of a game, `<root>/ps4/<TID>`. A mistake in this area is
not a glitch; it is user data loss or a library that can never be freed.

## Rules

### DEL-1: a real library delete removes only `<root>/ps4/<TID>` byte-exactly
The delete path must be exactly the library folder of the same valid title id under one scanned root.
A trailing slash, case variation, in-place pkg path, foreign root, invalid title id, or parent path is refused.
The folder goes whole: the game, its update, its add-ons and any other file in it, whoever put it there.
Only confirmed absence on a still-present root is reported as a completed local deletion. A partial or
unverified cleanup keeps the suppression marker and source evidence and reports a warning. Persist
the suppression marker before starting file deletion. Logical sizes before attempting the
operation are not bytes freed and are not reported as such.
Check: test (keep bar 2: data loss), `test/unit.c` › `test_delete_target` and
`test/delete_integration_test.py` for filesystem outcomes and suppression. Source: AI-WORKFLOW.md rule 2; user (2026-11-26: deleting a game
deletes its whole folder).

### DEL-2: in-place user packages are never deleted by the console-delete path
When a game is used where the user put it, console deletion removes registration/holds only and leaves the
pkg in place. The scan must not immediately add it back unless the user asks.
Check: read (the state machine remains in `main.c` pending console validation). Source: current behavior.

### DEL-3: the delete window opens on confirmed PS4 delete screens and stays open through their dialogs
The classifier recognizes the two PS4 delete flows: home-screen Options > Delete and Settings > Storage.
Menus/confirmation/deletion scenes keep it open; only an observed unrelated scene closes it. A timer
or uninstall result cannot close it. The mount and registration admission checks must also apply after
processing events inside an already-running scan: before each game mount and each registration step,
every console event already delivered is read, and a reader too far behind to be caught up admits
nothing. A step refused for this reason is not reported or counted as a failure. A malformed focus transition suspends mounting
until a complete, unrelated transition arrives. Unconfirmed PS5-only names are
legacy compatibility inputs, not evidence of PS4 support.
Check: test (keep bars 2 and 5: data loss and past regressions). Tests: `test/unit.c` › `test_delete_scene` and `test/delete_integration_test.py`.
Source: AI-WORKFLOW.md rule 2.

### DEL-4: a delete event outside an open delete window is not a user delete
System/PS4Mount uninstall work outside the window must not trigger deletion of library files. The window
opens only on a confirmed delete scene, stays open through its dialogs, closes on unrelated scenes, and a
`GameWillDelete` or `[PlayGoCore][Uninstall] end` event is accepted only while it is open. Content ids used in
paths must be plain validated characters.
Check: test (keep bar 2: data loss). Test: `test/unit.c` › `test_delete_window`. Source: regression documented
in `src/main.c`.

### DEL-5: panel removal requires PS4Mount ownership evidence
`POST /api/unmount` must never uninstall a normally installed title merely because its title id is valid. Removal
is admitted only when the title is currently managed, has PS4Mount source state, or is present in a scanned library
root, and never when the title is installed internally without a PS4Mount mount. Running or still-mounted app, patch or add-on targets are
refused before any state changes. If the system uninstall fails after removal state was written, that state is rolled
back before the request returns. A wait timeout is a pending operation. Before the call, persist a
per-title uninstall marker that blocks remount, add and another removal. A delayed result is reconciled
only when the worker returns and a fresh database read confirms the result. Apply the same confirmation
when the worker returns within the request deadline. If either cannot be verified,
keep the marker and source ownership evidence. A daemon reload alone never clears an unresolved marker.
When no live managed record exists, removal also requires a connected root to resolve add-on targets.
An unreadable or incomplete list of mounted add-on title IDs prevents removal.
Check: test (keep bar 2: data loss/security). Test: `test/unit.c` › `test_remove_admission`. Source: delete audit
2026-11-25.

### DEL-6: `GameWillDelete` is intent, never deletion commit
A validated user-delete event may mark the title as pending so scans and registration batches do not newly
initiate registration for it after the intent is observed, but it must not
unlink ownership state, remove generated holds/BGFT state, or delete library/user packages at that point.
Those destructive effects commit only after positive uninstall evidence: a successful fresh database read
confirming the title is unregistered after it was confirmed registered during the pending delete. Absence
without that observed transition is not commit evidence. An `AppUnInstallMainExecute ret = [0]` kernel-log
line does not carry a title id and is never by itself proof that the pending title was deleted; it must not
commit local deletion while `app.db` still shows the title registered or is unreadable. The local commit must
first detach the app, patch and add-on targets again; if they cannot be detached, it waits rather than deleting
files beneath a live mount. A nonzero result rolls back only the generated pending marker after the result has
settled. If no result arrives, the pending state may expire only in the rollback direction; a timeout is never
evidence of successful deletion. A system registration call already inside the system installer cannot be
recalled, but PS4Mount must not complete its own finish/marker effects for a pending-delete title. Loss of
ownership evidence means the commit is refused, not guessed. Pending suppression may be memory-only: losing
it can re-add a title, but must never delete data.
Check: test (keep bar 2: data loss; ordering). Test: `test/unit.c` › `test_delete_window` pending decisions.
Source: delete audit 2026-11-25; unbound-uninstall hazard fix (`hazards/system-state` H1), 2026-11-27.


### DEL-7: removal retention is scoped to the title the user action names
A base `<TID>.removed` marker suppresses automatic registration until the title is explicitly added again,
restored, or its drive reconnects with that title present. Reconnection is treated as intent only for titles observed on
that drive, preserving the existing “connect it back to use it” contract. A pending explicit restore
keeps its suppression when the drive reconnects (REST-9). An add-on `<CONTENT_ID>.removed`
marker suppresses only that add-on. It may be cleared only for the title embedded in the content id when that
same title is added, restored, or observed on a reconnected drive; an unrelated drive, game or restore never
clears it. Marker filenames are external state input and must validate as exactly `<TID>.removed` or
`<CONTENT_ID>.removed` before their embedded title id is used.
Check: test (state format; data retention ordering). Test: `test/unit.c` › `test_retention_marks`.
Source: `.removed`/DLC retention audit 2026-11-25.


### DEL-8: closing the delete window does not remount a title whose uninstall is pending
When the system delete window closes, routine remounting skips a managed title with a pending user delete.
USB content must not reappear while the system uninstaller may still be committed to removing that title;
the pending-delete rules of DEL-6 decide its later commit or rollback.
Check: test (ordering and data-loss safety). Test: `test/dbguard_test.c`.
Source: delete-window remount race audit 2026-11-29.

### DEL-9: game mounts require a live event reader and a known safe scene
On startup, after a reader disconnect, or after turning the reader back on, wait for a live unrelated
scene before allowing game mounts and registration. A quiet backlog and partial scene lines are
insufficient. Disabled, disconnected or unsynchronized readers and open delete screens hold mounts
and registration. Detach owned game targets when protection is needed, including targets left by a
previous daemon run. Use the ownership checks in MNT-1 and MNT-3. Shutdown detaches owned targets
before giving up the reader. Log unresolved detaches and keep admission closed until they can be
rechecked. A game whose deletion is pending remains blocked after an unrelated scene. When the reader
is enabled and cannot be opened ten times in a row, one popup per daemon run says that no games are
mounted and what to do.
Check: test (ordering and data loss). Tests: `test/unit.c` and `test/delete_integration_test.py`.
Source: audit findings 01 and 05.

## Non-goals

- Interpreting a failed read of system databases as proof that a title is absent.
- Deleting anything outside the game's library folder, even in a drive folder PS4Mount also uses.
- Treating unmount failure as successful deletion.

## Open questions

- Which exact scene names differ across firmware families and languages. Hardware validation is required
  before claiming broader delete-flow compatibility.
