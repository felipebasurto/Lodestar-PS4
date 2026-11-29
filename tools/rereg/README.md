# rereg: re-register installed games after a database rebuild

When the PS4 flags its database as corrupted it offers a rebuild on the next boot. The
rebuild runs in safe mode, **without the jailbreak's patches**, so packages signed for
the jailbreak (and homebrew tiles) are not picked up again: their rows are gone and the
games vanish from the menu. The files themselves stay in `/user/app` — nothing is
copied or deleted either way.

`rereg` asks the system to register those titles again, one at a time, through
`sceAppInstUtilAppInstallTitleDir`, the same call Lodestar uses for its own games.
ShellCore writes the database rows itself; this payload never touches a database file
and copies nothing.

## What it does

1. Refuses to run when a mount daemon (Lodestar, PS4Mount) holds the shared lock port
   9032, or while the `app.db-corrupt` marker exists. Registration must not race a
   daemon and cannot fix a database the system still considers damaged.
2. Walks `/user/app` and tries to register every title folder that still has its
   `app.pkg` (empty leftovers of unmounted games are skipped).
3. Writes one line per title to `/data/rereg.log` and shows a notification at the end.

Titles already registered do not need it and are not harmed: the call is a no-op for
them. Titles installed the retail way (disc or PSN, which the rebuild does pick up on
its own) may answer `0x80a30013`; that is expected and means nothing needed doing.
The count `ok=… already=… fail=…` in the log tells the story; any other error code
next to a title you expected to recover deserves a closer look before retrying.

The menu entries can appear right away or after a normal restart. Never answer a
rebuild prompt with another rebuild: the rows written this way survive a normal
reboot fine.

## Build

With the [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) installed at the
commit `build.sh` uses:

```sh
make                      # or: PS4_PAYLOAD_SDK=/path/to/sdk make
# macOS with keg-only Homebrew LLVM:
LLVM_CONFIG=/opt/homebrew/opt/llvm@17/bin/llvm-config make
```

## Use

1. The console must be jailbroken and running GoldHEN; registration in safe mode is
   exactly what does not work.
2. Send `rereg.elf` to the BinLoader port: `cat rereg.elf > /dev/tcp/<ps4-ip>/9090`
   (or with `nc <ps4-ip> 9090 < rereg.elf`), or any payload loader you prefer.
3. Wait for the end notification and read `/data/rereg.log` over FTP.
4. Check the menu. If the entries do not appear right away, restart the console
   normally once.

## What it does not do

- It does not restore games whose files were actually deleted (check sizes in
  `/user/app/<title id>` first; a folder with no `app.pkg` is skipped).
- It does not restore save data — saves live under `/user/home` and survive a
  database rebuild on their own.
- It does not re-register games mounted from USB by Lodestar/PS4Mount: those belong
  to the daemon's own scan and registration flow, and the lock guard keeps this tool
  out of their way.
