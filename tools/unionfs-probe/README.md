# unionfs probe (issue #44)

[En español](README.es.md)

A standalone one-shot payload that answers one question: **does the PS4 9.00 kernel
accept `unionfs` mounts?** If it does, Lodestar could stack a writable layer over a
game's files instead of copying them — that is what issue #44 needs to know.

The probe is deliberately separate from the daemon: it is not built into the release
payload and it changes nothing on the console beyond its own scratch folder.

## What it does

1. Creates `/data/lodestar-probe/` with two scratch layers: `lower/` (with
   `lower.txt` and `shared.txt` reading "shared: from lower") and `upper/` (with
   `upper.txt` and `shared.txt` reading "shared: from upper").
2. **Variant with options**: `nmount` with fstype `unionfs` covering `lower/`, upper
   layer `upper/`, options `copymode=transparent` + `notime`. Records the return code
   and errno. If it mounts, it lists the merged directory (both `upper.txt` and
   `lower.txt` should appear), reads `shared.txt` (the upper copy should win), and
   unmounts.
3. **Variant without options**: the same mount with no options at all, recording the
   errno, verifying the listing, and unmounting.
4. **Game step, only if step 2 or 3 succeeded** and a game is running (a
   `-app0` entry under `/mnt/sandbox/pfsmnt/` in the mount table; the Lodestar panel
   app itself does not count): stacks unionfs over that `-app0` path with `upper/` as
   the upper layer, checks that `upper.txt` shows up in the merged listing, and
   unmounts immediately. The game tree is only ever listed — nothing is written into
   it, and the system's own layer is never touched.
5. Writes every step, errno and listing to `/data/lodestar-probe/result.txt`, and
   shows one popup in English and Spanish with the verdict.

## Safety

- Scratch files only under `/data/lodestar-probe/`; the probe writes nowhere else.
- Every mount it makes is unmounted before the payload returns, and the original
  filesystem type is checked afterwards.
- Game directories are only read (listing), never written. Any copy-up a unionfs
  would do lands in `upper/`, which is the probe's own scratch folder.
- The probe never exits through libc `exit()`; it returns from `main()` the way
  `benchdisk` does.

## Build

```sh
bash tools/unionfs-probe/build.sh
```

Produces `build/unionfs-probe.bin` (binboot raw loader + ELF, same packaging as
benchdisk). Set `PS4_PAYLOAD_SDK` if the SDK is not at `build/sdk-local`.

## Run

Send `build/unionfs-probe.bin` to the console with the usual payload loader
(binloader, GoldHEN, or the loader you use for Lodestar itself). It runs once and
finishes. Then read:

```
/data/lodestar-probe/result.txt
```

## Reading result.txt

- `variant-opts nmount ... errno=0` (or `variant-plain`) — the mount was accepted;
  unionfs works on this kernel.
- `errno=45` (`Operation not supported`) or `errno=78`/`ENODEV`-family values — the
  kernel refuses unionfs; the errno says how.
- `mounted fstype=unionfs` plus `has upper.txt=1 lower.txt=1` — the merge works.
- `shared.txt content="shared: from upper"` — the upper layer shadows the lower one,
  which is the behavior issue #44 needs.
- `game ...` lines — whether the same mount works over a running game's `-app0`
  sandbox, and `after-unmount fstype=` confirming the original mount is restored.

Paste the file into issue #44 (or attach it) so the decision can be made on evidence.
