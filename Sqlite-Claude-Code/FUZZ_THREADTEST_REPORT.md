# Tortury stabilnościowe: fuzzcheck + threadtest3 + sanitizery

Data: 2026-07-12. Środowisko: WSL2 Ubuntu 24.04 / gcc 13.3 / glibc / Ryzen 9
5950X (natywnie, nie MSYS2). Zamyka punkt 3 planu przedpublikacyjnego
(Horyzont 1). Katalog roboczy: `~/ultra_torture` w WSL; skrypt:
`torture.sh` (kopiowany do `$CLAUDE_JOB_DIR/tmp`, jednorazowy).

## Konfiguracje binarek

Wspólne flagi: `-DSQLITE_THREADSAFE=1 -DSQLITE_MAX_WORKER_THREADS=8
-DSQLITE_TEMP_STORE=2 -DULTRA_INT1_GATHER`; źródła: ultra = `sqlite3.c`
z linii stabilnej, stock = `stock_3533/sqlite3.c`, harness fuzzchecka
z natywnego drzewa 3.53.3 (`fuzzcheck.c` + ossfuzz/fuzzinvariants/recover/
ext-misc, flagi FUZZCHECK_OPT z main.mk, m.in. `SQLITE_MAX_MEMORY=50MB`).

Wariant **FORCED** = kopia źródła z guardem `nElem>=2000` obniżonym do
`nElem>=2` (sed, 3 wystąpienia) — ta sama technika co „force-enabled"
veryquick; fuzzer sortuje małe zbiory, więc bez tego fast path prawie
nie byłby ćwiczony.

## Wyniki

| test | konfiguracja | wynik |
|---|---|---|
| fuzzcheck (fuzzdata1–8, 46 391 testów + 9 703 niezmienniki zapytań) | stock (baseline środowiska) | **0 błędów** |
| fuzzcheck | ultra, guard domyślny | **0 błędów** |
| fuzzcheck | ultra FORCED, serial | **0 błędów** |
| fuzzcheck | ultra FORCED, `ULTRA_SORT_THREADS=4 ULTRA_SORT_MIN=4` | **0 błędów** |
| threadtest3 (oficjalny, pełny zestaw) | ultra, guard domyślny | **0 errors out of 15 tests** |
| threadtest3 | ultra FORCED | **0 errors out of 15 tests** |
| threadtest_ultra (współbieżne ORDER BY, sumy kontrolne) | ASan+UBSan, 8 wątków × 30 k × 20 iter | **PASS, 0 błędów sanitizera** |
| threadtest_ultra | ASan+UBSan FORCED równoległy, 8 × 30 k × 10 | **PASS, 0 błędów sanitizera** |
| threadtest_ultra | TSan, guard domyślny, 4 × 30 k × 5 | **PASS, 0 race'ów** |
| threadtest_ultra | TSan FORCED równoległy (`ULTRA_SORT_THREADS=4`), 8 × 30 k × 10 | **PASS, 0 race'ów** |

Dowód pokrycia: wymuszony fuzzcheck wszedł w fast path **7 492 razy**
(markery `[ultraC]`; per korpus: fuzzdata1 1510, fuzzdata2 1264,
fuzzdata6 165, fuzzdata8 4553; fuzzdata3/4/5/7 = binarne korpusy
dbsqlfuzz bez SQL — 0 zgodnie z oczekiwaniem). W threadtest_ultra każde
zapytanie każdego wątku szło fast pathem (9/9 markerów w biegu kontrolnym).

## Uwagi i pułapki

- **TSan na WSL2/nowych kernelach**: „FATAL: unexpected memory mapping"
  przy starcie — to niekompatybilność TSan z wysoką entropią ASLR, nie
  race. Obejście: `setarch $(uname -m) -R ./binarka` (wyłącza ASLR dla
  procesu, bez sudo).
- **gcc nie łączy ASan+TSan** w jednym buildzie — dwa osobne binaria.
- Pierwszy bieg TSan wykrył 1 data race — **w samym harnessie testowym**
  (licznik postępu `iters_done`: wątek pisał, monitor w main czytał; oba
  stacki w threadtest_ultra.c). Naprawione atomikami
  (`__atomic_store_n/__atomic_load_n`, RELAXED). **W kodzie sqlite3.c /
  ultra: zero race'ów.**
- Statyki `envT/envMin` (`ultraParThreadCount`) i `v` (`ultra_timing_on`)
  to potencjalny łagodny race pierwszej inicjalizacji (dwa połączenia,
  identyczne zapisywane wartości); w tych biegach nie wystąpił, bo main
  inicjalizuje statyki przed startem wątków. Env-knoby i tak wypadają
  przed patchem upstream, co problem usuwa. Odnotowane w recenzji kodu.
- fuzzcheck wymaga `sqlite3ext.h` w include path (jest w `src/` drzewa
  źródłowego, nie w amalgamacji).
