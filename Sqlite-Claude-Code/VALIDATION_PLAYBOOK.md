# VALIDATION_PLAYBOOK.md — procedura walidacji i benchmarków (krok po kroku)

Dla każdego agenta/modelu zmieniającego cokolwiek w sorterze. Wykonuj PO KOLEI,
nie pomijaj kroków. Status dotychczasowych przebiegów: `VALIDATION_STATUS.md`.

## A. Walidacja zmiany w sorterze

**Krok 0 — build pod nową nazwą.** Nigdy nie nadpisuj `sqlite3.exe` (stock) ani
ostatniego dobrego builda ULTRA. Rust: `cargo build --release --offline`, potem link
(patrz `AI_HANDOFF.md` §6). Czysty C: `gcc -O3 sqlite3.c shell.c -o <nazwa>.exe`.

**Krok 1 — runner:** `./run_tests.sh --exe <nazwa>.exe`
22 przypadki md5 vs stock (NULL/all-NULL/TEXT/mixed/REAL/negatywne/heavy-ties/LIMIT/
DESC/4-key/temp_store FILE/PMA-spill/<2000 wierszy). Exit ≠ 0 = STOP, napraw.

**Krok 2 — stress ścieżki gather:** `./stress_gather.sh --quick` (28 testów).
`--medium`/`--heavy` tylko przy zmianach dotykających gather/ownership pamięci
(heavy alokuje ~2 GB payloady — pytaj użytkownika, jeśli maszyna obciążona).

**Krok 3 — klasyfikacja ścieżki:** `ULTRA_TIMING=1 <exe> db "SELECT ..."` i sprawdź
stderr: `[ultra] keyedN/text` = fast path, `[ultraC] ... gather=` = kompakcja,
brak linii = fallback. Test, który przeszedł md5, ale poszedł NIE tą ścieżką, którą
miał ćwiczyć, jest FAILEM METODYCZNYM — popraw test albo zrozum, czemu ścieżka inna
(typowe przyczyny: LIMIT omija sorter; wyrażenie w SELECT liczone przed sorterem;
NULLS FIRST/LAST na kluczu 1 zeruje typeMask; <2000 wierszy; spill przez mały cache).

**Krok 4 — oficjalny podzbiór celowany** (build testfixture wg
`official_testsuite_HOWTO.md`): minimum `sort sort2 orderby1 orderby2 orderby4
select1 select4 where index indexexpr1 distinct types types2 collate1 collate2
collate3 collate4 like like3 e_select minmax2 index6`. Czyść `test.db*` między
plikami; bez `timeout`; ścieżki bez spacji. 0 nowych błędów vs stock = PASS.

**Krok 5 — veryquick/all.test** (duże zmiany / przed merge):
`veryquick.test` ~59,5k testów; pełny `all.test` = 26 suit-permutacji, wiele godzin —
uruchamiaj w tle, NIGDY równolegle z benchmarkami. Zawsze bliźniaczy przebieg stock
w drugim drzewie (`~/sqlite_testsuite/{ultra,stock}`).

**Krok 6 — triage porażek:**
- ULTRA fail + stock pass → **realna regresja** (STOP, bisekcja, fix);
- ULTRA fail + stock fail (entry-identyczne) → środowiskowe (date4, crash8,
  vtabH-3.1, mmap-quirki — patrz `VALIDATION_STATUS.md`), odnotuj i jedź dalej;
- wynik ten sam, ścieżka inna → sprawdź guard/maskę, zwykle złe oczekiwanie testu;
- crash/hang tylko ULTRA → regresja krytyczna, nie racjonalizuj.

**Krok 7 — po zielonym:** commit z opisem CO zwalidowano; aktualizacja
`VALIDATION_STATUS.md` przy kamieniu milowym.

## B. Benchmarki (uczciwe)

1. **Nigdy równolegle** z all.test/stress/cargo build.
2. **Pragmy decydują o ścieżce**: fast path działa tylko, gdy sorter NIE spilluje.
   Do benchmarków fast pathu: `PRAGMA journal_mode=OFF; synchronous=OFF;
   temp_store=MEMORY; cache_size=-1000000;`. Bez tych pragm przy 10M+ wierszy
   zmierzysz fallback po obu stronach (ULTRA==stock) — to NIE jest błąd fast pathu,
   tylko spill (patrz `PMA_SPILL_ACCELERATION_DESIGN.md`).
3. Wymuś pełną iterację wyniku: `SELECT count(*) FROM (SELECT * FROM t ORDER BY ...)`
   (samo `ORDER BY` z LIMIT/bez konsumpcji nie mierzy outputu).
4. Zawsze pary: ten sam SQL na stocku i ULTRA, ta sama maszyna, ten sam moment.
   Raportuj `real` z `.timer on`; min. 2 powtórzenia; przy rozrzucie >10% — 5.
5. Gotowce: `bench_memory.sql` (50M INT — INSERT trwa!), `bench_text.sql` (TEXT
  10M + fallbacki 3-key/NOCASE), 5 rozkładów TEXT: skrypt opisany w pamięci projektu
  (*text-fastpath-distribution-bench*; scratchpad/bench_dist.sh — short/prefix/dup/
  sorted/long, wewnątrz ma już właściwe pragmy).
6. Raportuj też przypadki BEZ zysku (nearly-sorted ~1,2×, spill 1,0×) — uczciwość
   raportu to warunek wiarygodności przy pitchu upstreamowym.
7. Oczekiwane ścieżki przy poprawnej konfiguracji: INT 1–3 klucze → `[ultra] keyedN`;
   TEXT 1 klucz BINARY → `[ultra] text`; 3-key TEXT / NOCASE → fallback (bez regresji
   czasu vs stock); wszystko przy <2000 wierszy → fallback.

## C. Checklist przed merge/release

- [ ] run_tests.sh 22/22 na FINALNYM buildzie
- [ ] stress_gather quick (+medium/heavy jeśli dotknięto gather)
- [ ] oficjalny podzbiór celowany: 0 nowych błędów vs stock
- [ ] pełny all.test NA TYM buildzie (lekcja: all.test builda gather ≠ walidacja builda TEXT)
- [ ] benchmark przed/po (brak regresji na fallbackach)
- [ ] VALIDATION_STATUS.md + pamięć projektu zaktualizowane
- [ ] zgoda użytkownika na merge/push (zawsze wymagana)
