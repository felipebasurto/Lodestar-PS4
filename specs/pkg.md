# PKG and param.sfo spec

Governs: `src/pkg.c` and `src/pkg.h`, with consumers in `src/check.c`, `src/main.c`,
`src/catalog.c` and `src/upload.c`.
Sources: psdevwiki PKG/Param.sfo notes, the user's Toshiba library (read-only measurement on
2026-11-25: 89 readable pkgs, 11 to 54 PKG entries, 9 to 44 param.sfo entries), and the PS4-native
memory constraints in `specs/ps4-native.md`.

## Rules

### PKG-1: the PKG entry cap is a validity bound, not a memory layout
A pkg may have at most `PKG_MAX_ENTRIES` entries. The reader stores the entries the file actually
has, not a fixed worst-case table for every open pkg. Each retained entry is the raw 32-byte table
record needed for lookup and decryption; parsed copies of fields already present in that record are
not duplicated. Rejecting a pkg above the cap is unchanged; memory use must scale with the real entry
count.
Check: test (external file format and large input space). Test: `test/unit.c` › `test_pkg_reader`.
Source: rewrite memory audit 2026-11-25.

### PKG-2: param.sfo keeps decision metadata, not unbounded unknown strings
`param.sfo` is external input. The parser validates every key/data offset it accepts and keeps at most
128 entries (the historical cap). Keys are kept to 31 bytes and string values to 95 bytes, NUL-terminated;
integers are exposed as little-endian u32. Those bounds cover every key and value PS4Mount consumes and every
real title/value measured in the Toshiba library (longest key 24 bytes, longest title 72 bytes). Longer unknown
strings such as PUBTOOLINFO are truncated evidence, not decision metadata.
Check: test (external file format and memory ownership). Test: `test/unit.c` › `test_sfo`.
Source: rewrite memory audit 2026-11-25.

### PKG-3: malformed structure fails closed
Truncated tables, out-of-range offsets, impossible lengths and unreadable entries fail the parse or
entry read. Integer entries whose length is not exactly four bytes, keys without a NUL terminator inside
the file, empty strings, and strings without their final NUL are malformed too. Validate all declared
entries, including those beyond the retention cap. They are never partially
trusted as valid metadata.
Check: test. Tests: `test/unit.c` › `test_sfo`, `test_pkg_reader`; fuzz target `test/fuzz/fuzz_pkg.c`.
Source: existing parser design; strict-parser audit 2026-11-29.

### PKG-4: the 4 KiB PKG header is parse input, not retained state
`pkg_open` may read the fixed header while parsing, but the open object keeps only decision fields derived
from it. The full header is not retained for every open pkg. The content-type byte needed for add-on data
classification is distilled explicitly during the parse.
Check: test (memory ownership and external file format). Test: `test/unit.c` › `test_pkg_reader`.
Source: rewrite memory audit 2026-11-25.

### PKG-5: license-only add-ons (`0x1c`) derive declared size from the CNT body bounds when `0x430` is zero
Official PS4 CNT packages without a PFS image — specifically license-only add-ons (`content_type == 0x1c`) —
legitimately leave the PFS header block (`0x410` `pfs_offset`, `0x418` `pfs_size`, `0x430` `pkg_size`) at zero
and record their total container size in the standard CNT header (`0x20` `body_offset` + `0x28` `body_size`).
When `0x430` is zero on a `0x1c` package with `pfs_offset == 0` and `pfs_size == 0`, `pkg_declared_size` derives
`body_offset + body_size` after checking `body_offset >= 0x2000`, `body_size > 0`, and no `uint64_t` overflow.
Both `pkg_open` and `catalog.c` (`is_short`) use the same rule. Non-`0x1c` packages with `0x430 == 0` and
packages where both `0x430` and the CNT body bounds are zero remain rejected as damaged (PKG-3).
Check: test (external file format; real regression on BO1/BO2 `0x1c` unlockers).
Tests: `test/unit.c` › `test_pkg_reader`, `test/catalog_test.c`.
Source: hardware DLC header inspection (`CODBO2SEASONPASS`, `CODBO2CSMTICPACK`), 2026-11-29.

### PKG-6: the same package bytes give the same check in memory and on disk
Given the same prefix and firmware, the two checks must agree on recognition, kind,
declared size, compatibility, installation eligibility, warnings and displayed metadata.
The memory reader must not modify the caller's bytes. Validate ranges against the
actual body length before allocating entry buffers, including padding to 16 bytes.
An offset inside the declared package is insufficient if the data did not arrive.
Check: test (file format and network boundary) in `test/unit.c` and differential
fuzzing in `test/fuzz/fuzz_pkg.c`.
Source: package transfer performance work, 2026-12-13.

### PKG-7: package checks preserve the RSA-2048 arithmetic contract
The package reader's modular exponentiation takes and returns 256-byte big-endian
numbers. For a full-width odd RSA modulus the result must equal the input raised to
the supplied exponent modulo that modulus, including leading zeroes, carries across
word boundaries and inputs at or above the modulus. No key or decision cache may
carry over between checks.
Check: test (public arithmetic contract at the package boundary) in `test/unit.c`,
with independent modular exponentiation vectors and the package fixtures.
Source: package verification CPU measurements, 2026-12-13.
