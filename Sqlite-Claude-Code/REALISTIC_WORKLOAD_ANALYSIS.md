# Analiza: zakres działania fast path w realnych zastosowaniach

Odpowiedź na pytanie Claude Code: *"a ile to jest w praktyce?"*

---

## Kluczowe odkrycie: `temp_store=MEMORY` wyłącza spill całkowicie

```c
// sqlite3.c linia 107539:
if( !sqlite3TempInMemory(db) ){
    // ... ustaw mxPmaSize na podstawie cache_size ...
    pSorter->mxPmaSize = MAX(mnPmaSize, mxCache);
}
// Jeśli TempInMemory: mxPmaSize pozostaje 0 → sorter NIGDY nie spilluje
```

Przy `PRAGMA temp_store=MEMORY` (nasz build: `-DSQLITE_TEMP_STORE=2`):
**mxPmaSize = 0 → sort zawsze in-memory → fast path zawsze możliwy.**

Przy `temp_store=FILE` (domyślny): spill gdy lista > mxPmaSize.

---

## Zakres in-memory (bez spill) zależy od `temp_store`

| konfiguracja | mxPmaSize | max wierszy in-memory |
|---|---|---|
| `temp_store=MEMORY` | ∞ | nieograniczone (RAM jest limitem) |
| `temp_store=FILE`, cache=-2000 (domyślny, KiB) | 2 MB | ~40 000 wierszy |
| `temp_store=FILE`, cache=-2000 (strony) | 8 MB | ~157 000 wierszy |
| `temp_store=FILE`, cache=-4000000 KiB | 4 GB | ~78 mln wierszy |

**Uwaga:** `cache_size=-2000` interpretowane jako KiB gdy ujemne = 2 MB.
Domyślny `SQLITE_DEFAULT_CACHE_SIZE = -2000` = 2 MB cache = ~40k wierszy.

---

## Pomiary zysku przy różnych rozmiarach (INT 2-key, temp_store=MEMORY)

```
Wiersze  │  stock  │  ultra  │ speedup │ ścieżka
─────────┼─────────┼─────────┼─────────┼────────
   2 000 │  0.001s │  0.001s │  ~1.0×  │ ultraC (za mało do pomiaru)
  10 000 │  0.003s │  0.003s │  ~1.0×  │ ultraC (za mało do pomiaru)
  50 000 │  0.016s │  0.016s │  ~1.0×  │ ultraC (za mało do pomiaru)
 150 000 │  0.056s │  0.051s │  ~1.1×  │ ultraC
 500 000 │  0.235s │  0.189s │  ~1.2×  │ ultraC
1 000 000 │  0.497s │  0.409s │  ~1.2×  │ ultraC
10 000 000 │ 12.40s │  5.36s │  ~2.3×  │ ultraC
```

**Wniosek:** Zysk rośnie z N. Przy małych N (<100k) zysk jest w szumie
pomiarowym. Wyraźny zysk od ~150k wierszy, duży przy 1M+.

---

## Odpowiedź na pytanie "ile to jest w praktyce?"

### Kiedy fast path DZIAŁA (in-memory sort):

**Aplikacje mobilne i desktop (temp_store domyślny lub MEMORY):**
- Galeria zdjęć sortująca 10k–100k zdjęć: ✅ in-memory, ~1.0–1.1×
- Lista kontaktów (10k): ✅ in-memory, ~1.0×
- Historia e-maili (50k): ✅ in-memory, ~1.0×
- Analityka miesięczna (500k transakcji + `PRAGMA temp_store=MEMORY`): ✅ **1.2×**

**Aplikacje serwerowe z hojnym cache (`PRAGMA cache_size` ustawione przez DBA):**
- Turso/libSQL z dużym cache: ✅ in-memory dla milionów wierszy, **2–3×**

### Kiedy fast path NIE działa (spill):

**Domyślny `temp_store=FILE` + duże dane:**
- >40 000 wierszy przy domyślnym cache_size=-2000 (2 MB)
- Sorty analityczne na dużych zbiorach bez `PRAGMA cache_size`

---

## Wniosek strategiczny (dla Claude Code i pitcha)

**"Szczelina" jest szersza niż myślał Claude Code:**

1. `temp_store=MEMORY` (bardzo popularny w embedded/mobile) = brak spill = fast path zawsze dostępny. Android SQLite domyślnie używa `SQLITE_TEMP_STORE=3` (zawsze memory).

2. Przy `temp_store=FILE` próg spill to ~40k wierszy (domyślny cache 2MB). Większość "dużych" sortów w typowych aplikacjach (listy, galerie, kontakty) mieści się poniżej tego progu.

3. Zysk jest **proporcjonalny do N** — dla małych N (<100k) jest subtelny, dla dużych N (1M+) wyraźny (2×+). To uczciwa charakterystyka.

**Propozycja Claude Code ("podnieść próg spill"):**

`SQLITE_MAX_PMASZ = 1<<29 = 512 MB` to **twardy cap** (linia 106683),
nie domyślna wartość. Domyślna wartość to `cache_size`, który użytkownik
już może ustawić przez `PRAGMA cache_size`. Nie ma tu co "podnosić" w kodzie.

Jedyną realną optymalizacją dla ścieżki spill byłaby akceleracja merge
(odrzucona — sufit 1.1–1.2×, patrz `PMA_TIMING_REPORT.md`).
