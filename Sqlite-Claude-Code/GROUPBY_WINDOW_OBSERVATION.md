# Obserwacja: GROUP BY / DISTINCT / window functions a fast path parsort

Data: 2026-07-05. Zadanie czysto obserwacyjne (Horyzont 1 pkt 1) — **zero zmian
kodu**. Pytanie: czy fast path linii stabilnej (`c-port-3533-port` @ e85009d,
binarka `sqlite3_parsort_gather.exe` z fazy 5) uruchamia się dla GROUP BY /
DISTINCT / window ORDER BY, skoro używają tego samego sortera co ORDER BY.

Setup: baza `../pma_bench_10m.db` (10M wierszy: `b` INT ~100 tys. wartości,
`a` INT wysokiej kardynalności, `name` TEXT 37 B), `PRAGMA cache_size=-2000000`,
stock = `sqlite3_3533_stock.exe` (3.53.3), mediany z 3 biegów, detekcja ścieżki
przez `ULTRA_TIMING=1` (markery `[ultraC]`), md5 na pełnych zbiorach wyników.

## Macierz uruchomień (10M, in-memory)

| przypadek | ścieżka | dlaczego |
|---|---|---|
| ORDER BY a,b (referencja) | **int2** ✓ | guard jak dotąd |
| GROUP BY b (INT 1 klucz) | **int1** ✓ | sorter GROUP BY = ten sam vdbeSorterSort |
| GROUP BY b,a (INT 2 klucze) | **int2** ✓ | jw. |
| window `sum() OVER (ORDER BY a)` | **int1** ✓ | window ORDER BY też sortuje sorterem |
| DISTINCT b / DISTINCT name | fallback (architektura) | DISTINCT **nie używa sortera** — opcode `OpenEphemeral` (efemeryczne B-drzewo z testem unikalności); fast path z definicji nie ma zastosowania, stock robi identycznie |
| GROUP BY name (TEXT, 10M) | fallback (spill) | wiersz ~37 B + 16 B SorterRecord ⇒ ~550 MB > `SQLITE_MAX_PMASZ` (512 MB, twardy limit niezależny od cache_size) ⇒ `bUsePMA=1` |
| GROUP BY name (TEXT, 5M) | **text1** ✓ (`n=5000000`) | pod limitem 512 MB — potwierdza, że TEXT GROUP BY działa; ograniczenie to zakres in-memory, nie GROUP BY |

Nawiasem: `EXPLAIN QUERY PLAN` pisze „USE TEMP B-TREE" i dla GROUP BY, i dla
DISTINCT, ale mechanizmy są różne (sorter vs prawdziwe B-drzewo) — rozstrzyga
`EXPLAIN` (SorterOpen vs OpenEphemeral).

## Wyniki (mediany z 3, sekundy; md5 = pełen wynik zapytania)

| zapytanie (10M) | stock | parsort serial | parsort T=8 | md5 |
|---|---|---|---|---|
| `SELECT b,count(*) GROUP BY b` | 3,15 | 1,84 (**1,7×**) | 1,67 (**1,9×**) | identyczne ×3 |
| `SELECT b,a,count(*) GROUP BY b,a` | 7,19 | 3,28 (**2,2×**) | 2,98 (**2,4×**) | identyczne ×3 |
| `SELECT id,sum(b) OVER (ORDER BY a)` | 9,39 | 5,82 (**1,6×**) | 5,60 (**1,7×**) | identyczne ×3 |

(T=8 = wymuszony parallel knobem dev `ULTRA_SORT_THREADS=8 ULTRA_SORT_MIN=2000`.)
Speedupy są niższe niż w czystym ORDER BY (do 3,4×), bo agregacja/maszyneria
okienkowa to stały koszt poza sorterem — patch przyspiesza tylko część sortującą.

## Czy można to uczciwie wspomnieć w pitchu?

Tak, jedno zdanie w stylu: *"Because GROUP BY and window-function sorts go
through the same sorter, the fast path also engages there when the key shape
matches (measured 1.6–2.4× on 10M-row GROUP BY / window workloads, output
md5-identical to stock)."* Uczciwe, bo:
- poparte pomiarem + md5 (3 przypadki × 3 konfiguracje),
- sorter to wspólna maszyneria — cała dotychczasowa walidacja sortera
  (veryquick ×2, all.test 4,29 mln, tortura remisów) obejmuje te ścieżki,
- liczby podajemy własne, niższe od ORDER BY — bez przesady marketingowej.

NIE wspominać: DISTINCT (inny mechanizm, zero zysku) ani liczb TEXT GROUP BY
(zmierzone tylko zaangażowanie na 5M, bez benchmarku czasowego).

**Decyzja o dopisaniu do pitcha należy do użytkownika — nic nie dodano.**
