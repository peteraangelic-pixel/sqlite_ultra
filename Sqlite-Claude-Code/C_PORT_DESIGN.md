# C_PORT_DESIGN.md — projekt portu SQLite Ultra do czystego C

Status: **dokument projektowy, bez implementacji** (2026-07-03, gałąź `text-fastpath`, tag `text-fastpath-v0`).
Cel: odtworzyć przyspieszenia ORDER BY osiągnięte w Rust (gather-compaction + predecode + parallel sort)
jako czysty patch na `sqlite3.c` — bez Rust, bez Rayona, bez zmiany publicznego API — tak, aby wynik
miał realny potencjał upstreamowy (sqlite.org) i mógł być używany wszędzie tam, gdzie kompiluje się C89/C99.

---

## 0. Skąd bierze się przyspieszenie (fakty zmierzone, nie hipotezy)

Diagnoza z tego projektu (patrz pamięć: *orderby-bottleneck-diagnosis*, *gather-compaction-solution*):

1. **Bottleneck NIE jest w sortowaniu.** Dla 50M wierszy sam sort to ułamek czasu; ~24 s szło na
   **iterację wyników**: posortowana lista `SorterRecord` jest fizycznie rozrzucona po pamięci,
   więc każdy `Next` to losowy dostęp do RAM (cache miss na każdym rekordzie).
2. **Gather-compaction** — po sortowaniu fizyczne skopiowanie rekordów w kolejności posortowanej
   do jednego ciągłego bufora + przepięcie `u.pNext` — zamienia iterację w sekwencyjny odczyt
   pamięci. To dało 24 s → 9,5 s (INTEGER, 50M).
3. **Predecode kluczy** — zamiast wołać komparator SQLite (varint-parsing przy każdym porównaniu),
   klucze dekodujemy raz do tablicy struktur i sortujemy po gotowych wartościach.
4. **Parallel sort** (Rayon) — przyspiesza fazę sortu i dekodowania, ale to *dodatek*; większość
   zysku na dużych zbiorach daje pkt 2+3.
5. **TEXT**: prefiks 16 B klucza inline (u128 big-endian) → większość porównań to jedno porównanie
   liczb; pełny memcmp tylko przy remisie prefiksu. 9,2 s → 2,9 s (10M), 2,8–3,2× na 5 rozkładach
   danych (patrz pamięć: *text-fastpath-distribution-bench*).

Wniosek dla portu C: **fazy 1–2 (gather + predecode, single-thread) niosą większość wartości
i są w 100% wykonalne w przenośnym C**. Równoległość to osobna, opcjonalna faza.

---

## 1. Gdzie dziś siedzi kod Rust i co dokładnie robi

Punkt zaczepienia w C (już istnieje, gałąź `text-fastpath`): `vdbeSorterSort()` w `sqlite3.c`
(ok. linii 106613). Guard:

```c
useUltraInt  = typeMask==SORTER_TYPE_INTEGER && nKeyField w 1..3;
useUltraText = typeMask==SORTER_TYPE_TEXT && nKeyField==1;
useUltra     = bStable==0 && bUsePMA==0 && (useUltraInt || useUltraText);
/* + nElem >= 2000 */
```

