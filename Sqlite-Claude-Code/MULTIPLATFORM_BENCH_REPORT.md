# Benchmark wieloplatformowy — 3 libc × 3 architektury

Data: 2026-07-12. Rozszerzenie sanity checku linuksowego (WSL2/glibc) o musl,
bionic, natywny ARM64 i Apple Silicon. Cel: rozdzielić oś „biblioteka
standardowa" od osi „architektura CPU" i sprawdzić hipotezę, że na
urządzeniach mobilnych/wbudowanych zysk przekroczy 3×.

## Metodologia

- Harness: `bench_linux.sh` (przenośny: env `CC`/`LIBS`, fallback timera bez
  GNU `date %N`, `md5sum`/`md5 -q`); stock 3.53.3 vendorowany w
  `stock_3533/sqlite3.c`, ultra = `sqlite3.c` z tej gałęzi; identyczne flagi
  `-O3` dla obu binarek; ta sama deterministyczna baza 10M wierszy.
- **Dyscyplina „osiadłego" pomiaru**: bieg 1 buduje bazę i rozgrzewa system
  (writeback po INSERT 527 MB zawyżał stock na WSL2 nawet o 67%), bieg 2 =
  oficjalny. Lokalnie: wolumen Dockera; w CI: dwa wywołania w jednym jobie.
- Środowiska:
  - glibc/x86_64 — WSL2 Ubuntu 24.04, gcc 13.3, Ryzen 9 5950X (mediany z 5)
  - musl/x86_64 — `Dockerfile.alpine`, ten sam Ryzen (mediany z 3)
  - bionic/x86_64 — `Dockerfile.android` (Termux, clang, uid 1000), ten sam
    Ryzen (mediany z 3)
  - ARM64/glibc — GH Actions `ubuntu-24.04-arm`, **natywny** Neoverse-N2,
    2 vCPU, L3 128 MB (mediany z 3; threads=2 = nproc)
  - Apple Silicon/Apple libc — GH Actions `macos-latest`, clang, 3 rdzenie
    (mediany z 3; threads=3 = hw.ncpu)
- QEMU odrzucony świadomie: emulacja zawyża koszt instrukcji przy
  niezmienionym koszcie dostępów do pamięci, więc systematycznie ZANIŻA
  proporcję stock/ultra, której sedno to właśnie pamięć.

## Wyniki (speedup ultra serial vs stock; oficjalne biegi „na osiadło")

| workload | glibc/Ryzen | musl/Ryzen | bionic/Ryzen | **ARM64 Neoverse** | Apple Silicon |
|---|---|---|---|---|---|
| INT 2-key | 2,1× (7,97→3,83 s) | 2,0× (8,01→4,02 s) | 1,9× (9,56→4,93 s) | **3,6×** (12,17→3,42 s) | 2,7× (13,97→5,15 s) |
| INT 3-key | 2,1× (8,18→3,92 s) | 2,0× (7,99→3,93 s) | 1,7× (9,04→5,19 s) | **3,5×** (12,30→3,52 s) | 2,5× (12,96→5,24 s) |
| TEXT 1-key | 2,2× (9,25→4,26 s) | 2,0× (9,68→4,77 s) | 1,9× (11,53→5,93 s) | **3,4×** (12,39→3,61 s) | 2,2× (16,29→7,49 s) |

md5 parity (pełne wyniki, serial i z wątkami): **OK we wszystkich 5
środowiskach** — 15/15 porównań.

Anomalia „stock szybszy przy spillu na dysk niż w RAM" (TEXT, stock):

| środowisko | spill | in-memory | anomalia |
|---|---|---|---|
| glibc/Ryzen | 8,09 s | 9,62 s | jest (1,19×) |
| musl/Ryzen | 9,20 s | 9,92 s | słaba (1,08×) |
| bionic/Ryzen | 10,20 s | 11,54 s | słaba (1,13×) |
| **ARM64 Neoverse** | **6,86 s** | **13,16 s** | **drastyczna (1,92×)** |
| Apple Silicon | 14,35 s | 11,43 s | brak (in-memory szybszy) |

## Ustalenia

1. **To architektura, nie libc.** Trzy biblioteki standardowe na tym samym
   Ryzenie dają zbliżone proporcje (1,7–2,2×). Hipoteza „lekka libc → >3×"
   upadła; potwierdziła się mocniejsza: **zysk skaluje się z kosztem losowych
   dostępów do pamięci**. Na ARM (Neoverse-N2) speedup rośnie do **3,4–3,6×**.
2. **Na ARM stock in-memory jest patologicznie wolny**: spill na dysk bywa
   ~2× szybszy niż sort w RAM. Na platformie, gdzie SQLite jest
   najpowszechniejszy, wada, którą naprawia patch, jest największa.
3. Wątki: pomagają wyraźnie tylko na Windows/msvcrt (wolny qsort) i lekko na
   Apple/TEXT; na glibc/musl/bionic/ARM rdzeń zysku jest **serialny**
   (predecode + gather).
4. Uwagi o wiarygodności: runnery GH to współdzielone maszyny — czasy
   absolutne na macOS wahały się między sesjami prawie 2× (proporcje były
   stabilniejsze: 2,2–2,9× w dwóch sesjach); ARM był powtarzalny. Liczby
   bionic pochodzą z x86_64 (izolacja osi libc) — realny telefon to Termux
   na urządzeniu (skrypt działa tam bez zmian).

## Reprodukcja

- lokalnie: `docker build -f Dockerfile.alpine -t bench-musl . && docker run --rm bench-musl`
  (analogicznie `Dockerfile.android`; bieg oficjalny = drugi, z wolumenem na `_bench_linux`)
- CI: workflowy `arm_bench.yml` / `macos_bench.yml` (push na `c-port-3533-port`
  lub `workflow_dispatch`); wyniki w job summary i artefaktach
- pułapki: bit `+x` w indeksie gita (Windows!), `set -o pipefail` przy `| tee`,
  `PRAGMA threads=N;` wypisuje wartość (wyciszać w porównaniach md5),
  wolumen Dockera montuje się jako root (chown na uid 1000 przed użyciem)
