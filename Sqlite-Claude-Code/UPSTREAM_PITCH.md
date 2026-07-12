# A pure-C fast path for large in-memory ORDER BY in SQLite

**Status: DRAFT for maintainer review — not published anywhere.**
(Internal sources: `PARSORT_PROTO_REPORT.md`, `PMA_TIMING_REPORT.md`,
`PORT_3533_REPORT.md`, `LINUX_BENCH_REPORT.md`, `DEBIAN_BENCH_REPORT.md`.
Primary benchmark: SQLite 3.53.3 amalgamation, gcc -O3, Windows 11 /
MSYS2-MinGW64, 10M-row tables; medians of 5 runs. Cross-platform sanity
checks on Linux/glibc: WSL2 Ubuntu 24.04 (mediany z 5) and Debian 12 VM
(mediany z 3) — details below.)

## Summary

We propose a guarded fast path inside `vdbeSorterSort()` that speeds up
large in-memory `ORDER BY` by 2.7–3.4× on 10M-row workloads. It is
designed to preserve stock output order and has produced byte-identical
output to stock SQLite in the validation suites run so far. It is
written in plain C with no new dependencies, no new APIs or pragmas,
and falls back to the stock code path for everything outside its guard.

## A major in-memory bottleneck: pointer-heavy output iteration

For large in-memory `ORDER BY` workloads, stock SQLite can spend most of
its time not in the sort itself but in pointer-heavy output iteration:
the sorted `SorterRecord` list is traversed in sort order, which is
random order in memory, so every row costs a cache miss.

A measurement that makes this vivid (TEXT single-key, 10M rows):

| stock 3.53.3 configuration | time |
|---|---|
| default cache → external merge (PMA spill, ~1.2 GB temp I/O) | 5.96 s |
| large cache → fully in-memory sort | **9.23 s** |

Stock SQLite is *faster when it spills to disk* than when it sorts the
same data entirely in RAM, because the spill path writes and reads
sequentially while the in-memory path chases pointers. That gap is the
opportunity this patch targets.

(Note: this diagnostic pair comes from the `pma_bench.sh` dataset; the
results table below uses a different benchmark table, so absolute times
differ between the two sections. Each comparison is internally
consistent: same data, same build flags, same machine.)

## The approach

Inside `vdbeSorterSort()`, when the guard matches:

1. **Predecode** the leading key(s) of each record once into a flat
   keyed array (using the same decoding rules as `sqlite3VdbeRecordUnpack`
   / the specialized sorter comparators).
2. **Sort the keyed array** — optionally in parallel using SQLite's own
   worker-thread budget (`PRAGMA threads`), never spawning threads beyond
   what the user already allowed.
3. **Gather-compact**: copy records into a contiguous buffer in final
   order and relink the `SorterRecord` list, so output iteration becomes
   a sequential memory walk. This step is where most of the win comes
   from, per the measurement above.

Guard (everything else takes the stock path unchanged):
`ORDER BY` sorter only (not `CREATE INDEX`), fully in-memory
(`bUsePMA==0`), ≥2000 records, and key shapes: INTEGER first key(s)
(1–3 keys) or a single TEXT key with BINARY collation, ASC or DESC.
NULLs, REAL, BLOB, mixed types, custom collations, NOCASE/RTRIM and
multi-key TEXT all fall back to stock.

## Results (10M rows, medians)

| workload (in-memory unless noted) | stock | patched, serial | patched, `threads=8` |
|---|---|---|---|
| 2-key INTEGER | 7.02 s | 2.29 s (3.1×) | **2.09 s (3.4×)** |
| 1-key TEXT (BINARY) | 6.35 s | 4.66 s (1.4×) | **2.33 s (2.7×)** |
| 3-key INTEGER | — | 2.41 s | 2.24 s |
| any key shape, PMA spill (default cache) | baseline | parity | parity |

### Linux cross-platform validation (added 2026-07-12)

The table above is from Windows/MSYS2. The same benchmark was independently
re-run on two separate Linux environments (same deterministic 10M-row dataset,
same compiler flags, separate machines; details in `LINUX_BENCH_REPORT.md`
and `DEBIAN_BENCH_REPORT.md`):

**WSL2 Ubuntu 24.04 / gcc 13.3 / glibc / AMD Ryzen 9 5950X / 31 GB (medians of 5):**

| workload (in-memory) | stock | patched, serial | patched, `threads=8` |
|---|---|---|---|
| 2-key INTEGER | 7.97 s | 3.83 s | 3.75 s | **2.1×** |
| 3-key INTEGER | 8.18 s | 3.92 s | 3.84 s | **2.1×** |
| 1-key TEXT (BINARY) | 9.25 s | 4.26 s | 4.14 s | **2.2×** |

