# SQLite Ultra — status walidacji

## Migawka bieżącej walidacji (Current validation snapshot, 2026-07-05)

Cztery rozłączne obszary — nie mieszać ich wyników:

1. **C-port 3.53.3, linia stabilna (`c-port-3533-port`):** od 2026-07-05
   (decyzja użytkownika) = pełny stan parsort (fast-forward do e85009d, tag
   `c-port-parsort-v1-stable`) — walidacja tego stanu opisana w pkt 2.
   Poprzedni konserwatywny stan INT1/2/3 (tag `c-port-3533-int123-v0`):
   oficjalny podzbiór 1472/1472; pełny natywny veryquick 3.53.3 (~306k testów,
   date4 zneutralizowany środowiskowo) — **0 regresji vs stock**, jedyna porażka
   vtabH-3.1 środowiskowa, identyczna na stocku. Szczegóły: `PORT_3533_REPORT.md`.
2. **Stan parsort (`c-port-parsort-proto` == e85009d, tagi
   `c-port-parsort-v1-validated`/`v1-stable`; 2026-07-05 AWANSOWANY do linii
   stabilnej):** natywny veryquick ×2 (tryb domyślny
   + wymuszony parallel) — fail-listy identyczne ze stockiem; stress_gather
   quick 28/28, medium 25/25; tortura remisów 2M bajt-w-bajt.
   **Pełny `all.test` dla parsort: UKOŃCZONY 2026-07-05** — natywny harness
   3.53.3 (`sqlite-src-3530300`, `testfixture_parsortg.exe` przebudowany
   z amalgamacji na tagu, worktree `../sqlite_ultra_alltest_parsort`);
   **4 291 368 testów, 30 porażek — wyłącznie znane rodziny środowiskowe**:
   recoverfault-oom ×16 (base/memsubsys1/memsubsys2/no_mutex_try),
   vtabH-3.1 ×7 (base/memsubsys1/memsubsys2/no_mutex_try/journaltest/
   inmemory_journal/prepare), mmap ×7 (mm-backup4-3.3, mm-vacuum2-3.13,
   mm-vtabH-3.1, mm-wal5-pragma/capi-2.3.{1,2}.8). Struktura fail-listy
   identyczna z all.test stocka 3.51.1 (30 wpisów w tych samych rodzinach;
   mmap nazwa-w-nazwę identyczne, ordinale recoverfault przesunięte przez
   różnicę wersji), a vtabH-3.1 pada identycznie na stocku 3.53.3
   (natywny veryquick). Zero porażek w obszarze sort/orderby/index.
   Neutralizacje ULTRA-ENV-SKIP jak w metodologii 3.51.1: date4,
   swarmvtabfault, pendingrace. **Świeżego stockowego baseline'u all.test
   na 3.53.3 BRAK** — bieg porównawczy stocka tylko na decyzję użytkownika.
   Log: `~/sqlite_testsuite/alltest_parsort_3533_20260705.log` (poza repo).
   Szczegóły: `PARSORT_PROTO_REPORT.md`.
3. **Pomiary/decyzje PMA (`c-port-pma-timing`):** gałąź instrumentacyjna (bez
   zmian logiki); strategia A odrzucona, C1 odłożona, wątek akceleracji spillu
   ZAMKNIĘTY — patrz blok „Rozbicie iter + decyzje" niżej i `PMA_TIMING_REPORT.md`.
4. **Legacy Rust 3.51.1 (`correctness-predecode`, `text-fastpath`):**
   **ZAMROŻONY decyzją użytkownika 2026-07-05** — historyczny proof-of-concept,
   bez dalszego rozwoju i merge'u; pełny all.test (26 permutacji, ~4,69 mln
   podtestów, 0 regresji) przeszedł na buildzie INTEGER (gather-correct-fast-real);
   pełny all.test na buildzie TEXT nigdy nie ruszył i jest bezprzedmiotowy.
   Sekcje niżej w tym pliku opisują głównie ten obszar (czytać jako archiwum).

---

Data: 2026-07-03. Wersja: `gather-correct-fast-real` (commit b09e7ad + fix REAL/float);
dodatkowo gałąź `text-fastpath` (b59f7ac) — patrz sekcja TEXT na dole.
Testowany artefakt: `sqlite3_ultra_gather.exe` / `testfixture_ultra.exe` (amalgamacja
ULTRA + biblioteka Rust, SQLite 3.51.1).