Ważne: `typeMask` (`SORTER_TYPE_INTEGER`/`SORTER_TYPE_TEXT`) to **stockowa infrastruktura SQLite**
(ustawiana w `vdbeSorterInit`, zerowana per-rekord w `sqlite3VdbeSorterWrite`, używana przez
`vdbeSorterCompareInt`/`vdbeSorterCompareText`). Nasz patch jedynie ją *konsumuje* — to bardzo
dobry argument upstreamowy („używamy Waszej własnej klasyfikacji typów").

Funkcje Rust do zastąpienia (wszystkie w `lib.rs`):

| Funkcja Rust | Co robi | Trudność portu do C |
|---|---|---|
| `ultra_gather_sorted` | sizes → prefix-sum → memcpy rekordów + relink `pNext` | **niska** (3 pętle) |
| `ultra_sort_addr` | sort adresów przed `free()` per-rekord | **niska** (qsort po u64) |
| `ultra_sort_multi_integers` | predecode 1–3 kluczy INT + sort | **średnia** (dekoder + sort) |
| `ultra_sort_text` | predecode TEXT + prefiks 16 B + stable sort | **średnia/wysoka** (stabilność!) |

Inwarianty ABI już zakotwiczone w C (static asserty w sqlite3.c): `sizeof(SorterRecord)==16`,
`offsetof(u.pNext)==8`, dane rekordu od offsetu 16 (SRVAL).

---

## 2. Plan portu — fazy

### Faza 1: gather-compaction only (single-thread C)

> **WYNIK EKSPERYMENTU (2026-07-03, gałąź c-port): NEGATYWNY.** Zaimplementowano i zmierzono
> (10M, `sqlite3_cport.exe`, run_tests.sh 22/22 PASS — poprawność bez zarzutu):
> INT 6,2 s vs stock 5,7 s; TEXT 9,0 s vs 8,4 s; wariant bulk: 4,46 s vs 3,74 s,
> przy czym regresja ≈ dokładnie koszt kompakcji (`[ultraC] compact` 0,77–1,17 s).
> **Serialna kompakcja płaci jeden losowy przebieg po pamięci, żeby zaoszczędzić jeden
> losowy przebieg — bilans ~zero**, a w trybie per-rekord 10M `sqlite3_free` w losowej
> kolejności dokłada stratę. Zysk wersji Rust pochodzi z RÓWNOLEGŁOŚCI (ukrywanie
> latencji wieloma jednoczesnymi żądaniami pamięci) + predecode/szybkiego sortu.
> **Kolejność faz odwrócona: najpierw Faza 2 (predecode+sort), gather tylko równolegle
> (Faza 5).** Opis poniżej zachowany dla kontekstu.

Co zrobić:
- W `vdbeSorterSort()`, PO stockowym merge sorcie (bez zmiany samego sortu!), gdy
  `bUsePMA==0` i lista jest duża (np. ≥2000 rekordów): policz rekordy, zbuduj tablicę
  wskaźników idąc po posortowanej liście, policz `totalSize = Σ ROUND8(16+nVal)`,
  `sqlite3_malloc64(totalSize)`, skopiuj rekordy po kolei, przepnij `pNext`, zwolnij stare
  (blok `aMemory` w całości albo per-rekord — logika już istnieje w naszym C-hooku),
  ustaw `pList->aMemory/pList->pList/nMemory/iMemory`.
- Czyli: **przenieść do C wyłącznie `ultra_gather_sorted` + logikę ownership**, która już
  jest po stronie C. Zero dekodowania, zero zmian w porządku sortowania → wynik bajt-w-bajt
  identyczny ze stockiem z definicji (to ta sama lista, tylko w innym miejscu pamięci).

Szkic C (serial):
```c
/* po merge sorcie: pList->pList posortowane */
u8 *dst = newMem;
for(p=pList->pList; p; p=pNext){
  pNext = p->u.pNext;
  int sz = ROUND8(16 + p->nVal);
  memcpy(dst, p, 16 + p->nVal);
  ((SorterRecord*)dst)->u.pNext = pNext ? (SorterRecord*)(dst+sz) : 0;
  dst += sz;
}
```
Uwaga: iterując po liście i kopiując od razu, nie trzeba nawet tablicy wskaźników — pętla
jest O(n), jedyny koszt to memcpy. (Tablica wskaźników potrzebna dopiero przy sortowaniu po
adresach przed `free()` per-rekord — tryb `temp_store=MEMORY`.)

Ryzyka correctness:
- ownership bufora `aMemory` vs per-rekord (`temp_store`) — logika już przetestowana w hooku;
- limit `int` na `iMemory/nMemory` (cap 0x7fffff00 — już jest);
- NOMEM → po prostu nie kompaktować (czysty fallback, żadnej zmiany zachowania).

Testy obowiązkowe: `run_tests.sh` (22 przypadki md5 vs stock), `stress_gather.sh --quick`,
`veryquick.test`. Benchmark: `bench_memory.sql` (50M INT) + `bench_text.sql` (10M TEXT) —
oczekiwany zysk: duży na iteracji wyników nawet bez szybszego sortu.

**Potencjał upstreamowy: najwyższy ze wszystkich faz.** Patch jest mały, nie zmienia porządku
sortowania, nie dodaje wątków, ma trywialny fallback. Narracja dla sqlite.org: „output
iteration po sorcie robi pointer-chasing po losowej pamięci; jedna kompakcja O(n) po sorcie
daje sekwencyjny odczyt".

### Faza 2: INTEGER 1-key predecode + sort (single-thread C)

> **WYNIK EKSPERYMENTU (2026-07-03, gałąź c-port, `sqlite3_cport_int1.exe`): POZYTYWNY — 1,95×.**
> INT 1-key 10M: per-rekord 5,98→3,06 s; bulk 3,68→1,89 s (Rust dla porównania: 1,7/1,0 s).
> Rozbicie `[ultraC] int1`: decode 0,15 s + stabilny merge sort 0,29 s + relink 0,07 s
> = **0,5 s** — sort przestał być wąskim gardłem; resztę czasu zjada iteracja outputu
> (pointer-chasing), którą w Rust rozwiązuje RÓWNOLEGŁY gather (patrz wynik Fazy 1).
> Poprawność: run_tests.sh 22/22; remisy byte-identical ze stockiem (stabilny sort po
> wypełnieniu tablicy w kolejności wstawiania); granice serial-type 1–6/8/9 md5-identyczne
> (dekoder = stockowy `vdbeRecordDecodeInt`, zero własnej arytmetyki); sondy fallbacku
> NULL/REAL/TEXT/BLOB czyste; stress quick: 0 output-diff (19 FAIL-i tras = oczekiwane,
> skrypt klasyfikuje pod build Rust: multi-key → fallback by design, brak ścieżki "gather").

- Struktura: `typedef struct { i64 k0; SorterRecord *rec; } UltraKey1;`
- Dekoder serial-type → i64: przenieść 1:1 z `decode_sqlite_int_value` (Rust) do C.
  Pułapki (wszystkie już ostrzelane testami po stronie Rust): sign-extension 24-bit
  (`r | ~0xFFFFFF` gdy bit 0x800000) i 48-bit, serial 8/9 (stałe 0/1), odrzucenie
  serial 7 (REAL!), 10/11, NULL(0) i TEXT/BLOB (≥12) → **return fallback**.
- Sort: **nie `qsort()`** (callback przez wskaźnik zabija zysk predecode). Opcje:
  a) własny quicksort/mergesort z porównaniem inline (`a->k0 < b->k0`) — proste, szybkie;
  b) LSD radix sort po `(u64)(k0 ^ 0x8000...)` — O(n), świetny na i64, więcej kodu.
  Rekomendacja: (a) na start — introsort ~150 linii C; radix jako opcja później.
