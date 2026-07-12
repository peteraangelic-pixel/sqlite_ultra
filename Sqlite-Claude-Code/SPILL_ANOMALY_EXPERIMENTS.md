# Dowody eksperymentalne — anomalia spill vs in-memory

**Data:** 2026-07-12. **Środowisko:** Debian 12 / gcc 12.2 / 2 vCPU / 3.8 GB RAM.  
**Cel:** udokumentować surowe dane pomiarowe potwierdzające mechanizm anomalii.  
Wszystkie wyniki reprodukowalne skryptem poniżej.

---

## Metodologia

```bash
# Kompilacja (z katalogu Sqlite-Claude-Code/):
gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_MAX_WORKER_THREADS=8 -DSQLITE_TEMP_STORE=2 \
    -I. sqlite3.c bench_harness.c -o sqlite3_stock -lpthread -lm -ldl
gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_MAX_WORKER_THREADS=8 -DSQLITE_TEMP_STORE=2 \
    -DULTRA_INT1_GATHER -I. sqlite3.c bench_harness.c -o sqlite3_ultra -lpthread -lm -ldl

# bench_harness.c: ./sqlite3_stock <db> "<pragmas>" "<sql>"  -> wypisuje czas [s]
```

---

## Eksperyment 1: czy dysk ma znaczenie?

**Hipoteza do obalenia:** "spill jest szybszy bo sequential disk I/O".

```
./sqlite3_stock bench.db "PRAGMA cache_size=-4000000;PRAGMA temp_store=MEMORY;" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"

./sqlite3_stock bench.db "PRAGMA cache_size=-512;PRAGMA temp_store=FILE;" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"

TMPDIR=/dev/shm ./sqlite3_stock bench.db "PRAGMA cache_size=-512;PRAGMA temp_store=FILE;" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"
```

**Wyniki (mediany z 3 biegów, TEXT 1-key, 10M wierszy):**

| konfiguracja | czas |
|---|---|
| stock in-memory (big cache) | **6.44 s** |
| stock spill → dysk (/tmp) | **5.00 s** |
| stock spill → RAM (/dev/shm, tmpfs) | **4.70 s** |

**Wniosek:** różnica dysk vs RAM przy spill = **0.30 s** (6%).  
Spill na RAM jest prawie tak szybki jak spill na dysk. **Dysk NIE jest przyczyną anomalii.**  
Anomalia istnieje nawet gdy "dysk" to RAM.

---

## Eksperyment 2: koszt sort vs iteracja (LIMIT 1 trick)

**Metodologia:** `LIMIT 1` na subquery wymusza kompletny sort (SQLite musi posortować
wszystko zanim wyda pierwszy wiersz przez korutynę), ale iteracja zwraca tylko 1 wiersz.

```
# ~koszt sortowania (sort + 1 wiersz):
./sqlite3_stock bench.db "<pragma>" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name LIMIT 1);"

# koszt sortowania + pełna iteracja 10M:
./sqlite3_stock bench.db "<pragma>" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"
```

**Wyniki:**

| tryb | LIMIT 1 (~sort only) | pełna iteracja | koszt iteracji |
|---|---|---|---|
| SPILL | **0.68 s** | 4.99 s | 4.31 s |
| IN-MEMORY | **0.92 s** | 6.09 s | 5.17 s |

**Dwa wnioski z jednej tabeli:**

1. **Sort in-memory jest 35% wolniejszy** (0.92 vs 0.68 s) — bo jeden sort 10M
   nie mieści się w cache CPU, podczas gdy spill sortuje ~1000 × 9k rekordów
   które mieszczą się w L2.

2. **Iteracja in-memory jest 20% wolniejsza** (5.17 vs 4.31 s) — pointer-chasing
   po losowej pamięci vs sekwencyjny odczyt merge engine z pliku.

**Oba efekty są niezależne i sumują się.**

---

## Eksperyment 3: liczba PMAs nie ma znaczenia

**Hipoteza do obalenia:** "spill jest szybszy bo merge jest efektywny (I/O)".  
Jeśli to prawda, więcej PMAs = więcej merge operacji = wolniej.

```
for cache in -128 -512 -2048 -16384; do
  ./sqlite3_stock bench.db "PRAGMA cache_size=$cache;PRAGMA temp_store=FILE;" \
      "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"
done
```

**Wyniki:**

| cache | liczba PMAs | czas |
|---|---|---|
| 128 KB | ~4806 | 4.91 s |
| 512 KB | ~1201 | 4.87 s |
| 2048 KB | ~300 | 5.07 s |
| 16384 KB | ~37 | 5.13 s |
| in-memory | 0 | 5.93 s |

**Wniosek:** 130× więcej PMAs (4806 vs 37) → różnica czasu **tylko 0.22 s** (4%).  
Gdyby merge był bottleneckiem, 130× więcej PMAs dałoby dramatyczne spowolnienie.  
**Merge NIE jest bottleneckiem.** Bottleneck jest w iteracji wyników.

---

## Eksperyment 4: Ultra eliminuje paradoks

```
./sqlite3_stock  bench.db "PRAGMA cache_size=-512;PRAGMA temp_store=FILE;" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"  # spill

./sqlite3_stock  bench.db "PRAGMA cache_size=-4000000;PRAGMA temp_store=MEMORY;" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"  # in-memory

ULTRA_TIMING=1 \
./sqlite3_ultra bench.db "PRAGMA cache_size=-4000000;PRAGMA temp_store=MEMORY;" \
    "SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"  # Ultra in-memory
```

**Wyniki:**

| konfiguracja | czas | nota |
|---|---|---|
| stock spill → dysk | 4.88 s | paradoks: szybciej niż in-memory |
| stock in-memory | 6.29 s | wolniejszy mimo całości w RAM |
| **Ultra in-memory** | **5.35 s** | eliminuje pointer-chasing przez gather |

`ULTRA_TIMING=1` potwierdza ścieżkę:
```
[ultraC] text1 n=10000000 decode=0.369 sort=1.443 gather=1.244
```

**Ultra zmniejsza anomalię z 1.29× do 1.10×** (stock: spill/in-memory = 4.88/6.29 = 1.29×;
Ultra: spill/ultra = 4.88/5.35 = 1.10×). Gather eliminuje pointer-chasing ale nie
eliminuje różnicy w koszcie sortu (jeden duży vs małe porcje w cache CPU).

---

## Podsumowanie mechanizmu

```
ANOMALIA = SORT_COST_DIFF + ITER_COST_DIFF

gdzie:
  SORT_COST_DIFF = 0.24 s  (in-memory 0.92s vs spill 0.68s)
                            spill sortuje małe PMA w cache CPU
                            in-memory sortuje 10M — nie mieści się w LLC

  ITER_COST_DIFF = 0.86 s  (in-memory 5.17s vs spill 4.31s)
                            in-memory: pNext = losowy adres = cache miss/wiersz
                            spill:     merge engine czyta sekwencyjnie z pliku

ULTRA fix = eliminuje ITER_COST_DIFF przez gather-compaction
            (nie eliminuje SORT_COST_DIFF — to wymaga porcjowania sortu)
```

---

## Jak przekazać Claude Code

Plik ten zawiera **wszystkie surowe liczby i komendy do reprodukcji**.
Claude Code może uruchomić te same komendy na WSL2 z natywnym harness 3.53.3
i porównać wyniki — mechanizm powinien reprodukować się na każdej platformie.
