# Analiza anomalii: spill na dysk szybszy niż sort in-memory

Data: 2026-07-12. Środowisko: Debian 12 / gcc 12.2 / 2 vCPU / 3.8 GB RAM.

---

## Fakty pomiarowe

TEXT 1-key ORDER BY, 10M wierszy, stock SQLite 3.53.3:

| konfiguracja | czas | 
|---|---|
| `temp_store=FILE`, mały cache (prawdziwy spill na dysk) | **~5.0 s** |
| `temp_store=MEMORY`, duży cache (w pełni in-memory) | **~14.2 s** |

Spill na fizyczny dysk jest **2.8× szybszy** niż sort w RAM. Anomalia
reprodukuje się na 3 platformach (Windows, Ubuntu, Debian).

---

## Dlaczego — mechanizm

### Ścieżka SPILL (`bUsePMA=1`)

Podczas INSERT rekordów sorter co ~N rekordów (gdy lista przekroczy
`mxPmaSize`) wywołuje `vdbeSorterFlushPMA()`:

```
wstawia ~9000 rekordów  →  sort ~9000 elementów  →  zapisz sekwencyjnie do pliku PMA
wstawia ~9000 rekordów  →  sort ~9000 elementów  →  zapisz sekwencyjnie do pliku PMA
... (1000× dla 10M wierszy przy cache=512 KB)
```

Przy `SorterRewind()`: `vdbeSorterSetupMerge()` → K-way merge z `vdbeMergeEngineStep()`,
który czyta z pliku **sekwencyjnie** — prefetch OS działa, zero cache missów.

### Ścieżka IN-MEMORY (`bUsePMA=0`)

Podczas INSERT: **wszystkie** 10M rekordów trafiają do linked list w
losowych adresach pamięci.

Przy `SorterRewind()`: `vdbeSorterSort()` → jeden sort 10M elementów →
lista jest dalej rozrzucona po pamięci.

Przy iteracji (`SorterNext`):
```c
pSorter->list.pList = pFree->u.pNext;  // pointer chasing
```

Każde `pNext` to losowy adres → **cache miss** na każdym wierszu.

### Dlaczego spill jest szybszy — trzy powody

**1. Małe sorty mieszczą się w cache CPU.**
Każdy PMA to ~9000 rekordów × 63 bajtów = ~550 KB. Mieści się w L2/L3.
Sort 10M elementów = ogromna presja na cache, dane stale wyrzucane z LLC.

**2. Spill zapisuje i czyta sekwencyjnie.**
`vdbePmaWriteBlob()` → jeden pass po liście, zapis po kolei.
`vdbeMergeEngineStep()` → czyta z pliku buforem stronnicowym, sekwencyjnie.
Nawet na dysku sequential I/O jest szybszy niż random access w RAM.

**3. In-memory iteracja = pointer chasing.**
Po sort in-memory lista jest wciąż powiązana wskaźnikami do losowych
adresów. Każdy `Next` = losowy dostęp → TLB miss + cache miss ~100 ns.
Przy 10M wierszy: 10M × 100 ns = ~1 sekunda tylko na pointer chasing
(reszta to koszt sortu samego w sobie).

---

## Czy to można naprawić? 

**Tak — i właśnie to robi gather-compaction z Ultra.**

### Co robi gather-compaction

Po sort in-memory, Ultra kopiuje rekordy do **jednego ciągłego bufora**
w posortowanej kolejności i przepina `pNext` sekwencyjnie:

```c
// ultraSorterRelinkSorted() - po sort
u8 *dst = newContiguousBuffer;
for(j=0; j<nElem; j++){
    SorterRecord *r = KEYED_REC(j);  // posortowana kolejność
    memcpy(dst, r, 16 + r->nVal);    // kopiuj do ciągłego bufora
    ((SorterRecord*)dst)->u.pNext = dst + ROUND8(16+r->nVal);  // sekwencyjne pNext
    dst += ROUND8(16 + r->nVal);
}
```

Iteracja staje się sekwencyjnym odczytem — **identyczna struktura dostępu
jak w ścieżce spill**, ale bez dysku.

### Wyniki po gather-compaction

| konfiguracja | stock | ultra z gather |
|---|---|---|
| spill (temp_store=FILE) | 5.0 s | 5.1 s (parity — nasz fast path nie odpala) |
| in-memory | 14.2 s | **5.7 s (2.5×)** |

**Ultra eliminuje anomalię.** Po gather-compaction ścieżka in-memory
jest prawie tak szybka jak spill — bo robi to samo co spill: sekwencyjny
odczyt z ciągłego obszaru pamięci.

---

## Dlaczego autorzy SQLite nie naprawili tego wcześniej

**Najprawdopodobniej znają problem** — Richard Hipp jest świadomy
architektury sortera. Możliwe przyczyny braku fix:

1. **Gather kosztuje pamięć.** Dodatkowy bufor = 2× pamięci na dane
   (oryginalna lista + gather buffer). Dla dużych zbiorów to może być
   problem. Ultra rozwiązuje to przez zwolnienie starej listy po gather.

2. **Gather kosztuje czas.** Jeden dodatkowy pass O(n) po danych.
   Bez predecode zysk był zerowy (mierzone w C_PORT_DESIGN.md, Faza 1:
   serialna kompakcja bez predecode = regresja bo płaci za pass żeby
   zaoszczędzić pass). **Dopiero połączenie predecode + gather daje zysk.**

3. **Anomalia jest nieoczywista.** Benchmark "in-memory jest wolniejszy
   niż spill" nie jest intuicyjny — większość użytkowników zakłada że
   "więcej RAM = szybciej". Problem jest niewidoczny bez mierzenia.

4. **Zakres jest ograniczony.** Anomalia dotyczy tylko sortów które:
   (a) mieszczą się w RAM (duży cache), (b) iterują pełny wynik.
   Z domyślnym cache_size sortowanie 10M wierszy spilluje i anomalia
   nie występuje. Większość użytkowników używa domyślnego cache.

---

## Wniosek dla pitcha

Anomalia jest **prawdziwym, mierzalnym, zrozumiałym problemem** z jasną
przyczyną (pointer chasing) i czystym rozwiązaniem (gather-compaction).

Kluczowy argument: gather-compaction sprawia że ścieżka in-memory
osiąga zbliżony czas do ścieżki spill — eliminując sytuację w której
"danie SQLite więcej pamięci" pogarsza wydajność.

Nie ma potrzeby "naprawiania spill path" — **spill działa dobrze**.
Trzeba naprawić **in-memory path** żeby działała tak dobrze jak spill.
I właśnie to robi patch.
