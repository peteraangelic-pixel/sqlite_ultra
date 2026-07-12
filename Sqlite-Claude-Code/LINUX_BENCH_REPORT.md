# Linux (WSL2) benchmark — sanity check wyników z Windows

Data: 2026-07-12. Cel: zweryfikować, czy przyspieszenia mierzone dotąd wyłącznie
na Windows/MSYS2-MinGW64 utrzymują się na natywnym toolchainie linuksowym,
zanim pitch zostanie pokazany maintainerom (żyjącym na Linuksie).

## Środowisko

- WSL2, Ubuntu 24.04, kernel 6.18.33.2-microsoft-standard-WSL2
- gcc 13.3.0 (Ubuntu), glibc; AMD Ryzen 9 5950X (16C/32T), 31 GB RAM w WSL
- Obie binarki z identycznymi flagami: `-O3 -DSQLITE_THREADSAFE=1
  -DSQLITE_MAX_WORKER_THREADS=8 -DSQLITE_TEMP_STORE=2`; ultra dodatkowo
  `-DULTRA_INT1_GATHER`. Źródła: czysty stock 3.53.3 vs linia stabilna
  (`c-port-release`, kod e85009d).
- Baza i zapytania identyczne z `pma_bench.sh` (10M wierszy, deterministyczna);
  wszystko na ext4 wewnątrz WSL (nie /mnt/c). Harness: `bench_linux.sh`.

## Wyniki (mediany z 5, in-memory: `cache_size=-4000000`, `temp_store=MEMORY`)

| przypadek | stock | ultra serial | ultra threads=8 | speedup |
|---|---|---|---|---|
| INT 2-key | 7,97 s | 3,83 s | 3,75 s | **2,1×** |
| INT 3-key | 8,18 s | 3,92 s | 3,84 s | **2,1×** |
| TEXT 1-key | 9,25 s | 4,26 s | 4,14 s | **2,2×** |

Diagnostyka anomalii z pitcha (stock, TEXT): spill przy domyślnym cache
**8,09 s** vs in-memory **9,62 s** — stock nadal jest szybszy, gdy spilluje
na dysk, niż gdy sortuje w RAM. Anomalia reprodukuje się na Linuksie.

md5 parity (pełne wiersze, stock vs ultra serial vs ultra threads=8):
**OK we wszystkich trzech zapytaniach** (INT2, INT3, TEXT).

## Ustalenia

1. **Zysk potwierdzony na Linuksie: 2,1–2,2×** na wszystkich trzech ścieżkach.
   Mniej niż na Windows (2,7–3,4×), ale jednoznaczny i spójny.
2. **Na glibc równoległość prawie nic nie dodaje** (~2%). Powód zmierzony
   markerami `[ultraC]`: serialny sort na glibc jest ~3,5× szybszy niż na
   MSYS2 (TEXT: sort 0,77 s vs 2,81 s), więc fazy sortera to już tylko ~2 s
   z ~4,2 s całości — Amdahl. Cały zysk linuksowy pochodzi z
   **predecode + gather-compaction** (lokalność cache przy iteracji wyjścia),
   czyli z rdzenia pomysłu, nie z wątków.
3. Wniosek dla pitcha: rdzeń patcha broni się na Linuksie **nawet w wersji
   czysto serialnej**; równoległy sort jest istotny głównie na platformach
   z wolnym qsortem (Windows/msvcrt).

## Metodologiczne pułapki (dla powtórzeń)

- Pierwszy bieg tabeli bezpośrednio po budowie bazy (527 MB) miał zawyżone
  mediany (stock TEXT 15,46 s zamiast ~9,3 s) — writeback/pressure po
  INSERT. Mierzyć na osiadłym systemie; bieg nr 2 = oficjalny.
- `PRAGMA threads=8;` wypisuje w CLI wiersz `8` — w porównaniach md5 trzeba
  go wyciszyć (`.output /dev/null`), inaczej parity fałszywie failuje
  (naprawione w `bench_linux.sh`).
- Skrypty `*.sh` muszą mieć LF (`.gitattributes` w korzeniu repo);
  `core.autocrlf=true` wcześniej przepisywał je na CRLF, czego bash w WSL
  nie przyjmuje.

Log biegów: `~/bench/bench_run.log` (odrzucony), `~/bench/bench_run2.log`
(oficjalny) w WSL; katalog roboczy `~/bench` odtwarzalny skryptem.
