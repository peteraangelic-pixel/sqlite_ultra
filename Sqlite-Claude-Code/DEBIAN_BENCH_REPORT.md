# Benchmark: Debian 12 / glibc / 2 vCPU — raport

Data: 2026-07-12. Środowisko: Debian GNU/Linux 12 (bookworm), kernel 6.1.158+,
gcc 12.2.0, glibc 2.36, x86_64, 2 vCPU, 3.8 GB RAM.

## Cel

Dodatkowy punkt danych potwierdzający przenośność zysku na kolejnym środowisku
glibc — uzupełnienie raportu WSL2 (Ubuntu 24.04) z `LINUX_BENCH_REPORT.md`.
Szczególna wartość: środowisko z **tylko 2 vCPU** pozwala odizolować zysk
czysto serialny (gather-compaction + predecode) od efektu wątków.

## Konfiguracja kompilacji

```
gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_MAX_WORKER_THREADS=8
    -DSQLITE_TEMP_STORE=2 [-DULTRA_INT1_GATHER]
    sqlite3.c shell.c -o <exe> -lpthread -lm -ldl
```

- **stock**: root `sqlite3.c` (SQLite 3.53.3, zero patcha)
- **ultra**: `Sqlite-Claude-Code/sqlite3.c` (SQLite 3.53.3 + patch Ultra)

## Wyniki (mediany z 3 biegów, 10M wierszy, in-memory: cache=-4 GB, temp_store=MEMORY)

| przypadek | stock | ultra serial | ultra threads=2 | speedup (serial) |
|---|---|---|---|---|
| INT 2-key | 12.40 s | 5.36 s | 5.33 s | **2.3×** |
| INT 3-key | 13.02 s | 5.36 s | 5.41 s | **2.4×** |
| TEXT 1-key | 14.59 s | 5.59 s | 5.51 s | **2.6×** |

### Anomalia spill vs in-memory (stock)

| konfiguracja | czas |
|---|---|
| TEXT, domyślny cache (spill → PMA na dysk) | 13.42 s |
| TEXT, duży cache (in-memory) | 14.55 s |

Stock SQLite jest szybszy **spillując na dysk** niż sortując w pamięci — anomalia
reprodukuje się na Debianie 12, tak jak na WSL2 Ubuntu 24.04 (tam: 8.09 s spill
vs 9.62 s in-memory) i MSYS2 Windows.

## md5 parity

```
OK   INT2  (e18ca0a5ce9a8b57caba7f7bb582459f)
OK   INT3  (e18ca0a5ce9a8b57caba7f7bb582459f)
OK   TEXT  (10b02796b84a93290490ae20937c5afc)
```

Wynik byte-identical we wszystkich trzech zapytaniach (stock vs ultra threads=2).

## Wnioski

1. **Zysk 2.3–2.6× potwierdzony na Debianie 12** — spójny z pomiarem WSL2 Ubuntu
   (2.1–2.2×) i wyższy, prawdopodobnie przez wolniejszy stock na tej konkretnej
   instancji VM przy dużym cache (brak writeback benefitu).

2. **Środowisko 2 vCPU: threads=2 nie różni się od serial** (±0.05 s) —
   potwierdza tezę z raportu WSL2: **cały zysk pochodzi z predecode + gather-compaction**,
   nie z równoległości. Gather-compaction to Data-Oriented Design, nie trick wątkowy.

3. **Anomalia spill reprodukuje się na trzecim środowisku** — mamy teraz trzy
   niezależne platformy (Windows/MSYS2, Ubuntu/WSL2, Debian/VM) z tym samym wzorcem.
   To istotny argument dla upstream pitcha: pokazuje, że pointer-chasing przy
   iteracji wyników jest strukturalnym problemem, nie artefaktem jednej platformy.

4. Środowisko budowy i dane (baza 527 MB) są identyczne z bench_linux.sh (skrypt
   możliwy do powtórzenia na dowolnym Linuksie z gcc).
