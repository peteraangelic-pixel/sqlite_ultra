# Locality Lab

Windows/x86-64 resident-memory experiment inspired by SQLite gather-compaction.
This is a cooperative data-layout benchmark, NOT a system-wide accelerator,
hardware L4 cache, injected DLL, driver, or game optimizer.

Follow-up audit: [cTrader SQLite findings](audits/ctrader-2026-11-04/REVIEW.txt).
It verifies the archived harness defects and reusable measurement protocol,
and records limitations of this lab's randomized (not counterbalanced) trials.

Evidence versions: `full-2026-11-04` used `locality_bench_v1.exe` (exploratory);
`controls-2026-11-04` used the preserved `locality_bench_measured_v2.exe` and
matching `locality_bench_measured_v2.cpp`. The current executable adds bounded
CLI staging, cancellation/join on validation or thread-start failure, and a
`--self-test` failure-injection check. It was rebuilt and smoke-tested, but the
long performance tables refer specifically to the preserved v1/v2 binaries.

## Reproduce

```powershell
.\locality-lab\build.ps1
.\locality-lab\locality_bench.exe --self-test
.\locality-lab\run.ps1 -Plan Smoke -Repetitions 1
.\locality-lab\run.ps1 -Plan Full -Repetitions 5
.\locality-lab\run-controls.ps1 -Repetitions 5
.\locality-lab\summarize.ps1 -ResultsDirectory '.\locality-lab\results-TIMESTAMP'
```

Requires MinGW GCC at `C:\msys64\mingw64\bin`. The executable is statically linked.
No administrator access or system setting changes. The full plan requires AVX2,
SMT and at least three available physical cores in processor group 0. It refuses
an individual case if its conservative memory estimate exceeds half of available
physical RAM. This is not a cross-platform hardware certification suite.

## Workload

- 128-byte records, 32-byte useful payload, permutation without replacement.
- Q16.16 nonnegative fixed-point values: `v = ((v + (v << 1)) >> 2) + 16384`.
  Input range 0..65535; intermediates stay in range; uint32 arithmetic defined.
  Eight lanes per record, exact comparisons to the scalar reference.
- Float32: eight lanes; float64: four lanes. Each round `v = v * .75 + .125`.
  No fast-math or FMA contraction. Reduction in 1024-record blocks; relative
  validation tolerances 5e-6 / 1e-11 respectively. This validates the requested
  reduction, not a mutating application. In the current executable an additional
  unreported warm-up also checks every gathered payload (including each pipeline
  slot) byte-for-byte against the expected logical order; full-record gather
  checks all 128 bytes. These checks are disabled for measured trials.
- Scalar, legacy MMX, SSE/SSE2, AVX/AVX2 kernels. Scalar loop and SLP automatic
  vectorization disabled. Scalar FP still uses scalar XMM instructions, which
  must not be confused with packed SSE. AVX kernels have explicit target
  attributes and CPU/OS-state detection via GCC's CPU support builtins.
- MMX uses explicit assembly, with EMMS before returning to floating-point code.
  Its scalar reduction/stores make it a legacy implementation example, not a
  claim of optimal historical MMX throughput or an exhaustive ISA comparison.
- One or 32 arithmetic rounds; one or eight traversals of unchanged data.
  This does not imply that every arithmetic-heavy algorithm behaves similarly.

## Methods

| Mode | Timed operation |
|---|---|
| direct | Known random indices, single consumer |
| linear | Original records in physical layout order; locality control |
| prefetch | Direct random plus software prefetch 24 records ahead |
| pack | Gather useful payload once, then all traversals |
| packed_only | Only computation on previously packed data; preparation excluded |
| dependent | Next address loaded from current record; known head every 1024 records |
| indexed_two_lines | Indexed control also loading the cache line containing next |
| pack_chain | Traverse the dependent chain to gather, then compute |
| tiled | Same-thread gather and reuse within a bounded tile |
| pipeline_1 / pipeline_2 | One consumer plus one / two physical-core producers |
| pipeline_smt | Producer on consumer's SMT sibling, not an extra physical core |
| pipeline_helper_smt | Two producers sharing a separate physical helper core |
| direct_2 / direct_3 | Direct computation using two / three physical cores |
| gather_full | Copy complete 128-byte records in traversal order, then compute |
| full_only | Computation on those rearranged full-size records; copy excluded |

