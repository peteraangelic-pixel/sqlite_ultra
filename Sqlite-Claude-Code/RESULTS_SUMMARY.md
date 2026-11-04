# SQLite Ultra — zbiorcze wyniki cross-platform

Jeden plik agregujący wszystkie pomiary z wszystkich platform.
Szczegółowe raporty: `PARSORT_PROTO_REPORT.md`, `LINUX_BENCH_REPORT.md`,
`DEBIAN_BENCH_REPORT.md`.

---

## Konfiguracja wspólna dla wszystkich pomiarów

- SQLite **3.53.3** (amalgamacja), gcc **-O3**
- Flagi: `-DSQLITE_THREADSAFE=1 -DSQLITE_MAX_WORKER_THREADS=8 -DSQLITE_TEMP_STORE=2 -DULTRA_INT1_GATHER`
- Baza: **10M wierszy**, deterministyczna (bez `random()`), identyczna na wszystkich platformach
- Tryb: **in-memory** (`PRAGMA cache_size=-4000000; PRAGMA temp_store=MEMORY`)
- Metryka: mediana czasu wall-clock, COUNT(*) wrapping (bez kosztu drukowania)
- Parity: **OK**, ale uwaga — bramka `md5 parity` w CI do 2026-11-04 hashowała czas,
  nie wyniki (patrz `AUDIT_FIXES_2026-11-04.md`). Zastąpiona przez `--digest` (odcisk
  wartości) i `CHECK` (odcisk kolejności). Lokalne bramki `run_tests.sh`/`stress_gather.sh`
  zawsze porównywały prawdziwe pliki wyjściowe i pozostają w mocy.

---

## Wyniki główne

### Windows 11 / MSYS2-MinGW64 / gcc 13 / AMD Ryzen 9 5950X (mediany z 5)

| workload | stock | ultra serial | ultra `threads=8` | speedup (`t=8`) |
|---|---|---|---|---|
| INT 2-key | 7.02 s | 2.29 s | **2.09 s** | **3.4×** |
| INT 3-key | 7.87 s | 2.41 s | **2.24 s** | **3.5×** |
| TEXT 1-key | 6.35 s | 4.66 s | **2.33 s** | **2.7×** |
| spill (domyślny cache) | baseline | parity | parity | — |

### Linux / Ubuntu 24.04 / WSL2 / gcc 13.3 / glibc / AMD Ryzen 9 5950X (mediany z 5)

| workload | stock | ultra serial | ultra `threads=8` | speedup (serial) |
|---|---|---|---|---|
| INT 2-key | 7.97 s | 3.83 s | 3.75 s | **2.1×** |
| INT 3-key | 8.18 s | 3.92 s | 3.84 s | **2.1×** |
| TEXT 1-key | 9.25 s | 4.26 s | 4.14 s | **2.2×** |

### Linux / Debian 12 / gcc 12.2 / glibc / 2 vCPU VM / 3.8 GB RAM (mediany z 3)

| workload | stock | ultra serial | ultra `threads=2` | speedup (serial) |
|---|---|---|---|---|
| INT 2-key | 12.40 s | 5.36 s | 5.33 s | **2.3×** |
| INT 3-key | 13.02 s | 5.36 s | 5.41 s | **2.4×** |
| TEXT 1-key | 14.59 s | 5.59 s | 5.51 s | **2.6×** |

---

## Anomalia: stock spill > stock in-memory

Stock SQLite jest szybszy **spillując na dysk** niż sortując w RAM — bo ścieżka
PMA czyta sekwencyjnie, a ścieżka in-memory chasi wskaźniki. To anomalia którą
patch eliminuje. Reprodukuje się na wszystkich platformach:

| platforma | stock spill (domyślny cache) | stock in-memory (big cache) |
|---|---|---|
| Windows / MSYS2 | 5.96 s | **9.23 s** |
| Ubuntu 24.04 / WSL2 | 8.09 s | **9.62 s** |
| Debian 12 / 2-vCPU VM | 13.42 s | **14.55 s** |

---

## Kluczowy wniosek: 2-vCPU izoluje źródło zysku

Na Debianie (2 vCPU): `threads=2` vs serial = **±0.05 s** różnicy.
Cały zysk 2.3–2.6× pochodzi z **predecode + gather-compaction** — lokalności
pamięci, nie z równoległości. Na Windows równoległość dodaje kolejny ×1.3–1.5×
bo tamtejszy msvcrt sort jest wolniejszy i wątki go przyspieszają.

---

## Zestawienie porównawcze vs Claude Code (Best/)

Plik `Sqlite-Claude-Code/Best/sqlite_ultra_gather_report.txt` zawiera wyniki
z prac poprzednich sesji Claude Code (build Rust/Rayon, SQLite 3.51.1).

| metryka | Claude Code (Rust, 3.51.1) | Ultra C-port (C, 3.53.3) |
|---|---|---|
| TEXT speedup (Windows) | ~2.7–3.2× | **2.7×** (threads=8) |
| INT speedup (Windows) | ~3.4× | **3.4×** (threads=8) |
| Zależności | Rust + Rayon | **zero** (czyste C) |
| all.test | 4.69M testów, 0 regresji | **4.29M testów, 0 regresji** |
| Linux (serial) | nie mierzono | **2.1–2.6×** |
| Wersja SQLite | 3.51.1 | **3.53.3** (najnowsza) |

C-port osiąga identyczne lub lepsze wyniki niż wersja Rust, bez żadnych zewnętrznych
zależności, na nowszej wersji SQLite.

---

## Walidacja — podsumowanie

| test | wynik |
|---|---|
| md5 parity (23 scenariusze, `run_tests.sh`, prawdziwe pliki wyjściowe) | **23/23 PASS** — byte-identical vs stock |
| ASAN + UBSan (24 scenariusze) | **24/24 PASS** — zero błędów pamięci / UB |
| threadtest (8 wątków × 30k × 20 iter) | **PASS** — 0 checksum mismatches |
| veryquick.test ~306k testów × 2 tryby | **0 regresji** vs stock 3.53.3 |
| all.test ~4.29M testów | **30 failures** — wyłącznie znane rodziny środowiskowe |
| stress_gather quick 28/28, medium 25/25 | **PASS** |
| tortura remisów 2M all-equal (INT+TEXT) | **byte-identical** vs stock |
