# Analiza anomalii: spill szybszy niż sort in-memory

Pierwotna analiza: gałąź `arena/019f56b7-sqlite-ultra` (Debian 12 / gcc 12.2 /
2 vCPU / 3.8 GB RAM, 2026-07-12). Ta wersja: zweryfikowana i skorygowana danymi
z pięciu środowisk `MULTIPLATFORM_BENCH_REPORT.md` (ta sama data).

---

## Fakty pomiarowe

TEXT 1-key ORDER BY, 10M wierszy, stock SQLite 3.53.3, Debian 12 (2 vCPU):

| konfiguracja | czas |
|---|---|
| `temp_store=FILE`, mały cache (spill na fizyczny dysk) | 4.91 s |
| spill do `/dev/shm` (RAM-dysk) | 4.62 s |
| `temp_store=MEMORY`, duży cache (w pełni in-memory) | **14.36 s** |

Dwa rozstrzygające fakty:

1. **Dysk nie ma znaczenia.** Spill na NVMe i spill do RAM-dysku różnią się
   o ~6% — page cache systemu absorbuje I/O. Anomalia to zjawisko czysto
   procesorowe, nie dyskowe.
2. Nasz własny harness (`bench_linux.sh`) buduje binarki z
   `SQLITE_TEMP_STORE=2`, więc „spill" w naszej diagnostyce też idzie do
   pamięci — i anomalia dalej się reprodukuje. Potwierdzenie niezależne.

## Skala anomalii zależy od CPU, nie od libc (nasze 5 środowisk)

| środowisko | stock spill | stock in-memory | anomalia |
|---|---|---|---|
| glibc / Ryzen 5950X | 8.09 s | 9.62 s | 1.19× |
| musl / Ryzen 5950X | 9.20 s | 9.92 s | 1.08× |
| bionic / Ryzen 5950X | 10.20 s | 11.54 s | 1.13× |
| **ARM64 Neoverse-N2 (2 vCPU)** | **6.86 s** | **13.16 s** | **1.92×** |
| Apple Silicon | 14.35 s | 11.43 s | brak (odwrócona) |
| Debian 12 VM (2 vCPU, mały LLC) | 4.91 s | 14.36 s | 2.92× |

Wzorzec: im słabsza hierarchia pamięci względem rozmiaru danych (mały LLC,
serwerowe rdzenie o wysokiej latencji RAM), tym anomalia większa. Apple
Silicon (ogromne L2, bardzo niska latencja pamięci) w ogóle jej nie ma.
Uwaga do wiersza Debian: VM ma 3.8 GB RAM przy `cache_size` ~4 GB — liczby
in-memory mogą zawierać presję pamięci; kierunek jest jednak zgodny z ARM.

---

## Mechanizm — dlaczego spill wygrywa ze ścieżką in-memory

### Ścieżka SPILL (`bUsePMA=1`)

Podczas INSERT sorter co ~N rekordów (po przekroczeniu `mxPmaSize`) woła
`vdbeSorterFlushPMA()`: sortuje **małą paczkę** i zapisuje ją sekwencyjnie
jako PMA. Przy `SorterRewind()` → K-way merge (`vdbeMergeEngineStep`),
który czyta sekwencyjnie.

Spill jest szybki z dwóch powodów:

1. **Małe sorty mieszczą się w cache CPU.** Każda paczka (rzędu setek KB)
   siedzi w L2/L3 — zero LLC thrashingu. Jeden sort 10M elementów stale
   wyrzuca dane z cache.
2. **Zapis i odczyt są sekwencyjne.** Prefetcher sprzętowy i page cache
   pracują z pełną wydajnością.

### Ścieżka IN-MEMORY (`bUsePMA=0`)

10M rekordów trafia do listy jednokierunkowej pod losowymi adresami.
Po sortowaniu lista jest nadal rozrzucona po pamięci, a iteracja wyników
(`SorterNext`) to `pFree->u.pNext` — **pointer chasing**: każdy wiersz to
potencjalny TLB miss + cache miss (~100 ns). To jest bottleneck, nie sam
sort (zmierzone: sort INT to ~0.3 s z 24 s całości na Windows).

---

## Spill i Ultra są szybkie z RÓŻNYCH powodów (komplementarność)