`gather_full` / `full_only` / `pipeline_helper_smt` are follow-up controls not in the first full plan.
They isolate reordering from hot/cold separation: `pack` copies only 32/128 bytes,
whereas SQLite gather copies the full serialized record. These mechanisms must
not be conflated.

Stages are 32 KiB, 256 KiB, 2 MiB, 64 MiB, 256 MiB TOTAL per pipeline, divided
between two slots per producer. Producer and consumer use acquire/release
ownership. Waits use PAUSE and periodically SwitchToThread; CPU overhead includes
these waits. Each worker has a fixed round-robin block stream; consumer preserves
logical block order. Stage capacity is rounded to 64 records and capped at the
input size. The current executable rounds to 64-record units and reports actual
allocation separately. IMPORTANT: the initial v1 full run rounded to at least
1024 records PER SLOT, making the requested 32 KiB pipeline budgets actually
64/128 KiB. Use the corrected `staging_controls` results for size comparisons.

Tiling and pipelines perform all reuse passes before releasing a tile. This
requires independent, unchanged records and associative aggregation. They are NOT
valid transformations if a whole-dataset barrier, cross-record dependencies,
mutation, or externally visible traversal order must be preserved.

## Timing And Controls

- Five measured trials with five different seeds; same data/seed for paired
  methods. One additional unreported warm-up trial. Method order shuffled.
- Main and helper affinities are chosen from Windows physical-core topology,
  not logical index assumptions. SMT sibling tested separately; cache masks,
  topology, compiler and memory availability saved in logs. Only group 0 used.
- QueryPerformanceCounter wall timing; GetProcessTimes user/kernel sums include
  ALL process threads. For tiny tests CPU-time quantization limits usefulness.
- Data, indices, packed destination and scratch pages allocated and touched
  outside the timed interval. Full setup/generation/allocation and process
  launch are NOT included. These are resident steady-state costs, not cold
  startup or end-to-end application runtime.
- Timed `pack` DOES include gathering. Pipeline time includes worker thread
  startup, synchronization, fill/drain and joining. `packed_only` / `full_only`
  explicitly do NOT include preparation and must not headline one-shot gains.
- A 96 MiB eviction-buffer read/write sweep precedes each method. This reduces
  cache warmth but is NOT a guaranteed flush of every private/shared cache.
  No hardware cache-miss counters or memory-controller counters collected.
  Consequently results cannot identify a specific cache level as the cause.
- Source initialization touches complete records. Packed scratch is present
  even for direct methods; that reserve is NOT itself claimed as an optimization.
  Source size, useful payload size, indices, stage and eviction buffers all
  contribute to the footprint. Direct and packed implementations deliberately
  have different access patterns, not different arithmetic.
- Sorting/permutation discovery is not timed: the access order is supplied as
  application knowledge, analogous to SQLite already having sorted pointers.
  Chain gathering DOES include discovering successive addresses. The chain
  `dependent` has 1024-record dependent stretches, not a single fully serial
  entire graph; `pack_chain` follows one uninterrupted chain. The latter receives
  LESS advance address knowledge. Do not treat their comparison as identical
  address-discovery semantics.
  `next` occupies a separate source cache line; compare with `indexed_two_lines`
  to avoid attributing this extra traffic solely to dependency latency.
- Read-only inputs; NO result scatter/writeback, concurrent mutation,
  invalidation protocol, application integration, game frame time, system power,
  thermal/frequency locking, GPU or kernel benchmarks. Background Windows load
  uncontrolled. Spread is recorded; sub-millisecond results are exploratory.

## Reading Results

`raw.csv` preserves every measured trial, times, checksum and validation result.
`summary.csv` contains median/min/max, phase/CPU medians and the median of paired
direct-to-method ratios. A speedup below 1 is a regression. Pipeline pack time is
the SUM of producer wall intervals and overlaps consumer time; do not add the
phase values and interpret that as elapsed runtime.

For full-buffer reuse, the approximate cost model is
`Tpack + R * Tcontiguous` versus `R * Trandom`. If `Trandom <= Tcontiguous`, no
positive break-even exists under this model. Otherwise the first profitable
integer R is `floor(Tpack / (Trandom - Tcontiguous)) + 1`. Real measured multi-pass
results take precedence because cache behavior changes between traversals.

Always compare helpers with `direct_2` / `direct_3`, not just `direct`. Compare
packing with `prefetch` as well: advance knowledge may let one consumer hide
latency without copying or reserving a helper core.