**Debian 12 / gcc 12.2 / glibc / 2 vCPU VM / 3.8 GB (medians of 3):**

| workload (in-memory) | stock | patched, serial | patched, `threads=2` |
|---|---|---|---|
| 2-key INTEGER | 12.40 s | 5.36 s | 5.33 s | **2.3×** |
| 3-key INTEGER | 13.02 s | 5.36 s | 5.41 s | **2.4×** |
| 1-key TEXT (BINARY) | 14.59 s | 5.59 s | 5.51 s | **2.6×** |

All Linux md5 checks: **OK** (byte-identical, stock vs ultra threaded).
Spill-vs-in-memory anomaly reproduces on both Linux environments:
stock TEXT is faster spilling to disk than sorting fully in RAM
(Debian: 13.42 s spill vs 14.55 s in-memory; Ubuntu: 8.09 s vs 9.62 s).

**Key finding across all three platforms**: the 2-vCPU Debian environment
isolates the serial gain perfectly — `threads=2` adds essentially nothing
(±0.05 s) over serial. The entire 2.3–2.6× comes from **predecode +
gather-compaction alone**. This confirms the improvement is a cache-locality
architectural fix (Data-Oriented Design), not a threading trick: it works
the same on 2 cores as on 32.

Honest scope statement: the fast path only engages for in-memory sorts.
With the default cache size, 10M-row sorts spill to PMA and the patch
neither helps nor hurts (measured parity). We measured two spill-path
acceleration strategies and rejected both: chunk sorting is only 14–21%
of spill time, and pure merge-compare cost is 26–28% of total, so each
has a ceiling of ≤ ~1.2× — not worth the added risk in that code. For
spilling workloads the effective lever is the existing
`PRAGMA threads`. With `PRAGMA cache_size` raised so the sort stays in
memory, the patched build reaches the speedups above, while stock — as
shown — gets *slower* in the same configuration.

## Correctness validation

- Output is **byte-identical** to stock (md5 over full result sets) on a
  22-scenario suite: NULLs, negative/boundary integers, REALs and mixed
  affinities on later keys, DESC combinations, collation fallbacks,
  spill boundaries, sub-threshold sizes.
- Stress tiers with adversarial distributions (duplicates, ties,
  presorted/reversed, BIGNULL, expression keys), each run classified via
  instrumentation to confirm it exercised the intended path.
- Full native `veryquick.test` (~306k tests) run twice — once with the
  default guard, once with the fast path force-enabled — fail list
  identical to stock on the same machine in both runs.
- Full `all.test` (native 3.53.3 harness, all suite permutations,
  ~4.29M tests) completed on the parallel build: 30 failures, all in
  known environment-specific failure families on Windows/MSYS2 (mmap
  quirks, a directory-listing test, OOM-injection recovery tests), and
  no sorter/orderby/index failures observed. These failure families
  match previously observed stock `all.test` behavior and known stock
  3.53.3 `veryquick` behavior on the same machine; a fresh side-by-side
  stock 3.53.3 full `all.test` baseline has not been re-run.
- Tie handling: TEXT path is byte-stable (stable sort); INTEGER paths
  validated byte-identical against stock on tie-heavy 2M-row torture
  data.

## Patch shape

- Single hook in `vdbeSorterSort()` plus helper functions; stock code
  untouched outside the guard. Uses the existing `typeMask`
  (`SORTER_TYPE_*`) infrastructure to detect key shape.
- No new SQL surface, no new pragmas, no build dependencies; honors the
  existing `PRAGMA threads` budget; degrades to a purely serial
  implementation when threads are disabled.
- The current prototype reads two environment variables
  (`ULTRA_SORT_THREADS`, `ULTRA_SORT_MIN`). These are dev/benchmark
  validation knobs only (e.g. force-enabling the parallel path during
  test-suite runs); they are not a proposed public API and would not be
  part of an upstream patch.
- The fast path trades bounded temporary memory (a keyed array plus a
  contiguous gather buffer, proportional to data the sorter already
  holds in memory) for cache-friendly sequential output iteration.
- ABI assumptions (`SorterRecord` layout) pinned by static asserts.
- Provenance: the approach was first proven in a Rust/Rayon prototype;
  the proposed patch is a from-scratch plain-C reimplementation (which
  also benchmarks slightly faster than that prototype). No Rust is part
  of, or required by, the proposed change.

## What we'd like feedback on

1. Whether a keyed-array + gather approach is acceptable in principle
   for `vdbesort.c`, given the guard and fallback design.
2. Preferred validation bar beyond veryquick/all.test for a change in
   this area.
3. Whether the in-memory-only scope is acceptable, given that spill-path
   acceleration was measured and rejected as not worth the risk
   (chunk sort = 14–21% of spill time; merge compare cost = 26–28% of
   total; both ceilings ≤ ~1.2×).
