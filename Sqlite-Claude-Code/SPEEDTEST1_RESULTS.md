# speedtest1 — neutrality gate

**Date:** 2026-07-14. **Branch:** c-port-release / arena.  
**Method:** WSL2 Ubuntu 24.04, AMD Ryzen 9 5950X, 32 cores / 31 GB RAM,  
native ext4 (not /mnt/c). ABBA interleaving, taskset pinned to cores 4–7,  
10 runs (5 pairs), `--size 1000`.  
**Source:** Claude Code measurement on c-port-release.

---

## Why this benchmark

`speedtest1.c` is the only official SQLite benchmark (`sqlite/test/speedtest1.c`),
also used by the Phoronix Test Suite. **It does not measure our speedup** — and
it was not designed to: of nine test-sets (`main`, `orm`, `cte`, `fp`, `json`,
`trigger`, `parsenumber`, `rtree`, `debug1`) none performs a large, unindexed
ORDER BY. The only two sort tests (142 / 145) filter the table through `LIKE`
and run 10 queries each, so the sorter receives a handful of records — well
below our 2000-row fast-path threshold.

**Its value for us is different:** it is evidence that the patch does not pay
for a faster sorter with regressions in VACUUM, index builds, JOINs, or any
other part of the engine. That is the first thing a maintainer will ask.

---

## Results (WSL2, ABBA, taskset, --size 1000)

| metric | stock | ultra | ratio |
|---|---|---|---|
| Total time (median) | **77.10 s** | **77.18 s** | **1.001** |
| Total time (mean) | 77.19 s | 77.11 s | 0.999 |
| Stock run-to-run spread | 2.6% | — | — |

**Conclusion: no measurable regression.** The difference between median and mean
flips sign depending on which statistic you use — the definition of no effect.
No individual test shows a consistent directional difference, including tests
the patch does not touch (VACUUM, DELETE, integrity\_check).

Tests 142 / 145 (ORDER BY): ratio 0.99 — fast path does not engage
(filtered result set is below the 2000-row threshold), which is correct.

---

## Windows measurement was misleading

An earlier run on Windows/MSYS2 showed ultra consistently 0.7–1.3% slower
across **all** tests including VACUUM and integrity\_check — operations the
patch cannot affect. That pattern is the signature of a measurement artefact,
not a code regression. Root causes: 15 ms clock granularity, uncontrolled
CPU boost/thermals, database on a Windows-mounted drive (I/O noise dominates
at ~hundreds of MB). Stock run-to-run spread was 2.6% on that machine —
no measurement below ~3% is meaningful there.

WSL2 with native ext4 + ABBA interleaving + core pinning eliminated the
effect entirely. **This is why benchmark environment matters.**

---

## What speedtest1 tells us about the patch

- ✅ **No regression** across the full SQLite engine (VACUUM, JOINs, indexes,
  triggers, JSON, FP, CTE, R-tree).
- ✅ **Fast path correctly idle** on small/filtered result sets (tests 142/145).
- ℹ️ **Speedup not visible here** — speedtest1 does not contain a large
  unindexed ORDER BY workload. Our gain (1.2–2.3× on the bench_orderby
  benchmark, 2.1–3.4× on 10M-row workloads) lives in a scenario speedtest1
  simply does not exercise.

For upstream submission: speedtest1 neutrality + bench_orderby speedup +
all.test 4.29M tests zero sorter regressions = complete validation picture.
