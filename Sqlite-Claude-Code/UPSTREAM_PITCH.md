# In-memory ORDER BY is slower than spilling to disk — a cache-locality fix

**Status: DRAFT — not published anywhere.**

*(Numbers: SQLite 3.53.3 amalgamation, gcc -O3. Primary benchmark: Windows 11 /
MSYS2-MinGW64, AMD Ryzen 9 5950X, 10M-row table, medians of 5 runs.
Cross-platform checks on Linux/glibc: Ubuntu 24.04 and Debian 12 — details below.
All source, scripts and logs are in the repository.)*

---

## The problem

Stock SQLite 3.53.3, TEXT single-key ORDER BY, 10 million rows:

| configuration | time |
|---|---|
| default cache → spill to disk (PMA, ~1.2 GB temp I/O) | 5.96 s |
| large cache → fully in-memory sort | **9.23 s** |

**The in-memory path is 55% slower than the one that writes to disk.**

The cause is output iteration, not the sort itself. After `vdbeSorterSort()`
finishes, the caller walks the `SorterRecord` linked list in sort order.
That order is random order in physical memory — every step is a cache miss.
The PMA spill path reads its output sequentially and avoids this entirely.

The same anomaly reproduces on every platform we tested:

| platform | TEXT spill | TEXT in-memory |
|---|---|---|
| Windows 11 / MSYS2-MinGW64 | 5.96 s | 9.23 s |
| Ubuntu 24.04 / WSL2 / glibc | 8.09 s | 9.62 s |
| Debian 12 / glibc / 2-vCPU VM | 13.42 s | 14.55 s |

---

## The fix

Two steps added inside `vdbeSorterSort()`, after the stock merge sort, when
the guard below matches:

**Step 1 — Predecode.** Walk the list once and decode each record's leading
key(s) into a flat array of `(key, pointer)` structs, using exactly the same
integer decoding that `vdbeSorterCompareInt` uses and the same varint logic
that `vdbeSorterCompareText` uses. The sort then operates on this flat array
with a plain integer or memcmp comparison — no callback, no per-comparison
varint parsing.

**Step 2 — Gather-compact.** Walk the sorted array and copy each
`SorterRecord` into a single contiguous allocation in final sorted order,
then relink `pNext` pointers sequentially. The caller's output iteration
then walks a contiguous buffer — sequential memory reads, zero pointer
chasing.

Both steps use the same temporary memory budget as the sort itself (an
array proportional to the data already in memory) and fall back to the
stock path on any allocation failure.

**Guard** — everything outside this falls through to stock untouched:

```c
bStable == 0          /* not CREATE INDEX */
bUsePMA  == 0          /* no spill — fully in-memory */
nElem    >= 2000       /* threshold where overhead pays off */
typeMask == SORTER_TYPE_INTEGER  /* 1–3 INTEGER keys */
  || (typeMask == SORTER_TYPE_TEXT && nKeyField == 1
      && BINARY collation)       /* 1 TEXT key, BINARY */
```

`typeMask` and `SORTER_TYPE_*` are existing SQLite infrastructure set by
`vdbeSorterInit` and narrowed per-record by `sqlite3VdbeSorterWrite`. The
patch only reads them — it adds no new classification logic.

---

## Results (10M rows, medians)

**Windows 11 / MSYS2-MinGW64 / gcc -O3:**

| workload | stock | serial | `threads=8` |
|---|---|---|---|
| 2-key INTEGER | 7.02 s | 2.29 s | **2.09 s (3.4×)** |
| 3-key INTEGER | 7.87 s | 2.41 s | **2.24 s (3.5×)** |
| 1-key TEXT (BINARY) | 6.35 s | 4.66 s | **2.33 s (2.7×)** |
| any key shape, PMA spill | baseline | parity | parity |

**Linux / Ubuntu 24.04 / gcc 13.3 / glibc (same machine, medians of 5):**

| workload | stock | serial | `threads=8` |
|---|---|---|---|
| 2-key INTEGER | 7.97 s | 3.83 s **(2.1×)** | 3.75 s |
| 3-key INTEGER | 8.18 s | 3.92 s **(2.1×)** | 3.84 s |
| 1-key TEXT (BINARY) | 9.25 s | 4.26 s **(2.2×)** | 4.14 s |

**Linux / Debian 12 / gcc 12.2 / glibc / 2-vCPU VM (medians of 3):**

| workload | stock | serial | `threads=2` |
|---|---|---|---|
| 2-key INTEGER | 12.40 s | 5.36 s **(2.3×)** | 5.33 s |
| 3-key INTEGER | 13.02 s | 5.36 s **(2.4×)** | 5.41 s |
| 1-key TEXT (BINARY) | 14.59 s | 5.59 s **(2.6×)** | 5.51 s |

Output parity is enforced by value digests (`--digest`: FNV-1a over every column of every
row) and order digests (`CHECK`), not by comparing timings. See `AUDIT_FIXES_2026-11-04.md`
for why the earlier cross-platform "md5 parity" gate was withdrawn.

**What the 2-vCPU result tells us:** `threads=2` adds ±0.05 s over serial.
The entire 2.3–2.6× on that machine comes from predecode + gather-compact
alone — the cache-locality fix, not the threading. The parallel sort is
additive on platforms where the sort itself is slow (Windows/msvcrt); on
glibc the sort is fast enough that threading adds only ~2%.

---

## Scope and honest limitations

