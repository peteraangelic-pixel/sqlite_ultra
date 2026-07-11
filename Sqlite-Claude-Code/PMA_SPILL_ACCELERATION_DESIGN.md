# PMA_SPILL_ACCELERATION_DESIGN.md — dlaczego fast path gaśnie przy spillu i co z tym zrobić

Status: **dokument projektowy, bez implementacji** (2026-07-03, gałąź `text-fastpath`, tag `text-fastpath-v0`).

> **ROZSTRZYGNIĘTE 2026-07-04 (pomiar z §5 pkt 1 wykonany, gałąź
> `c-port-pma-timing`, wyniki w `PMA_TIMING_REPORT.md`):**
> - Strategia A — **odrzucona**: sort chunków to 14% (TEXT) / 21% (INT2)
>   czasu, sufit ~1,1×.
> - Strategia C1 — **odłożona (future research)**: rozbicie fazy iter
>   pokazało, że czyste `xCompare` to 26–28% total (sufit 1,36×,
>   realistycznie ~1,15×) — za mało wobec ryzyka.
> - Strategia B-dokumentacyjna — **przyjęta**: fast path komunikujemy
>   tylko dla in-memory; na spillu parytet + zalecenie `PRAGMA threads`.
> - C2/C3 — odrzucone już na etapie projektu.
> Wątek akceleracji spillu jest tym samym ZAMKNIĘTY.

## 1. Objaw (zmierzony 2026-07-03)

Benchmark 5 rozkładów TEXT, 10M wierszy, **bez** pragm: ULTRA == STOCK na wszystkich rozkładach
(~4–9 s, wysoki `sys` time). Te same dane z `PRAGMA cache_size = -1000000; temp_store = MEMORY;`:
2,8–3,2× przyspieszenia. Wniosek: przy domyślnym cache sorter spilluje do PMA i nasz fast path
w ogóle się nie uruchamia. Patrz pamięć: *text-fastpath-distribution-bench*.

## 2. Mechanika spillu w kodzie (fakty z sqlite3.c, build text-fastpath)

1. **Limit pamięci sortera**: `vdbeSorterInit` (~106178–106202):
   `mxPmaSize = MAX(mnPmaSize, min(cache_size_w_bajtach, SQLITE_MAX_PMASZ))`.
   Czyli budżet sortera pochodzi **wprost z `PRAGMA cache_size`** (domyślnie ~2000 stron
   × 4 KB ≈ 8 MB). 10M wierszy TEXT ≈ setki MB → spill wielokrotny.
2. **Decyzja o spillu**: `sqlite3VdbeSorterWrite` (~107144): gdy
   `iMemory + nReq > mxPmaSize` → `vdbeSorterFlushPMA()` → `bUsePMA = 1`.
3. **Flush**: `vdbeSorterFlushPMA` (~107031): z workerami (`PRAGMA threads > 0`) lista
   trafia do wątku tła; docelowo zawsze `vdbeSorterListToPMA` (~106882), które:
   a) **woła `vdbeSorterSort(pTask, pList)`** — czyli przechodzi przez NASZ hook,
   b) zapisuje posortowaną listę **sekwencyjnie** do pliku tymczasowego (PmaWriter).
4. **Nasz guard** w `vdbeSorterSort` zawiera `bUsePMA==0` → od pierwszego flusha każdy
   kolejny chunk sortuje się stockowym merge sortem, a my nic nie przyspieszamy.
5. **Odczyt**: `MergeEngine`/`PmaReader` (~106946): k-way merge drzewa turniejowego,
   `xCompare` (varint-parsing) przy każdym kroku + I/O; opcjonalnie `IncrMerger` w wątkach.

## 3. Dlaczego guard wyklucza PMA — i co z tego wynika

Guard `bUsePMA==0` chroni dwie rzeczy:
- **gather-compaction** podmienia `pList->aMemory` i pola `iMemory/nMemory` sortera —
  w ścieżce flushu bufor po zapisie i tak jest zwalniany/reużywany, semantyka ownership
  jest inna;
- ostrożność: ścieżka PMA nie była w zakresie walidacji.

Ale kluczowa obserwacja: **każdy chunk PMA z definicji mieści się w pamięci**
(jest ograniczony przez `mxPmaSize`) i po sorcie jest **zapisywany sekwencyjnie do pliku** —
czyli iteracja wyjściowa chunka jest liniowa po liście. Dla ścieżki PMA:
- gather-compaction **nie ma sensu** (nie ma losowej iteracji outputu z listy w RAM),
- ale **predecode + szybki sort chunka — ma sens w pełni**.

## 4. Strategie przyspieszenia — od bezpiecznych do ryzykownych

