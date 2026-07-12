# A pure-C fast path for large in-memory ORDER BY in SQLite

**Status: DRAFT for maintainer review — not published anywhere.**
(Internal sources: `PARSORT_PROTO_REPORT.md`, `PMA_TIMING_REPORT.md`,
`PORT_3533_REPORT.md`. All numbers from SQLite 3.53.3 amalgamation,
gcc -O3, Windows 11 / MSYS2-MinGW64, 10M-row tables; medians of repeated
runs — 5 runs for the results table, 3 for the spill diagnostics.)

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

Stock SQLite is *faster when it spills* than when it sorts the same data
entirely in RAM. The disk is not the reason: redirecting the spill to a
RAM-backed filesystem changes the time by only ~6% (the OS page cache
absorbs the I/O either way). The spill path wins for two CPU-level
reasons: it sorts small batches that fit in the CPU cache (one PMA at a
time instead of one 10M-element sort that thrashes the LLC), and its
merge phase reads sequentially, so the hardware prefetcher is effective.
The in-memory path, by contrast, traverses the sorted `SorterRecord`
list — random pointer chasing on every row. That gap is the opportunity
this patch targets; a fuller write-up is in `SPILL_ANOMALY_ANALYSIS.md`.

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

### Cross-platform validation (added 2026-07-12)

The table above is from Windows/MSYS2. We re-ran the same benchmark (same
deterministic 10M-row dataset, same flags, both binaries built by the same
compiler per platform) across three libcs and three CPU architectures —
native execution everywhere, no emulation. Speedups below are patched-serial
vs stock; full methodology and absolute times in `LINUX_BENCH_REPORT.md` and
`MULTIPLATFORM_BENCH_REPORT.md`:

| workload | glibc x86-64 | musl x86-64 | bionic x86-64 | **ARM64 Neoverse-N2** | Apple Silicon |
|---|---|---|---|---|---|
| 2-key INTEGER | 2.1× | 2.0× | 1.9× | **3.6×** | 2.7× |
| 3-key INTEGER | 2.1× | 2.0× | 1.7× | **3.5×** | 2.5× |
| 1-key TEXT (BINARY) | 2.2× | 2.0× | 1.9× | **3.4×** | 2.2× |

Output is byte-identical to stock (md5 over full result sets, serial and
threaded) in all five environments — 15/15 comparisons.

Two findings worth highlighting:

- **The gain tracks the memory system, not the C library.** Three libcs on
  the same x86-64 machine bracket a narrow 1.7–2.2×, while native ARM64
  reaches 3.4–3.6× — consistent with the cache-locality diagnosis above.
- **The spill-vs-in-memory anomaly is largest on ARM64**: stock TEXT sorts
  in 6.86 s when spilling to disk vs 13.16 s fully in memory (1.9×). On the
  architecture where SQLite is most widely deployed, the pathology this
  patch addresses is at its worst. (On Apple Silicon the anomaly is absent —
  in-memory is already faster there; glibc/musl/bionic sit in between at
  1.1–1.2×.)

On glibc/musl/bionic/ARM the win comes almost entirely from the serial
predecode + gather steps (their sorts are fast enough that the parallel sort
adds only ~2%); parallelism matters mainly on Windows/msvcrt, where it is
worth another ~2× on TEXT. Cloud-runner caveat: ARM64 and Apple numbers are
from shared GitHub Actions runners (2 and 3 vCPUs); ratios were stable
across sessions on ARM, noisier on macOS (2.2–2.9× across two sessions).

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

The patch and the spill path attack different halves of the problem:
spill gets its speed from cache-sized batch sorts plus sequential merge
reads, the patch from one-time key predecoding plus a compacted,
sequentially-iterable result. The patch still performs one large sort,
so it does not inherit spill's cache-sized-batch advantage — a deliberate
simplicity trade-off (we prototyped chunked in-RAM sorting and rejected
it: ~15% ceiling on cache-starved CPUs, ~0% on desktop CPUs, at the cost
of reimplementing an external merge sort in memory). In practice the
patched in-memory path was faster than stock's spill path outright in
six of our seven environments; the exception was a 2-vCPU VM with a
small last-level cache, where stock spill kept a ~9% edge. Details in
`SPILL_ANOMALY_ANALYSIS.md`.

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
- `fuzzcheck` (native 3.53.3 harness, fuzzdata1–8: 46,391 tests plus
  9,703 query invariants) run in four configurations on Linux/glibc —
  stock baseline, patched with the default guard, and patched with the
  guard force-lowered to 2 records (serial and threaded) so the fuzzer's
  small sorts actually exercise the fast path (7,492 engagements
  measured): 0 errors in all four.
- Official `threadtest3`: 0 errors out of 15 tests, on both the default
  and the force-lowered build.
- Sanitizers on a dedicated concurrent-sorter test (independent
  connections running simultaneous ORDER BY with checksum verification,
  rotating `PRAGMA threads` 1–4): ThreadSanitizer 0 data races in the
  patched code, default and force-parallel runs; AddressSanitizer +
  UBSan 0 findings (8 threads × 30k rows × 20 iterations). Details in
  `FUZZ_THREADTEST_REPORT.md`.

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
