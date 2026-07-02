# SQLite Ultra — status walidacji

Data: 2026-07-02. Wersja: `gather-correct-fast-real` (commit b09e7ad + fix REAL/float).
Testowany artefakt: `sqlite3_ultra_gather.exe` / `testfixture_ultra.exe` (amalgamacja
ULTRA + biblioteka Rust, SQLite 3.51.1).

## Podsumowanie

| Zakres | Wynik |
|---|---|
| Lokalny runner `run_tests.sh` | **22/22 PASS** (integer/NULL/TEXT/REAL/mixed, single+multi-col, temp_store MEMORY/FILE, spill PMA, LIMIT, remisy) |
| Oficjalny podzbiór SQLite TCL | **24 pliki, ~5255 podtestów, 0 błędów** |
| Stress ścieżki gather `stress_gather.sh --quick` | **28/28 PASS, 0 crashy** |
| Stress ścieżki gather `stress_gather.sh --medium` | **25/25 PASS, 0 crashy** |
| Stress ścieżki gather `stress_gather.sh --heavy` | **6/6 PASS, 0 crashy** (payload ~2GB obie strony guardu totalSize, mem_ultra.db 50M, 10M in-memory; sonda hard_heap_limit opcjonalna — gałąź relink kryta przez h1-270k) |
| Oficjalny `veryquick.test` (392 pliki, ~59,5k testów) | **0 regresji vs stock** — ULTRA 1000/59482, stock 1000/59522, listy porażek IDENTYCZNE co do wpisu (4023 poz.): date4 (993, strftime/locale Windows) + crash8 (7, symulacja crasha nie działa w MSYS2) — czysto środowiskowe, padają też na stocku |
| Pełny `test/all.test` | **NIE uruchomiony** (długi, godziny) |
| Golden baseline (`fastest-baseline-2025`) | niepoprawny przy remisach — NIE jest punktem odniesienia poprawności |

## Stress testy ścieżki gather (`stress_gather.sh`)

Motywacja: oficjalny podzbiór ćwiczy głównie fallback; gather odpala się tylko
dla INTEGER ORDER BY w pamięci, ≥2000 wierszy, 1–3 klucze, bez spillu. Skrypt
celuje wprost w tę ścieżkę: dane deterministyczne (nigdy `random()`), md5 vs
stock `sqlite3.exe` (lub weryfikacja semantyczna dla remisów bez tie-breaka),
klasyfikacja ścieżki po `ULTRA_TIMING=1` (gather/relink/fallback) z FAILem, gdy
ścieżka ≠ oczekiwana.

Pokrycie quick+medium (53 testy, wszystko PASS): granice szerokości serial-type
(±127/128 … ±2⁴⁷, i64 MIN/MAX — ręczny sign-extension w lib.rs), pełny zakres
i64 z ujemnymi do 2M wierszy, 1/2/3 klucze ASC/DESC/mieszane, ciężkie remisy
(w tym 1M all-equal, weryfikacja semantyczna), próg 1999/2000, temp_store
MEMORY (free per-rekord) vs FILE (bulk), granica spill/PMA (bisekcja: ~31,7k
wierszy przy cache 1MB), PRAGMA threads=4/8, transakcje/ROLLBACK, GROUP BY/
DISTINCT (też idą przez gather), CREATE INDEX + integrity_check, długie wiersze
(int klucz + 1KB TEXT payload), wycieki (100 iteracji, RSS plateau).

Ustalenia nieoczywiste (udokumentowane też w komentarzach skryptu):
- **ORDER BY + LIMIT nigdy nie używa VdbeSorter** (select.c ~155209:
  `SORTFLAG_UseSorter` tylko gdy `iLimit==0`) — idzie efemerycznym b-tree,
  więc LIMIT nie dotyka gather niezależnie od rozmiaru.
- **NULLS LAST/FIRST na kluczu 1** zeruje typeMask już w vdbeSorterInit
  (~106206) → fallback by design. Init sprawdza tylko `aSortFlags[0]`, więc
  **BIGNULL na kluczu 2/3 przechodzi guard i gather działa** — zweryfikowane
  md5: poprawne (bez NULLi NULLS LAST == ASC; NULL w kluczu 2 → fallback
  z Rusta przez decode None).
- CREATE INDEX idzie fallbackiem (`bStable=(nField && nWorker==0)`); przy
  threads>0 bStable==0, ale obserwowana ścieżka to nadal fallback.
- **Wyrażenia w SELECT liczą się PRZED sorterem** — żeby payload TEXT jechał
  w rekordzie sortera, w wyniku musi być sama kolumna (`p`), nie `length(p)`
  (inaczej rekord niesie mały int i test kopiowania/guardu 2GB nic nie ćwiczy).

Heavy (6/6 PASS): 230k×8KB payload → gather, md5 pełnego ~1,9GB zrzutu
identyczne ze stockiem; 270k×8KB → totalSize > 0x7fffff00 → **relink**
(gałąź odmowy alokacji gather) też md5-identyczny; mem_ultra.db 50M przez
gather (count-wrapper) + prefiks 100k md5; 10M in-memory 2- i 3-kluczowe.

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