- Stabilność: Rust używa `par_sort_unstable` (równoważność semantyczna, nie bajt-w-bajt
  na remisach). **Dla wersji C celować od razu w sort stabilny** (merge sort z buforem albo
  klucz rozszerzony o indeks wstawienia) — bajt-w-bajt ze stockiem upraszcza walidację
  (md5) i pitch upstreamowy. Uwaga na kolejność listy: lista budowana przez prepend →
  tablica jest w odwrotnej kolejności wstawiania → **odwrócić przed stabilnym sortem**
  (lekcja z TEXT fast path, patrz pamięć *text-fastpath-implementation*).
- DESC: negacja porównania (jak `aSortFlags[0]`).

### Faza 3: INTEGER 2/3-key

- `UltraKey2/3` z `k0,k1,k2` + per-key `aSortFlags[i]` (ASC/DESC niezależnie).
- Dekoder wielokluczowy = pętla po varintach nagłówka (port `decode_sqlite_int_keys::<N>`).
- UWAGA (już odkryta w Rust): `vdbeSorterInit` sprawdza kolację tylko dla `aColl[0]` —
  dla >1 klucza multi-key działa, bo typeMask INTEGER wymusza INT na *pierwszym* polu,
  a rekordy z nie-INT pierwszym polem zerują maskę. Pola 2..3 są zawsze INT? NIE —
  trzeba (tak jak dziś robi Rust) walidować typ **każdego** klucza w dekoderze i zwracać
  fallback, gdy cokolwiek nie jest INT. To już jest w projekcie — przenieść wiernie.

### Faza 4: TEXT BINARY 1-key

- C nie ma przenośnego u128 (`__int128` = GCC/Clang only, brak w MSVC).
  Port prefiksu: `typedef struct { u64 hi, lo; } UltraPrefix;` — porównanie
  `hi!=hi ? hi<hi : lo<lo` (2 porównania zamiast 1 — nadal tanio).
- Semantyka porównania = dokładnie `vdbeSorterCompareText`: `memcmp(min(n1,n2))`,
  remis → `n1-n2`; DESC = pełna negacja.
- **Sort MUSI być stabilny** + reverse tablicy przed sortem (remisy w kolejności
  wstawiania — bez tego wynik różni się od stocka na duplikatach; to był jedyny bug
  znaleziony przy implementacji Rust).
- Fallback per-rekord: serial type pierwszego pola nie-TEXT (NULL/BLOB/INT) → maska
  i tak wyzerowana przez `SorterWrite`; dekoder dodatkowo waliduje defensywnie.

### Faza 5 (opcjonalna): równoległość w C

Trzy opcje, w kolejności preferencji upstreamowej:

1. **Wykorzystać istniejącą infrastrukturę workerów SQLite** (`SortSubtask`,
   `SQLITE_MAX_WORKER_THREADS`, `PRAGMA threads`). SQLite już ma wątki tła do sortowania
   PMA — naturalne miejsce: równoległy predecode+sort per-subtask. Zero nowych zależności,
   zgodne z filozofią projektu. Najtrudniejsze koncepcyjnie, ale jedyne realnie
   upstreamowalne.
