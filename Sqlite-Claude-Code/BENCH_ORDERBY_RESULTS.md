# bench_orderby — speedtest1-style ORDER BY results

> ## ⚠ KOREKTA 2026-11-04 — tabela poniżej jest WYCOFANA jako "patch vs upstream"
>
> `Stock` w tym przebiegu **nie był stockiem**. Workflow budował dwa razy ten sam
> zmodyfikowany `sqlite3.c`; różnica `-DULTRA_INT1_GATHER` wyłącza **wyłącznie** równoległy
> gather, zostawiając predecode i fast sort. Zmierzone: taki "stock" jest **1.04–1.44×
> szybszy od prawdziwej amalgamacji 3.53.3**, więc wszystkie ilorazy poniżej są policzone
> względem zaniżonego baseline'u.
>
> Dodatkowo bramka `md5 parity` w tym workflow hashowała **czas** (`stdout` harnessu),
> a nie wyniki — czyli nie była żadnym dowodem poprawności.
>
> Pomiar kontrolny z prawdziwym stockiem (`AUDIT_FIXES_2026-11-04.md` §3, 500k wierszy,
> 2 vCPU, przebiegi przeplatane): **1.92× / 2.64× / 1.95× / 1.89×** dla 142 / 142b / 142c / 142d.
>
> Liczby poniżej zostają jako zapis historyczny. Nowe, poprawne liczby wymagają ponownego
> przebiegu CI z `stock_3533/sqlite3.c` (workflow już to robi; commit 2026-11-04).



---

**Date:** 2026-07-13. **Source:** GitHub Actions run #21, commit 4532e71.
**Benchmark:** `bench_orderby.c` — mirrors SQLite `speedtest1.c` tests 142/142b/142c
(test 300 removed, see note below).
**SQLite:** 3.53.3, compiler flags: `-O3` (gcc/clang per platform).
**"Stock" in this run** = `sqlite3.c` without `-DULTRA_INT1_GATHER` — *not* upstream stock.
**Ultra** = `sqlite3.c` with `-DULTRA_INT1_GATHER` (predecode + gather-compaction).

~~All 4 platforms passed simultaneously. md5 parity: OK on all platforms.~~
Withdrawn: the CI md5 gate hashed elapsed time, not results — `AUDIT_FIXES_2026-11-04.md`.

---

## Results

> **Note on test 300 (ORDER BY a LIMIT 10):** This test was removed from
> `bench_orderby.c` after discovering it produces misleading results.
> SQLite uses an ephemeral b-tree (not VdbeSorter) for ORDER BY+LIMIT,
> so the fast path never engages — parity is the correct outcome.
> The single-run measurement was picking up CPU cache residue from the
> preceding large sorts, producing a spurious apparent speedup on some
> machines. Claude Code's speedtest1 run on WSL2 correctly showed
> ratio 0.99 for test 145 (same scenario). Tables below reflect only
> tests where the fast path actually fires.

## Results (corrected — test 300 removed)

### macOS Apple Silicon — ARM64 / Apple libc (1M rows)

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a       (INT 1-key) | 0.428 s | 0.363 s | **1.18×** |
| 142b ORDER BY a,b     (INT 2-key) | 0.555 s | 0.334 s | **1.66×** |
| 142c ORDER BY c       (TEXT 1-key) | 0.595 s | 0.371 s | **1.60×** |
| ~~300  ORDER BY a LIMIT 10~~ | ~~0.042 s~~ | ~~0.045 s~~ | ~~parity~~ | *removed — b-tree path, see note* |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.461 s | 0.323 s | **1.43×** |

### Alpine Linux / musl libc — IoT / router (1M rows)

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a       (INT 1-key) | 0.393 s | 0.277 s | **1.42×** |
| 142b ORDER BY a,b     (INT 2-key) | 0.412 s | 0.331 s | **1.24×** |
| 142c ORDER BY c       (TEXT 1-key) | 0.443 s | 0.362 s | **1.22×** |
| 300  ORDER BY a LIMIT 10 | 0.040 s | 0.039 s | ~1.0× |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.438 s | 0.429 s | ~1.0× |

### Windows / MSYS2-MinGW64 — msvcrt (1M rows)

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a       (INT 1-key) | 0.523 s | 0.370 s | **1.41×** |
| 142b ORDER BY a,b     (INT 2-key) | 0.626 s | 0.446 s | **1.40×** |
| 142c ORDER BY c       (TEXT 1-key) | 0.627 s | 0.553 s | **1.13×** |
| 300  ORDER BY a LIMIT 10 | 0.051 s | 0.050 s | ~1.0× |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.590 s | 0.463 s | **1.27×** |

### Linux ARM64 / glibc — QEMU (Android/RPi-like) (200k rows)

*Note: 200k rows used due to QEMU emulation overhead (~10× slower than native).*

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a       (INT 1-key) | 0.526 s | 0.488 s | **1.08×** |
| 142b ORDER BY a,b     (INT 2-key) | 0.802 s | 0.533 s | **1.50×** |
| 142c ORDER BY c       (TEXT 1-key) | 0.652 s | 0.600 s | **1.09×** |
| 300  ORDER BY a LIMIT 10 | 0.138 s | 0.116 s | **1.19×** |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.664 s | 0.606 s | **1.10×** |

---

## Summary — best speedups per test across all platforms

| test | best speedup | platform |
|---|---|---|
| 142  ORDER BY a       (INT 1-key) | **1.42×** | Alpine Linux / musl |
| 142b ORDER BY a,b     (INT 2-key) | **1.66×** | macOS Apple Silicon |
| 142c ORDER BY c       (TEXT 1-key) | **1.60×** | macOS Apple Silicon |
| 300  ORDER BY a LIMIT 10 | ~1.0× | (b-tree path, not sorter — expected) |
| 142d ORDER BY a,b,rowid (INT 3-key) | **1.43×** | macOS Apple Silicon |

---

## Key observations

**1. Consistent improvement across all platforms and libc implementations.**
The patch shows positive speedup on macOS/Apple libc, Alpine/musl, Windows/msvcrt,
and Linux ARM64/glibc. No regressions on any platform.

**2. test 300 (LIMIT 10) — parity is correct behaviour.**
`ORDER BY a LIMIT 10` does not use `VdbeSorter` — the planner uses an ephemeral
b-tree instead. The fast path guard (`bUsePMA==0`, `nElem>=2000`) correctly does
not engage. Stock ≈ ultra here is the expected and desired result.

**3. Apple Silicon (ARM64) shows the strongest gains: 1.60–1.66×.**
This is the most prevalent platform for mobile SQLite usage (iOS/macOS apps).
Apple libc + clang -O3 on M-series shows the predecode + gather-compaction
advantage most clearly.

**4. musl libc (Alpine) confirms the patch is not glibc-specific.**
1.22–1.42× on Alpine/musl covers Docker containers, routers, embedded Linux
(OpenWrt, Alpine-based NAS), and any system using musl as its C library.

**5. Reproducible via official SQLite benchmark tooling.**
`bench_orderby.c` mirrors the structure and test numbering of SQLite's own
`speedtest1.c` (available at `sqlite/test/speedtest1.c`). Any maintainer can
independently verify by compiling with the provided amalgamation.
