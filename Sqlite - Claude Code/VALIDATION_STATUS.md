# SQLite Ultra — status walidacji

Data: 2026-07-02. Wersja: `gather-correct-fast-real` (commit b09e7ad + fix REAL/float).
Testowany artefakt: `sqlite3_ultra_gather.exe` / `testfixture_ultra.exe` (amalgamacja
ULTRA + biblioteka Rust, SQLite 3.51.1).

## Podsumowanie

| Zakres | Wynik |
|---|---|
| Lokalny runner `run_tests.sh` | **22/22 PASS** (integer/NULL/TEXT/REAL/mixed, single+multi-col, temp_store MEMORY/FILE, spill PMA, LIMIT, remisy) |
| Oficjalny podzbiór SQLite TCL | **24 pliki, ~5255 podtestów, 0 błędów** |
| Pełny `test/all.test` | **NIE uruchomiony** (długi, godziny) |
| Golden baseline (`fastest-baseline-2025`) | niepoprawny przy remisach — NIE jest punktem odniesienia poprawności |

**To NIE jest "zaliczony pełny SQLite test suite".** To spora, ale wybrana część:
ścieżki sortowania, ORDER BY, select, where, indeksy. Pełny `all.test` (tysiące
plików, w tym fault-injection, vacuum, wal, fts, rtree, itd.) pozostaje do zrobienia
zanim można mówić o "drop-in dla firm".

## Uruchomiony podzbiór oficjalny (0 błędów w każdym)

sort 96 · sort2 13 · orderby1 65 · orderby2 12 · orderby4 7 · select1 192 ·
select4 124 · where 318 · minmax2 64 · index 121 · index2 8 · index3 12 ·
index4 9 · index5 4 · index6 74 · index7 45 · index8 5 · index9 24 · indexA 149 ·
indexedby 71 · indexexpr1 107 · indexexpr2 127 · indexexpr3 14 · indexfault 3594.

## Jak reprodukować

Procedura budowy `testfixture` i uruchamiania: `official_testsuite_HOWTO.md`.

UWAGA metodologiczna: **nie owijać testfixture w `timeout` (MSYS2)** — psuje natywny
exe (`Error: unable to open database file`) i daje FAŁSZYWE błędy. Uruchamiać
bezpośrednio, czyszcząc `test.db*` między plikami:
```
cd sqlite-src-3510100
for t in sort orderby1 where index indexfault ...; do
  rm -f test.db* *.db-journal *.db-wal *.db-shm
  ./testfixture_ultra.exe test/$t.test 2>&1 | grep "errors out of"
done
```

## Naprawione po drodze (przez oficjalny suite)

- **REAL/float ORDER BY** zwracał kolejność wstawiania (źle postawiony nawias w
  `sqlite3VdbeRecordCompareWithSkip`). Naprawione; `sort.test` 12→0. Szczegóły w
  `official_testsuite_HOWTO.md` (known_issues) i `sqlite_ultra_gather_report.txt`.
