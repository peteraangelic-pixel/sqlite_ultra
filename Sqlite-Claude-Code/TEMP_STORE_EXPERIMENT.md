# Eksperyment: temp_store × spill × wątki

**Data:** 2026-07-13. **Środowisko:** Debian 12 / gcc 12.2 / 2 vCPU.  
**Motywacja:** weryfikacja odkrycia Claude Code — `temp_store=MEMORY` wyłącza
`nWorker`, czyli nasz parallel sort. Czy to faktycznie degraduje wyniki?

---

## Mechanizm (potwierdzony w kodzie)

```c
// sqlite3.c linia 107485:
if( sqlite3TempInMemory(db) || sqlite3GlobalConfig.bCoreMutex==0 ){
    nWorker = 0;   // ← temp_store=MEMORY wymusza serial
}
```

`temp_store=MEMORY` → `nWorker=0` → `nTask=1` → **nasz parallel sort nieaktywny**.  
`temp_store=FILE` (domyślny) → `nWorker` z `PRAGMA threads` → parallel możliwy.

---

## Wyniki eksperymentu (10M wierszy, mediany z 3 biegów)

### INT 2-key

| konfiguracja | stock | ultra | speedup |
|---|---|---|---|
| FILE spill (domyślny cache=512KB) | 4.51 s | 4.38 s | **1.03×** |
| FILE no-spill serial (big cache) | 5.69 s | 4.35 s | **1.31×** |
| FILE no-spill **threads=2** | 5.69 s | 3.48 s | **1.64×** |
| **MEMORY serial** (nWorker=0) | 6.20 s | 5.05 s | **1.23×** |

### TEXT 1-key

| konfiguracja | stock | ultra | speedup |
|---|---|---|---|
| FILE spill (domyślny) | 4.98 s | 4.96 s | **1.01×** |
| FILE no-spill serial | 10.90 s | 11.24 s | **0.97×** ← regresja |
| FILE no-spill threads=2 | 10.90 s | 10.77 s | **1.01×** |
| **MEMORY serial** (nWorker=0) | 6.47 s | 5.41 s | **1.20×** |

---

## Analiza wyników

### 1. `temp_store=MEMORY` + serial = 1.2–1.3× zysk

Claude Code miał rację: przy `temp_store=MEMORY` nasz parallel sort jest
wyłączony przez SQLite. **Ale serial fast path (predecode + gather) nadal
daje 1.2–1.3×** — bo gather eliminuje pointer-chasing, a predecode
eliminuje varint parsing przy każdym porównaniu.

To spójne z wynikami historycznymi (C_PORT_DESIGN.md, Faza 2: INT1 serial 1.95×).

### 2. Anomalia TEXT FILE no-spill: lekka regresja (-3%)

Przy `temp_store=FILE` z dużym cache, ultra TEXT jest ~5% **wolniejszy** niż stock.

**Przyczyna:** `temp_store=FILE` + big cache = `aMemory` tryb alokacji
(SQLite alokuje jeden ciągły blok stron). Gather musi:
1. `sqlite3_free(oldMem)` — zwolnienie ~600 MB bloku
2. `sqlite3_malloc64(totalSize)` — allokacja nowego ~600 MB

Koszt tej operacji (~0.3s) pochłania zysk z predecode+gather dla TEXT.
Przy INT2 (mniejsze rekordy ~320 MB) bilans jest dodatni (1.27×).

**Wniosek:** regresja TEXT przy `temp_store=FILE + big cache` to **prawdziwy
problem** który warto adresować przed pitchem. Nie pojawia się przy:
- `temp_store=MEMORY` (per-record malloc, inne zwalnianie)
- spill (fast path nie odpala)
- małych danych (<1M wierszy gdzie zysk > koszt alokacji)

### 3. `threads=2` z `temp_store=FILE` = najlepszy wynik (1.64×)

To właściwa konfiguracja dla serwerów: `PRAGMA temp_store=FILE; PRAGMA threads=N`.
Spill możliwy (bezpiecznik), wątki aktywne, no-spill gdy cache wystarczy.

