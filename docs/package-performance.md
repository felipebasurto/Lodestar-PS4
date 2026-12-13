# Package checks, catalog scans and upload progress

These are **host measurements** from 13 December 2026. A PS4 hardware run is still
needed. The timings cover the operations in the table. They exclude network
latency, display painting, console registration and gameplay.

## Reproduce

From the repository root, with the baseline commit available locally, a C compiler,
Node 22 and the dependencies in `test/web` installed, run either command.

```sh
bash test/bench-transfer.sh
bash test/bench-transfer.sh build/lodestar-panel.pkg
```

The first command generates a synthetic package. The second uses a locally built
Lodestar app package. Neither sends a file anywhere. The script exports the old
sources from `df7147374406ebb3b11260e1dd7ff45d8b45a799` into a temporary directory
and compares them with the working tree. Set `BASE` to benchmark another revision
that uses the old file-based check.

## Workloads and results

A 30 November console snapshot contained 21 titles, 16 updates and 54 add-ons,
including 33 for one title. The C benchmark reconstructs those counts with 91
synthetic 16 KiB packages. It walks the directory, parses and groups the packages,
checks the selected updates and add-on counts, then repeats the walk with the
catalog intact. An empty catalog does not imply cold OS or drive caches.

The browser benchmark uses the actual web panel in jsdom, with local File slices
and simulated HTTP and upload progress. The two queue sizes reflect the 21-title
snapshot and the earlier 89-package USB audit in [the package spec](../specs/pkg.md).
They are stress scenarios. Each queue reuses one local package under distinct names.
The numbers below use the 6,619,136-byte Lodestar app package with 15 table entries.

| Operation | Baseline | Updated | Change |
| --- | ---: | ---: | ---: |
| Prepare 21 rows and process check replies | 140.27 ms | 32.95 ms | 4.3× faster |
| Process 100 progress events with 21 rows | 275.75 ms | 1.058 ms | 261× faster |
| Process 21 completions | 108.76 ms | 11.63 ms | 9.4× faster |
| Prepare 89 rows and process check replies | 2,943.91 ms | 47.05 ms | 62.6× faster |
| Process 100 progress events with 89 rows | 1,467.18 ms | 0.802 ms | 1,829× faster |
| CPU for those 100 progress events | 1,623.26 ms | 1.051 ms | 99.94% less |
| Process 89 completions | 2,774.38 ms | 31.46 ms | 88.2× faster |
| C package check | 49.75 ms | 3.75 ms | 13.3× faster |
| CPU per C check | 42.90 ms | 3.73 ms | 91.3% less |
| Empty catalog, 91 packages | 3,841.25 ms | 636.22 ms | 6.0× faster |
| CPU for that catalog | 3,128.43 ms | 549.59 ms | 82.4% less |
| Unchanged catalog, 91 packages | 0.539 ms | 0.466 ms | Within run variation |
| Request body per check | 4,194,304 B | 15,760 B | 99.62% less |
| Peak mapped bytes per check | 4,276,224 B | 65,536 B | 98.47% less |
| Temporary file writes per check | 4,194,304 B | 0 B | Eliminated |
| Built PS4 payload | 2,706,808 B | 2,710,384 B | 3,576 B larger |

These are medians from three runs on an Apple M4 with Apple Clang 21 (`-O2`),
Node 22.22.3 and jsdom 24. For each queue size the panel runs three times per
invocation. The C figures use the median of three per-run medians (31 checks
and five fresh catalogs per invocation). CPU is process time, including Node's
other threads. Machine load varied during this run. Timing ratios should be
treated as estimates. For example, the 89-row progress samples ranged from
1,011 to 3,351 ms before and 0.513 to 1.513 ms after. For the empty catalog the
per-run medians ranged from 2.42 to 5.60 s before and 0.32 to 1.25 s after.
The 100× target was reached for progress handling. The full transfer still
requires all package bytes. The deterministic checks below guard behavior in CI.

## What changed

- The panel reads up to 16 KiB locally and uses the table to choose a contiguous
  prefix ending after the padded keys and param.sfo entries. Unusual layouts can
  still use 4 MiB. The server validates original bytes. Existing clients can
  continue to send up to 16 MiB. An upload still sends the full file and undergoes
  independent validation.
- The C replay copies the request into Lodestar's mapped allocator and uses the
  prefix length observed in the browser benchmark. The old path writes it through
  `durable_replace`, checks it from disk and unlinks it. The new path borrows
  the worker's body. Both must match the full-file result and each other's
  decision digest. Mapped bytes include page rounding for the body and parser
  buffers. They exclude stack, libc heap, kernel caches and other requests.
  Temporary writes are logical bytes staged by this path. The borrowed prefix
  needs no disk allocation or fsync. The binary grew by 0.13%, mostly from
  the extra panel code embedded in the payload.
- Once staging was removed, modular exponentiation accounted for most of the
  remaining check time. Using 64-bit limbs where supported and combining the
  multiplication and reduction passes also helps uncached catalog reads. A
  faster initialization experiment saved little. A window table cost another
  4 KiB of stack per invocation and added exponent-dependent memory access,
  so the shipped path keeps the existing exponent loop.
- The panel limits checks to two at a time, waits for the selected batch and
  updates the active progress element and text in place. Upload completions
  update the affected row. Files added after Send wait for the next Send.

## Regression checks

`bash test/run.sh` checks independent RSA vectors, a one-byte-short padded
entry, offsets, file and memory decisions, uploads and catalog grouping.
`bash test/fuzz/run.sh 30 pkg http` compares the two parsers on mutated inputs
and exercises request framing. Run `npm test` from `test/web` for prefix sizes
and contents, concurrency, late responses, batch ordering, cancellation, retry
and progress. These checks use outcomes and byte counts instead of timing limits.

Before release, repeat a mixed game, update and add-on batch on the console,
cancel and retry a transfer, verify the destination and compare scan timings
with the same USB drive. Validate the Linux x86-64 loader in CI as well.