The fast path only engages for fully in-memory sorts. With the default cache
size, large sorts spill to PMA; the patch is a no-op in that case (measured
parity). Raising `PRAGMA cache_size` to keep the sort in memory is the lever
for spilling workloads — and as shown above, stock SQLite gets *slower* in
that configuration while the patched build gets faster.

We investigated spill-path acceleration separately and did not pursue it:
chunk sorting accounts for 14–21% of spill-path time, and the pure
merge-compare cost is 26–28% of total, so either approach has a ceiling of
roughly 1.1–1.2×, not worth the added complexity in that code path.

NULL, REAL, BLOB, mixed-affinity keys, NOCASE/RTRIM collations, multi-key
TEXT, and `CREATE INDEX` all fall through to the stock sort. So does any
sort below 2000 records or that has already spilled to PMA. The patch does
not change behaviour for any of these.

---

## Correctness

- Output is **byte-identical** to stock (value digest over complete result sets) on
  a 23-case suite covering: NULLs, all-NULL keys, negative and boundary
  integers (i64 MIN/MAX, serial types 1–9), REAL and mixed-affinity keys,
  TEXT with heavy ties, DESC and mixed ASC/DESC combinations, NOCASE and
  RTRIM collation fallbacks, spill-to-PMA fallback, below-threshold sizes,
  temp_store=FILE and temp_store=MEMORY.
- Tie handling: stable sort in insertion order — reproduces stock output
  byte-for-byte on duplicates, including the 2M-row all-equal torture test.
- Full native `veryquick.test` (~306k tests, SQLite 3.53.3 harness) run
  twice: default guard, and with the fast path force-enabled for all sorts
  ≥ 2000 rows. Fail list identical to stock on the same machine both times.
- Full `all.test` (~4.29M tests, all suite permutations, native 3.53.3
  harness): 30 failures, all in known environment-specific families
  (mmap, OOM-injection, a directory-listing test on Windows). Zero
  failures in any sort, ORDER BY, or index area.
- ASAN + UBSan (gcc -fsanitize=address,undefined): 24-case suite, zero
  errors — boundary sizes (1999, 2000 rows), empty table, single row,
  all-same-key, PMA spill path, i64 extremes.
- Concurrent correctness: 8-thread × 30k-row × 20-iteration test
  (independent connections, rotating `PRAGMA threads=1..4`): zero
  checksum mismatches, zero crashes.
- **`speedtest1` neutrality** (SQLite's own benchmark, `--size 1000`, ~4.52M
  test operations): stock 77.10 s vs patched 77.18 s, ratio 1.001 — no
  measurable regression across VACUUM, index builds, JOINs, triggers, JSON,
  FP, CTE, R-tree. Measured on WSL2 / native ext4 / ABBA interleaving /
  core-pinned to eliminate clock and thermal noise. Tests 142/145 (ORDER BY)
  show ratio 0.99 — fast path correctly does not engage on the small,
  heavily-filtered result sets those tests produce.
- **`bench_orderby`** (speedtest1-style, mirrors tests 142/142b/142c/300,
  1M rows in-memory, 4 platforms via GitHub Actions): consistent speedup
  on macOS/Apple libc, Alpine/musl, Windows/msvcrt, Linux ARM64/glibc —
  no regressions on any platform. Best results: INT 2-key 1.66× (macOS),
  TEXT 1-key 1.60× (macOS), INT 1-key 1.42× (Alpine/musl).

---

## Patch shape

- All code lives in `vdbesort.c` (amalgamation: the existing vdbesort
  section of `sqlite3.c`). No new files, no new headers, no new
  dependencies.
- The hook is a single `if` block in `vdbeSorterSort()` after the existing
  merge-sort loop. Stock code before and after the hook is untouched.
- Helper functions (`ultraInt1Decode`, `ultraIntKeysDecode`, `ultraText1Decode`,
  `ultraSorterRelinkSorted`, merge-sort functions, parallel dispatch) are
  all `static`, named with the `ultra` prefix, and sit immediately above
  the hook in the file.
- No new SQL surface, no new pragmas. The optional parallel sort uses
  `sqlite3ThreadCreate` / `sqlite3ThreadJoin` from SQLite's own portability
  layer, capped at the existing `PRAGMA threads` budget. With
  `SQLITE_MAX_WORKER_THREADS=0` or `SQLITE_THREADSAFE=0` the parallel path
  compiles away entirely.
- Two environment variables (`ULTRA_SORT_THREADS`, `ULTRA_SORT_MIN`) are
  present as dev/validation knobs (force-enabling the parallel path at
  lower thresholds during test runs). They are not a proposed public API
  and would be removed before any upstream submission.
- The fast path allocates one transient array (decoded keys) and, when
  gather succeeds, one contiguous gather buffer. Both are freed before
  `vdbeSorterSort()` returns. On allocation failure the stock path runs
  unchanged.
- ABI assumptions about `SorterRecord` layout are pinned by two
  `static_assert`-style compile-time checks so a layout change fails the
  build rather than corrupting memory silently.

---

## Questions for the SQLite team

1. Is the keyed-array + gather-compact approach acceptable in principle
   for `vdbesort.c`? If so, what would a submission need to look like —
   a patch against the canonical source tree, a forum post first, or
   something else?
2. Is there a preferred validation bar for changes in this area beyond
   `veryquick.test` and `all.test`?
3. The parallel sort relies on `sqlite3ThreadCreate`. Is that layer
   considered stable enough to use from `vdbesort.c`, or would a
   serial-only patch be preferred as a starting point?
