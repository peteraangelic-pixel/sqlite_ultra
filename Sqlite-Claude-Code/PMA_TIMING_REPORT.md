# Pomiar faz ścieżki PMA (spill) — raport gałęzi c-port-pma-timing

Data: 2026-07-04. Gałąź `c-port-pma-timing` (od `c-port-parsort-proto`/e85009d,
tag `c-port-parsort-v1-validated`). Realizuje krok 1 z
`PMA_SPILL_ACCELERATION_DESIGN.md` §5: zanim zdecydujemy o strategii A/C,
mierzymy, ile przy DOMYŚLNYM cache kosztują poszczególne fazy spillu.

## Co dodano (instrumentacja, zero zmian logiki)

Rozszerzenie `ULTRA_TIMING=1` o ścieżkę PMA (commit 59729e7):

- `vdbeSorterListToPMA`: akumulatory per `SortSubtask` — czas sortu chunka
  (`chunkSort`) i czas zapisu PMA (`chunkWrite`);
- `sqlite3VdbeSorterRewind`: czas finalnego flusha+join (`finalFlush`) i
  budowy drzewa merge (`setupMerge`), znacznik startu iteracji;
- `sqlite3VdbeSorterReset`: jedna linia podsumowania na cykl sortera:
  `[ultraC] pma nPMA=... tasks=... chunkSort=... chunkWrite=... finalFlush=...
  setupMerge=... iter=... spillMB=...` (`iter` = odczyt PMA + k-way merge +
  pętla wyników, mierzone od końca Rewind do Reset; `spillMB` = suma
  `nSpill` tasków, z wątkami zawiera też zapisy IncrMergera do file2).
- `stress_gather.sh::classify()` rozpoznaje markery szybkiej ścieżki po
  `[ultraC] int|text`; linia `pma` klasyfikuje się jako fallback (bo nim jest).
- Runner pomiaru: `pma_bench.sh` (deterministyczna baza 10M w
  `../pma_bench_10m.db`, 527 MB: id PK, a/b INT, name TEXT 37 B).

Bramki po zmianie (vs stock 3.53.3): `run_tests.sh` 22/22,
`stress_gather.sh --quick` 28/28. Uwaga: na gałęziach 3.53.3 bramki
uruchamiać z `--orig ./sqlite3_3533_stock.exe` — domyślny `./sqlite3.exe`
to stock 3.51.1 i daje fałszywe 22×FAIL (inne kolejności remisów plannera).

## Wyniki (10M wierszy, mediany z 3, ten sam sprzęt, biegi sekwencyjne)

### Czasy całkowite [s]

| przypadek | ULTRA | stock 3.53.3 | uwaga |
|---|---|---|---|
| TEXT, domyślny cache (spill, threads=0) | 5,92 | 5,96 | równo — fast path nie działa przy spillu (zgodnie z guardem) |
| INT2, domyślny cache (spill, threads=0) | 3,32 | 3,44 | ~równo |
| TEXT, domyślny cache, `PRAGMA threads=8` | **2,24** | 2,79 | anomalia: patrz niżej |
| TEXT, duży cache (in-memory, threads=0) | **3,97** | 9,23 | fast path text1: 2,3× |

### Fazy spillu (ULTRA, mediany; threads=0)

| faza | TEXT [s] | % z 5,92 | INT2 [s] | % z 3,32 |
|---|---|---|---|---|
| chunkSort (sort chunków — cel strategii A) | 0,84 | **14%** | 0,69 | **21%** |
| chunkWrite (zapis PMA) | 0,85 | 14% | 0,32 | 10% |
| finalFlush + setupMerge | 0,09 | 2% | 0,06 | 2% |
| iter (odczyt PMA + k-way merge + wyniki) | 3,36 | **57%** | 1,44 | **43%** |
| reszta (skan tabeli + ingest do sortera) | ~0,78 | 13% | ~0,81 | 24% |

TEXT spilluje 313 PMA / 1202 MB; INT2 157 PMA / 242 MB. Przy `threads=8`
spillMB rośnie do 1602 (IncrMerger dopisuje ~400 MB do file2), `iter` spada
do ~1,3 s (merge w tle), a sorty chunków schodzą z głównego wątku.

## Wnioski dla strategii z PMA_SPILL_ACCELERATION_DESIGN.md

1. **Strategia A (fast-sort chunków) ma niski sufit**: chunkSort to 14%
   (TEXT) / 21% (INT2) całości. Nawet ZEROWY czas sortu chunków daje
   maks. 1,16×/1,27×; realistyczne 3× szybszy sort → **~1,10×/1,16×**.
   Przy `threads>0` jeszcze mniej (sorty i tak są poza głównym wątkiem).
2. **Dominuje faza merge/odczytu (iter: 57%/43%)** — jedyna dźwignia z
   realnym zapasem to strategia C1 (cache zdekodowanych kluczy w
   PmaReader/MergeEngine), którą projekt słusznie oznacza jako średnio
   ryzykowną (dotyka rdzenia merge).
3. **Stock jest SZYBSZY ze spillem niż in-memory** (5,96 vs 9,23 s TEXT):
   losowa iteracja wyników z list w RAM kosztuje więcej niż zapis+odczyt
   1,2 GB sekwencyjnie. To dokładnie problem, który gather rozwiązuje
   in-memory. Praktyczny wniosek: dla stocka „podkręcenie cache" bywa
   ANTY-optymalizacją; dla ULTRA jest kluczem (3,97 s, z threads=8 wg
   PARSORT_PROTO_REPORT 2,33 s).
4. Najszybsza konfiguracja TEXT na spillu: `PRAGMA threads=8` (2,24 s) —
   praktycznie tyle co in-memory parsort. Zalecenie eksploatacyjne:
   `PRAGMA threads` ma większy wpływ na duże ORDER BY niż cache_size.
