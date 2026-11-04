# AI Handoff: Locality Lab

Date: 2026-11-04. Research branch: `codex/locality-lab-20261104`.
Base: `c-port-release`, commit `0afec3f51b953e41a339e3ee2564254ed88f7e3a`.
This is an additive research snapshot. No SQLite engine changes are included.

## Read First

All following paths are relative to `research/locality-lab-2026-11-04/`:

1. `README.md`: workload, methodology, reproduction and limitations.
2. `ADAPTACYJNY_PLAN_2026-11-04.txt`: source inventory, corrected interpretation
   of the 12.4x result and the design of a cooperative adaptive controller.
3. `audits/ctrader-2026-11-04/REVIEW.txt`: independent review of the cTrader
   SQLite audit, three defective benchmark gates and recommended controls.
4. `RAPORT_2026-11-04.txt`: detailed timing tables and phase observations.
   Read it together with the later adaptive plan, not as a universal speed claim.

## Findings And Limits

- SQLite gather physically copies sorted records into contiguous RAM. It does
  not allocate objects directly in L1/L2/L3 or create a hardware L4 cache.
- RAM staging, prefetch, hot-field packing, tiling and helper threads can help
  cooperative, memory-limited workloads. ISA labels alone cannot select a safe
  data transformation for arbitrary EXE/DLL/SYS files.
- The illustrative 12.4x result combines layout, copying only 32/128 record bytes,
  loop interchange, eight reuse passes and overlap. Same-thread tiling was
  about 109 ms; adding one physical helper reduced this to about 64 ms.
- IMPORTANT: the eight passes repeat identical arithmetic on unchanged input.
  The reduction could even be computed once and multiplied. This is a locality
  microbenchmark, not a representative application algorithm or Windows/FPS gain.
- Full-record gathering can lose: one-pass AVX case approximately 90 -> 199 ms.
  Do not permanently blacklist full-record copies either: reuse changes the cost.
- No kernel, driver, game, GPU, writeback or concurrent-mutation acceleration
  was demonstrated. No system configuration or security protections were changed.
- Profiling/learning has overhead; a general guarantee of zero slowdown is not
  established. Safe adapters and a no-intervention option are essential.

## Evidence Versions

| Dataset | Measured executable | Status |
|---|---|---|
| `full-2026-11-04` | `locality_bench_v1.exe` | 2155 samples; exploratory; requested 32 KiB pipeline budget was actually 64/128 KiB |
| `controls-2026-11-04` | `locality_bench_measured_v2.exe` | 1240 samples; corrected allocation, matched source in `locality_bench_measured_v2.cpp` |
| `final-smoke` | `locality_bench.exe` | 170 samples across 10 kernels / 17 methods; final error-handling hardening |

The final executable also passed injected pipeline cancellation self-tests.
Long performance tables refer to v1/v2, not to the later hardened executable.
No exact v1 source snapshot was preserved; do not imply otherwise.

The 3395 main measured samples were checked for invalid results, NaN/Inf,
duplicate sample keys and missing repeats: none found. This is not a rerun.
Per-method order was randomized, NOT counterbalanced. There were five measured
trials plus warm-ups. Background load/frequency was uncontrolled; allocation,
initialization and first-touch were excluded. Raw spread must be retained.

Hardware: Windows, Ryzen 9 5950X, 16 physical / 32 logical processors;
32 KiB L1D and 512 KiB L2 per core; two distinct 32 MiB L3 domains.
The selected physical helper cores shared the consumer's L3 domain.

## cTrader Audit Transfer

Reviewed the private `peteraangelic-pixel/Ctrader` repository and preserved
sources. The SQ01-SQ08 entries are reusable engineering patterns, not eight
new universal acceleration algorithms. In pinned SQLite Arena `b875f02`:

- the no-gather build called stock still retains predecode/fast sort;
- a workflow hashes printed elapsed time instead of actual result records;
- bad SQL in `bench_orderby` can report exit 0; setup errors can also continue.

These defects do not automatically invalidate older, separate upstream-baseline
experiments. This session inspected their saved probes, not reran those C probes.
Historical speedtest1 reporting was approximately neutral (77.10 / 77.18 s),
not a general SQLite speedup. Million-test claims were not rerun here.

The reviewed `components/benchmark_protocol.py` passed seven new small isolated
tests. The test script is included, but requires the separate cTrader source
and its exact reviewed SHA-256. It does not use trading data or place orders.
Do not copy unrelated private financial material into public repositories.

## Next Work

1. Strengthen measurement gates: exact expected methods/seeds/counts, finite
   values, unique keys, explicit path identity, fail-closed error handling.
2. Adopt counterbalanced paired schedules, fixed-input drift controls and
   multiple input seeds. Preserve all outcomes, including regressions.
3. Benchmark distinct per-pass operations, real outputs, mutation/writeback,
   global barriers and a real application workload against an optimized baseline.
4. Build an adaptive controller only around a known operation/adapter, with
   explicit ownership, mutation and numeric semantics. Include profiling,
   packing, synchronization and writeback costs; measure p95/p99 and CPU budget.
5. Observe arbitrary processes before proposing interventions. No generic
   object relocation, kernel patches, driver replacement or anti-cheat injection.

## Collaboration Rules

- Keep historical CSV/logs, measured sources and binaries immutable. Add a new
  version/dataset directory for further work; do not silently overwrite evidence.
- Record source/executable hashes, compiler flags, hardware, input and schedule.
- Treat a report, source inspection, negative probe and full validation as
  different evidence levels. Never equate a checksum match with overall safety.
- No `all.test` was run for this research. Do not start it merely to reproduce
  the small lab. Do not present this branch as production-ready SQLite.
- This branch was published with the user's permission. No merge to the
  default branch, release, forum post or external distribution was requested.

## Reproduction And Integrity

See the lab README for PowerShell build/run commands (Windows + MinGW required).
`verify_manifest.py` uses Python's standard library to validate the frozen
payload against `MANIFEST.json`. Binary files are deliberately preserved as
research evidence, not recommended for installation as a system optimizer.
Publication attributes disable line-ending conversion for the archived payload.

Original workspace: `C:\Users\Vizua\Documents\sqlite super`.
External paths in historical reports describe provenance and may not exist on
another machine. Use repository-relative lab paths for the standalone benchmark.