### Strategia A (BEZPIECZNA, mały diff): fast-sort chunków PMA
Poluzować guard: pozwolić na szybki sort (INT/TEXT) także gdy `bUsePMA==1` **ale tylko
w wariancie relink** (istniejąca gałąź `newMem==0`: przepięcie `pNext` po tablicy
posortowanych wskaźników, zero zmian ownership). `vdbeSorterListToPMA` dostaje
posortowaną listę i pisze ją do pliku jak dotąd.

- Zysk: faza sortowania każdego chunka (przy wielu chunkach to istotna część czasu zapisu;
  z workerami sort chunka i tak schodzi z głównego wątku, więc zysk będzie mniejszy —
  zmierzyć w obu konfiguracjach `PRAGMA threads`).
- Warunek poprawności: porządek z naszego sortu musi być **identyczny z `xCompare`**
  używanym potem przez merge (vdbeSorterCompareInt/Text) — dokładnie to już walidujemy
  md5 na ścieżce in-memory; remisy: merge PMA jest stabilny między chunkami wg kolejności
  PMA, w obrębie chunka obowiązuje ta sama zasada co dziś (TEXT: stable+reverse).
- UWAGA na wątki: hook uruchamia się wtedy w **wątku tła** (SortSubtask). Pool Rayona
  wołany z kilku wątków naraz = do przemyślenia (kontencja); w wersji C-single-thread
  problem znika naturalnie.
- Ryzyko: niskie. Testy: run_tests.sh ma już przypadek PMA-disk-spill; dodać stress
  z małym cache_size wymuszającym wiele PMA + `PRAGMA threads 0/4`.

### Strategia B (ŚREDNIA): podnieść próg spillu / lepszy budżet pamięci
Nie zmieniać algorytmów, tylko sprawić, żeby in-memory fast path obejmował więcej
przypadków. Opcje:
- dokumentacyjnie: „chcesz szybkiego ORDER BY → ustaw cache_size/temp_store" (zero kodu,
  to po prostu instrukcja użycia; już potwierdzone benchmarkiem);
- osobna gałka (np. `PRAGMA sorter_budget` albo env) podnosząca `mxPmaSize` niezależnie
  od cache_size — wygodne w naszym forku, **zerowa szansa upstreamu** (nowe API);
- `SQLITE_MAX_PMASZ` / `szPma` tuning w buildzie forka.
Ryzyko: samo podniesienie budżetu zwiększa zużycie RAM — to świadomy trade-off użytkownika.

### Strategia C (RYZYKOWNA): przyspieszyć fazę merge/odczytu
To jest prawdziwy koszt ścieżki PMA (k-way merge z `xCompare` na każdym kroku + I/O):
- c1: cache dekodowanych kluczy w `PmaReader` (klucz INT/prefiks TEXT dekodowany raz
  przy `Next`, porównania w drzewie turniejowym po gotowej wartości) — średni diff,
  dotyka rdzenia merge; wymaga starannej walidacji `bCached`/`pUnpacked`;
- c2: własny merge zastępujący MergeEngine dla naszych kształtów kluczy — duży diff,
  duplikacja logiki IncrMerger/aliasowania plików, **niepolecane**;
- c3: „re-sort po odczycie": wczytać wszystkie PMA i posortować od zera w RAM — bez sensu,
  spill istnieje właśnie dlatego, że dane nie mieszczą się w RAM.
Rekomendacja: c1 rozważyć dopiero po zmierzeniu, ile czasu realnie zjada merge vs zapis
chunków (ULTRA_TIMING rozszerzyć o fazę PMA), c2/c3 odrzucić.

## 5. Rekomendowana kolejność

1. **Pomiar**: rozszerzyć ULTRA_TIMING o ścieżkę PMA (czas: sort chunków / zapis / merge)
   na 10M TEXT z domyślnym cache. Bez tego nie wiadomo, czy A da 10% czy 40%.
2. **Strategia A** (relink-only fast sort chunków) — na osobnej gałęzi, po decyzji Vizuala.
3. Strategia B-dokumentacyjna: wpisać zalecane pragmy do README/benchmarków (już de facto zrobione).
4. Strategia C tylko, jeśli pomiar z pkt 1 pokaże, że merge dominuje i A nie wystarcza.

## 6. Związek z portem C (C_PORT_DESIGN.md)

W porcie C strategia A jest *naturalna*: single-thread sort chunka nie ma problemu
kontencji puli wątków, a `vdbeSorterListToPMA` już woła `vdbeSorterSort` — wystarczy,
że szybka ścieżka nie będzie wykluczać `bUsePMA`. Dlatego w porcie C warto od początku
projektować guard jako: „kompaktuj tylko gdy `bUsePMA==0`; szybko sortuj zawsze, gdy
kształt klucza pasuje".