> **AKTUALIZACJA 2026-07-04 — C-port na SQLite 3.53.3 (bez Rusta):** aktualny główny
> kierunek to gałąź `c-port-3533-port` (INT1/2/3, tag `c-port-3533-int123-v0`).
> Natywny harness 3.53.3: podzbiór 1472/1472 × stock i c-port; pełny veryquick
> (~306k testów, po środowiskowej neutralizacji date4) — **0 regresji vs stock**,
> jedyna porażka `vtabH-3.1` środowiskowa, identyczna na stocku. Uwaga: veryquick
> z AKTYWNYM date4 jest ucinany przez budżet 1000 błędów po ~59k testów — wcześniejsze
> biegi veryquick (w tym te niżej w tym pliku) były w ten sposób ucięte; pełną
> walidację i tak domknął all.test z date4 zneutralizowanym. TEXT1 w C
> (gałąź `c-port-text1`, tag `c-port-text1-v0`) jest poprawny (36/36 md5, subset
> 0 błędów), ale umiarkowany wydajnościowo (1,37–1,45×) — zostaje osobną gałęzią,
> fundament pod fazę 5. Szczegóły: `PORT_3533_REPORT.md`.
>
> **Faza 5 (`c-port-parsort-proto`, tagi parsort-v0/v1):** równoległy sort keyed-array
> + gather na wątkach SQLite — TEXT 2,7× (2,33 s), INT2 3,4×; walidacja: natywny
> veryquick 3.53.3 w trybie domyślnym I z wymuszonym parallel — fail-listy identyczne
> ze stockiem; stress_gather quick 28/28 / medium 25/25; tortura remisów 2M all-equal
> bajt-w-bajt. Status: candidate performance branch. Szczegóły: `PARSORT_PROTO_REPORT.md`.
>
> **Pomiar ścieżki PMA (`c-port-pma-timing`, 2026-07-04):** instrumentacja faz spillu
> (bez zmian logiki; bramki vs stock 3.53.3: run_tests 22/22, stress quick 28/28 —
> na gałęziach 3.53.3 bramki wołać z `--orig ./sqlite3_3533_stock.exe`, domyślny
> sqlite3.exe to 3.51.1 i daje fałszywe FAILe). Wynik 10M/domyślny cache: sort chunków
> = 14% (TEXT) / 21% (INT2) czasu, merge/iter = 57%/43% ⇒ strategia A ≈ maks 1,1×.
> Szczegóły + anomalia threads=8: `PMA_TIMING_REPORT.md`.
>
> **Rozbicie iter + decyzje (2026-07-04):** druga instrumentacja (`pmaiter`,
> próbkowanie ×64 w `vdbeMergeEngineStep`; bramki ponowione: run_tests 22/22,
> stress quick 28/28 vs stock 3.53.3) pokazała, że czyste `xCompare` w merge'u
> to 26% (TEXT) / 28% (INT2) czasu total ⇒ strategia C1 realistycznie ~1,15×.
> DECYZJE: A odrzucona, C1 odłożona (future research), przyjęta strategia
> B-dokumentacyjna; wątek akceleracji spillu ZAMKNIĘTY. Szkic pitcha:
> `UPSTREAM_PITCH.md` (DRAFT). Zastrzeżenie: przy `ULTRA_TIMING=1` liczniki
> per-krok zaburzają biegi threads>0 — rozbicie czytać tylko dla threads=0.

## Podsumowanie

| Zakres | Wynik |
|---|---|
| Lokalny runner `run_tests.sh` | **22/22 PASS** (integer/NULL/TEXT/REAL/mixed, single+multi-col, temp_store MEMORY/FILE, spill PMA, LIMIT, remisy) |
| Oficjalny podzbiór SQLite TCL | **24 pliki, ~5255 podtestów, 0 błędów** |
| Stress ścieżki gather `stress_gather.sh --quick` | **28/28 PASS, 0 crashy** |
| Stress ścieżki gather `stress_gather.sh --medium` | **25/25 PASS, 0 crashy** |
| Stress ścieżki gather `stress_gather.sh --heavy` | **6/6 PASS, 0 crashy** (payload ~2GB obie strony guardu totalSize, mem_ultra.db 50M, 10M in-memory; sonda hard_heap_limit opcjonalna — gałąź relink kryta przez h1-270k) |
| Oficjalny `veryquick.test` (392 pliki, ~59,5k testów) | **0 regresji vs stock** — ULTRA 1000/59482, stock 1000/59522, listy porażek IDENTYCZNE co do wpisu (4023 poz.): date4 (993, strftime/locale Windows) + crash8 (7, symulacja crasha nie działa w MSYS2) — czysto środowiskowe, padają też na stocku |
| Pełny `test/all.test` (26 suit-permutacji) | **UKOŃCZONY 2026-07-03, 0 regresji ULTRA** — ~4,69 mln podtestów zaliczonych; każda porażka entry-identyczna ze stockiem (patrz sekcja all.test niżej) |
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