5. **Anomalia do wyjaśnienia**: przy `threads=8` na spillu ULTRA jest
   powtarzalnie ~20% szybsza od stocka (2,2–2,4 vs 2,8–2,9 s, niższy też
   user time; potwierdzone biegami naprzemiennymi, obie binarki 3.53.3,
   te same flagi builda). Fast path jest wyłączony (brak markerów
   int/text), więc to najpewniej różnica codegen/układu kodu w
   przebudowanym `vdbeSorterSort` (np. pre-pass iNext→pNext przed pętlą
   merge). Poprawność kryta bramkami; nie opierać na tym żadnych deklaracji
   wydajnościowych bez wyjaśnienia przyczyny.

## Rozbicie fazy iter (uzupełnienie 2026-07-04)

Drugi krok pomiaru: próbkowana instrumentacja w `vdbeMergeEngineStep`
(co 64. krok, skala ×64, kalibrowany i odejmowany narzut timera) rozdziela
`iter` na część `PmaReaderNext` (I/O + dekod rekordu) i pętlę drzewa
turniejowego (same `xCompare` — jedyne, co przyspieszałaby strategia C1).
Nowa linia diagnostyczna: `[ultraC] pmaiter steps=... nextEst=... cmpEst=...
nCmpEst=...`.

Wyniki (threads=0, mediany z 3; total tego biegu: TEXT 6,12 ULTRA / 6,11
stock; INT2 3,42 / 3,41 — maszyna ~3% wolniejsza niż w biegu bazowym):

| | steps | nCmpEst | cmpEst [s] | % total | nextEst [s] |
|---|---|---|---|---|---|
| TEXT | 30 mln | 86,3 mln | **1,61** | **26%** | 3,42* |
| INT2 | 20 mln | 76,4 mln | **0,95** | **28%** | 0,79 |

Interpretacja:

1. **Hierarchia merge'a**: 313 PMA przy fan-out 16 daje 3 poziomy
   (313→20→2→1), więc każdy z 10M rekordów przechodzi 3 MergeEngine'y —
   stąd 30M kroków; INT2: 157 PMA → 2 poziomy → 20M. Każdy rekord jest
   dekodowany/porównywany na każdym poziomie od nowa.
   (*) Dlatego `nextEst` na poziomie korzenia ZAWIERA czas niższych
   poziomów (zagnieżdżenie IncrMergerów) — nie sumuje się z `cmpEst`;
   `cmpEst` jest rozłączny między poziomami i to on jest miarodajny.
2. **Sufit strategii C1**: czyste porównania to 1,61 s (TEXT) / 0,95 s
   (INT2). Nawet DARMOWE porównania → maks. 1,36×/1,38× end-to-end;
   realistyczny cache zdekodowanych kluczy (≈2× tańsze porównanie,
   już dziś to wyspecjalizowane `vdbeSorterCompareText/Int`, ~19/12 ns
   na porównanie) → **~1,13–1,20×**. To za mało wobec ryzyka dotykania
   semantyki merge'a (typy, collations, NULL, multi-key, granice PMA).
3. **Zastrzeżenie threads>0**: liczniki per-krok zaburzają bieg
   wielowątkowy (ULTRA threads=8: 2,85–2,99 s vs 2,22–2,34 s bez nich;
   stock bez zmian). Rozbicie `pmaiter` interpretować TYLKO dla
   threads=0; do porównań czasów całkowitych threads=8 używać builda
   bez ULTRA_TIMING albo wyników z biegu bazowego.

## Decyzje (2026-07-04, zaakceptowane przez użytkownika)

- **Strategia A: ODRZUCONA.** Sort chunków = 14–21% czasu; sufit ~1,1×
  nie uzasadnia luzowania guardu `bUsePMA` i nowej matrycy walidacji.
- **Strategia C1: ODŁOŻONA (future research).** Po rozbiciu iter jej
  realistyczny zysk to ~1,15×, a ryzyko średnie/wysokie (rdzeń merge).
  Nie implementować bez nowej decyzji użytkownika.
- **Strategia B-dokumentacyjna: PRZYJĘTA.** Fast path deklarujemy
  wyłącznie dla sortów in-memory (`bUsePMA==0`); przy spillu jest
  parytet — znane, zmierzone ograniczenie. Zalecenia eksploatacyjne:
  najpierw `PRAGMA threads`, potem `cache_size`/`temp_store` (te drugie
  pomagają TYLKO z fast pathem ULTRA; stockowi potrafią szkodzić).
- **Anomalia threads=8 (+20% w biegu bazowym): NIE deklarować publicznie.**
  Status: obserwacja bez wyjaśnienia; w biegu z licznikami per-krok się
  nie reprodukuje, co wzmacnia hipotezę artefaktu codegen/układu kodu.
  Ewentualny eksperyment izolacyjny (kiedyś): stock vs c-port z fast
  pathami wyłączonymi compile-time vs sam refaktor `vdbeSorterSort`,
  identyczne flagi — czy różnica przetrwa.

## Rekomendacja (historyczna, sprzed rozbicia iter)

Strategia A = niskie ryzyko, ale i niska nagroda (~10% end-to-end).
Realny zysk na spillu leży w C1 (merge), który wymaga osobnej decyzji
i ostrożnej walidacji. Alternatywa bez dotykania merge'a: komunikować
zalecane pragmy (`threads`, ewentualnie cache_size dla ULTRA) — strategia
B-dokumentacyjna, już potwierdzona liczbami.
**Aktualizacja po rozbiciu iter: C1 też odpada (sufit ~1,15×) — patrz
sekcja „Decyzje" wyżej. Wątek akceleracji spillu ZAMKNIĘTY.**
