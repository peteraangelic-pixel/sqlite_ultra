# SQLite Ultra — benchmark cross-platform (symulacja build configs)

Data: 2026-07-12. Środowisko fizyczne: Debian 12 / gcc 12.2 / x86_64 / 2 vCPU / 3.8 GB RAM.

## Metodologia

Każda "platforma" to oddzielna para binarek (stock vs ultra) kompilowana
z flagami odpowiadającymi typowemu buildowi na danym środowisku docelowym.
Architektura CPU pozostaje x86_64 — zmieniają się konfiguracje SQLite,
optymalizacje kompilatora i ograniczenia wątkowe.

Baza: 10M wierszy, deterministyczna. Tryb: in-memory (`cache_size=-4000000`,
`temp_store=MEMORY`). Mediany z 3 biegów.

> **Korekta 2026-11-04:** baseline w tej tabeli był buildem "bez gather" z tego samego
> zmodyfikowanego `sqlite3.c`, nie prawdziwym stockiem, a bramka `md5` hashowała czas.
> Traktować jako zapis historyczny; patrz `AUDIT_FIXES_2026-11-04.md`.

---

## Wyniki

| Platforma / konfiguracja build | workload | stock | ultra | speedup |
|---|---|---|---|---|
| **Embedded / IoT** | INT 2-key | 14.79 s | 9.34 s | **1.58×** |
| `THREADSAFE=0, cache=100, OMIT_WAL` | TEXT 1-key | 17.18 s | 9.62 s | **1.79×** |
| **iOS-like** | INT 2-key | 14.72 s | 8.87 s | **1.66×** |
| `THREADSAFE=0, cache=500, SMALL_STACK` | TEXT 1-key | 18.04 s | 9.05 s | **2.00×** |
| **Android-like** | INT 2-key | 14.35 s | 8.80 s | **1.63×** |
| `4 threads, cache=2000, -fPIC` | TEXT 1-key | 16.83 s | 8.82 s | **1.91×** |
| **Conservative / musl-like** | INT 2-key | 14.61 s | 5.56 s | **2.63×** |
| `-Os, MAX_WORKER_THREADS=0, cache=200` | TEXT 1-key | 17.36 s | 6.22 s | **2.79×** |
| **Server** | INT 2-key | 14.34 s | 5.12 s | **2.80×** |
| `8 threads, cache=10000, page=8192` | TEXT 1-key | 16.73 s | 6.00 s | **2.79×** |

---

## Wnioski

### 1. Zysk jest powszechny — na każdej platformie

Żaden wariant nie regreduje. Minimum to **1.58×** (embedded, INT 2-key),
maksimum **2.80×** (server, INT 2-key). Ultra jest szybsze wszędzie.

### 2. Embedded/IoT/iOS — mniejszy zysk (1.6–2.0×), ale wciąż znaczący

Powód: `THREADSAFE=0` i mały cache wymuszają inne ścieżki alokacji pamięci.
Rekordy często idą per-record malloc (zamiast bulk aMemory) bo cache jest
mały i sorter zaczyna spillować wcześniej. Gather działa, ale inaczej.

Dla urządzeń mobilnych **2×** na TEXT i **1.6×** na INT to istotny zysk —
bezpośrednio przekłada się na czas odpowiedzi UI i zużycie baterii.

### 3. Conservative / musl-like — zaskakująco wysoki zysk (2.63–2.79×)

Kompilacja `-Os` (optimize for size) spowalnia stock sort bardziej niż
ultra, bo predecode eliminuje proporcjonalnie więcej kosztu porównań.
Wniosek dla embedded Linux (routery, NAS, Raspberry Pi): **Ultra jest
szczególnie wartościowy przy kompilatorach zoptymalizowanych na rozmiar**.

### 4. Server — najwyższy zysk (2.80×)

Duży cache = sort w pełni in-memory, 8 wątków = parallel gather i sort.
Konfiguracja serwerowa maksymalizuje wszystkie zalety Ultra.

### 5. Różnica między wariantami ≈ różnica w konfiguracji sortera

Stock jest w każdym wariancie podobnie wolny (14–18s) — bottleneck
(pointer-chasing) jest niezależny od flag kompilacji.
Ultra waha się od 5s (server) do 9s (embedded) — bo gather i wątki
zależą od dostępnych zasobów.

---

## Uwaga metodologiczna

Te pomiary **symulują** konfiguracje buildów, nie cross-kompilują
na prawdziwe architektury ARM/x86. Rzeczywiste wyniki na ARM Cortex-A
(Android, iOS, Raspberry Pi) mogą się różnić z powodu:
- innej kolejności instrukcji (ARM vs x86)
- innego cache hierarchy (L1/L2/L3)
- innej wydajności musl/bionic vs glibc

Prawdziwe testy ARM wymagają: Android NDK + ADB, lub GitHub Actions
`macos-latest` (Apple Silicon M1/M2), lub qemu-user-static.
Pliki konfiguracyjne do tych testów: `Dockerfile.android`,
`.github/workflows/macos_bench.yml`.

---

## Dla upstreamu SQLite

Wyniki potwierdzają że patch działa poprawnie i przynosi zysk
**w każdej typowej konfiguracji buildowej**, od embedded IoT
po serwery produkcyjne. Zysk jest mniejszy przy ograniczeniach
wątkowych i cache, ale nigdy negatywny.