## Pełny `test/all.test` — UKOŃCZONY (2026-07-03), 0 regresji

Przebieg: 26 suit-permutacji (full, no_optimization, memsubsys1/2, singlethread,
multithread, onefile, utf16, exclusive, persistent_journal(+error), no_journal(+error),
autovacuum_ioerr, no_mutex_try, fullmutex, journaltest, inmemory_journal, pcache0/10/
50/90/100, prepare, mmap), równolegle ULTRA (`testfixture_ultra.exe`, stan
gather-correct-fast-real) i stock — drzewa w `~/sqlite_testsuite/{ultra,stock}`
(ścieżki BEZ spacji — patrz metodologia), logi tamże.

Wynik: **~4 686 000 zaliczonych podtestów ULTRA**; suity 1–18: 3 557 666 zaliczonych,
21 unikalnych porażek (rodziny recoverfault-oom i vtabH) — lista **entry-identyczna**
ze stockiem; pcache×5: 0/1246 każda; inmemory_journal 1/500 477 i prepare 1/307 764
(vtabH-3.1 — test listuje katalog C:\ i porównuje z migawką, rozjazd przez pliki
systemowe typu hiberfil.sys; identycznie na stocku); mmap 7/323 793 (backup4/vacuum2/
vtabH/wal5 — quirki trybu mmap na Windows; identycznie na stocku). **Żadna porażka
nie występuje tylko po stronie ULTRA.**

Pliki zneutralizowane środowiskowo W OBU drzewach (komentarz `ULTRA-ENV-SKIP` w
pliku testu, pełne uzasadnienie w komentarzu): `date4.test` (strftime CRT Windows
bez %e/%F/%R generuje 996 fałszywych błędów i wyczerpuje budżet 1000 błędów
all.test), `swarmvtabfault.test` (pod OOM-injection na Windows zostaje otwarty
uchwyt test.db2 → forcedelete ubija cały bieg), `pendingrace.test` (probe
windowsowego pending-delete — "couldn't open test.db: invalid argument").
Wszystkie trzy padają identycznie na stocku.

Metodologia (nauczka): (1) testy spawnujące procesy potomne (backcompat, crash*)
wykładają się, gdy ścieżka zawiera SPACJE — `open "|$prg tf_main.tcl"` tnie ścieżkę
na spacji; uruchamiać suite tylko ze ścieżek bez spacji. (2) NIE kłaść własnych
plików `*.test` w katalogu `test/` — `glob test/*.test` wciąga je do list suit
(nasze pliki wznowieniowe `all_rest*.test` spowodowały rekurencyjne zapętlenie suit).

## TEXT fast path (gałąź `text-fastpath`, commit b59f7ac)

Pojedynczy klucz TEXT z kolacją BINARY (ASC/DESC) idzie przez równoległy sort Rust
+ gather. 10M wierszy: ORDER BY name 9,16→2,88 s (3,2×). Wynik bajt-w-bajt zgodny
ze stockiem także na remisach (stabilny sort po odwróceniu tablicy). Walidacja:
run_tests.sh 22/22, stress_gather --quick 28/28, edge-case'y (NUL-e w środku,
wspólne prefiksy >16 B, puste stringi, remisy, unicode, baza UTF-16) md5-identyczne;
oficjalny podzbiór na `testfixture_text.exe` (build w `~/sqlite_testsuite/build_text`):
sort, sort2, orderby1/2/4, collate1–4, distinct, types, types2, select1, select4,
where, minmax2, index, index6, indexexpr1, like, like3, e_select — **22 pliki,
2864 podtesty, 0 błędów**. NOCASE i multi-key TEXT celowo pozostają na fallbacku.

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