2. Własny minimalny fork-join na `sqlite3ThreadCreate` (SQLite ma przenośną warstwę
   wątków!) — np. podział tablicy na P części, sort każdej, potem k-way merge.
   Umiarkowany kod, przenośny przez istniejące API SQLite.
3. pthreads/win32 bezpośrednio — NIE: dublowanie warstwy przenośności, zerowa szansa
   upstreamu.

Ważne oczekiwanie: na 10M TEXT sam sort to ~0,4 s z Rayonem; single-thread będzie wolniejszy
o kilkaset ms–2 s, ale gather (główny zysk) jest i tak liniowy i szybki serialnie.
**Nie zaczynać od fazy 5. Zmierzyć fazy 1–4 single-thread najpierw** — możliwe, że wynik
będzie wystarczająco dobry, a patch bez wątków ma nieporównanie większą szansę adopcji.

---

## 3. Struktura patcha C (docelowo)

- Wszystko w `sqlite3.c` w sekcji vdbesort (żadnych nowych plików — amalgamacja!),
  funkcje `static`, prefiks nazw np. `sorterCompact*`/`sorterFastSort*`.
- Feature-gate: `#ifdef SQLITE_ENABLE_SORTER_COMPACT` (albo domyślnie on z
  `#ifdef SQLITE_OMIT_...` — do decyzji przy pitchu).
- Zero zmian w publicznym API, zero zmian w formacie plików/PMA.
- Każda ścieżka ma twardy fallback do stockowego kodu (NOMEM, nietypowy kształt klucza,
  spill, stable-required).

## 4. Matryca testów (obowiązkowa dla każdej fazy)

1. `run_tests.sh --exe <nowy>` — md5 vs stock: NULL/all-NULL/TEXT/mixed/REAL/negatives/
   heavy-ties/LIMIT/DESC/4-key/temp_store=FILE/PMA-spill/<2000-rows.
2. `stress_gather.sh` quick → medium → heavy.
3. Oficjalny suite (testfixture wg pamięci *official-testsuite-msys2*): minimum
   `veryquick.test`; przed jakimkolwiek merge — pełny `all.test` **na tym buildzie**
   (lekcja: all.test builda gather/integer ≠ walidacja builda TEXT).
4. Benchmark: `bench_memory.sql` (50M INT), `bench_text.sql` (10M TEXT),
   `scratchpad/bench_dist.sh` (5 rozkładów) — porównanie stock / Rust-Ultra / C-Ultra.

## 5. Ryzyka correctness (zebrane z całego projektu)

- sign-extension 24/48-bit; serial 7 (REAL) NIE jest INT — fallback (bug REAL już raz był);
- stabilność remisów: lista prepend → reverse przed stabilnym sortem;
- `iMemory/nMemory` są `int` — cap 2 GB na kompakcję, powyżej: relink bez kompakcji;
- tryby pamięci: bulk `aMemory` vs per-rekord malloc (temp_store) — różne zwalnianie;
- `SQLITE_CONFIG_SMALL_MALLOC` → `aMemory==0` od startu;
- UTF-16: BINARY compare = memcmp na bajtach — działa, ale trzymać w matrycy testów;
- embedded NUL w TEXT, wspólne prefiksy >16 B, puste stringi;
- NOMEM w każdym punkcie → fallback bez zmiany zachowania.

## 6. Strategia „dla świata" (kolejność działań)

1. **Faza 1 w C** na osobnej gałęzi `c-port` → zmierzyć. Jeśli gather-only daje wyraźny
   zysk (a powinien — to on był głównym bottleneckiem), to jest gotowy materiał na
   pokazanie: minimalny diff, benchmark, testy.
2. Pitch do SQLite (forum sqlite.org) — po angielsku, w formie: bottleneck → pomiar →
   minimalny patch → wyniki. NIE „mam fork w Rust", tylko „output iteration robi
   pointer-chasing; oto O(n) fix". Wersja Rust zostaje jako proof-of-concept i punkt
   odniesienia w benchmarkach.
3. Fazy 2–4 dokładać dopiero, gdy faza 1 ma odzew albo własną wartość użytkową.
4. Równolegle: wersja Rust (obecna) → praktyczna binarka/DLL dla własnych zastosowań.

## 7. Czego ten dokument świadomie NIE obiecuje

- Że single-thread C osiągnie pełne 3,2× z Rayona — nie osiągnie w fazie sortu;
  odzyska większość zysku z gather + predecode. Dokładne liczby da dopiero benchmark fazy 1/2.
- Że upstream przyjmie patch — ale forma (mały, C-only, fallback, testy, benchmarki,
  użycie ich własnego typeMask) maksymalizuje szanse.