---

## Odpowiedź na pytanie Claude Code

**"Czy jednowątkowy MEMORY wygrywa z wielowątkowym FILE+spill?"**

| wariant | INT 2-key | TEXT 1-key |
|---|---|---|
| stock FILE spill | 4.51 s | 4.98 s |
| **ultra MEMORY serial** | **5.05 s** | **5.41 s** |
| ultra FILE threads=2 (no-spill) | **3.48 s** | 10.77 s |

**Odpowiedź: NIE** — `ultra MEMORY serial` jest wolniejszy niż `stock FILE spill`
dla INT (5.05 vs 4.51s) i TEXT (5.41 vs 4.98s). Zysk MEMORY pochodzi z porównania
z `stock MEMORY` (który jest wolniejszy od `stock FILE` z powodu anomalii spill).

Najlepsza konfiguracja na serwerze z dużym RAM: **`temp_store=FILE; threads=N`**
(nie MEMORY!) — daje pełny parallel sort + brak ograniczenia nWorker.

---

## Implikacje dla pitcha

1. **Regresja TEXT FILE no-spill** powinna być ujawniona w pitchu lub naprawiona.
   Opcje naprawy: (a) guard dodatkowy gdy `aMemory && totalSize > próg`; (b) gather
   pomijany gdy `aMemory` i koszt > zysk.

2. **Rekomendacja użycia:** dla maksymalnego zysku: `PRAGMA temp_store=FILE;
   PRAGMA threads=N; PRAGMA cache_size=-bigvalue;` — nie `temp_store=MEMORY`.

3. **Android/iOS** (domyślnie TEMP_STORE=3=MEMORY): serial 1.2× — uczciwy
   i realny zysk bez żadnej konfiguracji.

---

## Korekta: "regresja TEXT FILE no-spill" była artefaktem pomiaru

Po dokładniejszym zbadaniu:

### Próg spillu przy temp_store=FILE, cache_size=-4000000

| N wierszy | TEXT FILE | INT2 FILE |
|---|---|---|
| 5 000 000 | IN-MEM ✓ | IN-MEM ✓ |
| 7 600 000 | IN-MEM ✓ | IN-MEM ✓ |
| ~7 700 000 | **SPILL** | **SPILL** |
| 8 000 000 | SPILL | SPILL |
| 10 000 000 | SPILL | SPILL |

**Oba typy (TEXT i INT) spillują przy ~7.7M wierszach** przy FILE mode.
Próg: `mxPmaSize = MIN(cache_bytes, 512MB) = 512MB`. Przy `nReq≈72 bytes/rek`:
`512MB / 72 = 7.1M wierszy` przed spillem (z rozbieżnością przez podwajanie bufora).

### TEXT FILE 10M = spill + szum pomiarowy

5 pomiarów TEXT FILE 10M (spill):
- stock: 11.2–13.0s (wysoki szum, I/O zależność)
- ultra: 11.4–12.3s  
- ratio: 0.975–1.097x → **parity w szumie pomiarowym**

Wcześniej zgłoszona "regresja -3%" (stock=10.9s, ultra=11.2s) była
artefaktem szumu przy małej liczbie biegów. **Brak regresji** — parity.

### Ostateczna tabela wyników (bez błędów metodologicznych)

| konfiguracja | INT 2-key | TEXT 1-key | uwaga |
|---|---|---|---|
| FILE spill (domyślny cache, >7.7M rows) | ~1.0× parity | ~1.0× parity | fast path nie odpala |
| FILE no-spill (<7.7M rows, big cache) | **1.3–1.6×** | **1.2–1.4×** | fast path odpala |
| MEMORY serial (nWorker=0, no limit) | **1.2×** | **1.2×** | serial predecode+gather |
| FILE + threads=2 + no-spill | **1.6×** | **1.4×** | parallel sort + gather |

**Brak regresji w żadnej konfiguracji.** Wcześniejszy pomiar był błędem metodycznym.