**Spill**: małe sorty w cache CPU + sekwencyjny odczyt merge — rozwiązuje
pointer-chasing *przy okazji*, przez strukturę I/O.

**Ultra**: predecode (varint parsowany raz, nie przy każdym porównaniu) +
gather-compaction (kopiowanie do ciągłego bufora w kolejności posortowanej,
sekwencyjny relink `pNext`) — rozwiązuje pointer-chasing *celowo*, bez I/O.

Ultra nadal robi **jeden sort 10M** i nie korzysta z efektu małych sortów
w cache. Konsekwencja zależy od platformy:

| środowisko | stock spill | Ultra in-memory | kto wygrywa |
|---|---|---|---|
| Windows / Ryzen | 5.96 s | 2.33 s (threads=8) / 4.66 s serial | **Ultra** |
| glibc / Ryzen | 8.09 s | 4.26 s | **Ultra** |
| musl / Ryzen | 9.20 s | 4.77 s | **Ultra** |
| bionic / Ryzen | 10.20 s | 5.93 s | **Ultra** |
| ARM64 Neoverse | 6.86 s | 3.61 s | **Ultra** |
| Apple Silicon | 14.35 s | 7.49 s | **Ultra** |
| Debian VM (2 vCPU, mały LLC) | 4.91 s | 5.37 s | spill (+9%) |

Korekta względem pierwotnej analizy z gałęzi arena: teza „Ultra jest ~15%
wolniejszy od spill" dotyczy WYŁĄCZNIE słabej maszyny 2-vCPU z małym LLC.
W pozostałych sześciu środowiskach Ultra in-memory **bije stockowy spill
wprost** — od 1.2× (bionic) do 1.9× (ARM64, Apple).

---

## Zbadane i odrzucone optymalizacje (nie wracać bez nowych danych)

1. **Usunięcie Pass 1 gathera** (zliczanie `totalSize`): zysk 0.5% = szum.
   Pass 1 pełni rolę rozgrzewki cache przed kopiowaniem w Pass 2, a przy
   równoległym gatherze jest **strukturalnie niezbędny** — chunki muszą
   znać z góry swoje offsety docelowe (prefix sums w `ultraSorterRelinkSorted`).
2. **Porcjowanie sortu w RAM** (symulacja efektu spillu bez dysku): sufit
   ~15% na słabych CPU, ~0% na mocnych, kosztem ~200 linii reinwencji
   external merge-sortu w pamięci. Odrzucone — prostota patcha to warunek
   akceptacji upstream.
3. **LSD radix sort dla INT 1-key** (gałąź arena, commit cfa5634, revert
   604d729): sort szybszy o 13%, ale end-to-end tylko -2% (gather dominuje);
   egzotyczny algorytm + operacje bitowe = ryzyko odbioru upstream. Revert.
4. Akceleracja ścieżki spillu (strategie A i C1, `PMA_TIMING_REPORT.md`):
   sufity ≤ ~1.2×, wątek zamknięty wcześniej.

---

## Dlaczego autorzy SQLite tego nie naprawili

Prawdopodobnie problem jest znany, ale: (1) gather kosztuje przejściowo
dodatkową pamięć (bufor ciągły; starą listę zwalniamy po kopiowaniu),
(2) sam gather bez predecode ma bilans zerowy (zmierzone w fazie 1 portu C —
płaci pass, żeby zaoszczędzić pass; dopiero predecode+gather daje zysk),
(3) anomalia jest kontrintuicyjna („więcej RAM = wolniej") i niewidoczna bez
pomiaru, (4) z domyślnym cache 10M wierszy spilluje, więc większość
użytkowników jej nie dotyka.

## Wniosek dla pitcha

Nie twierdzimy, że Ultra robi to samo co spill. Poprawne sformułowanie:

- spill eliminuje pointer-chasing przy okazji (struktura I/O), Ultra —
  celowo (gather-compaction); oba usuwają główny bottleneck in-memory;
- na typowym sprzęcie (desktop x86, ARM serwerowy, Apple) Ultra in-memory
  jest szybsze także od stockowego spillu;
- kluczowy argument pozostaje: **dziś zwiększenie `cache_size` POGARSZA
  wydajność ORDER BY** — patch usuwa ten paradoks, a jego waga rośnie tam,
  gdzie SQLite jest najpowszechniejszy (ARM: anomalia 1.9×).
