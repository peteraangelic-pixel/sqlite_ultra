# bench_orderby — speedtest1-style ORDER BY results

**Status: AKTUALNE (2026-11-04).** Liczby poniżej pochodzą z przebiegu CI, w którym:
`stock` = **prawdziwa amalgamacja SQLite 3.53.3** (`stock_3533/sqlite3.c`, zero zmian ULTRA),
a bramki poprawności porównują **wyniki**, nie czas.

| element | wartość |
|---|---|
| workflow | `.github/workflows/cross_platform_bench.yml` |
| commit | `70a99f9` (branch `arena/019f56b7-sqlite-ultra`) |
| run | GitHub Actions `41827512651` — **4/4 platformy zielone** |
| benchmark | `bench_orderby.c` — odpowiednik `speedtest1.c` testów 142 / 142b / 142c / 142d |
| SQLite | 3.53.3, `-O3`, `bench_orderby` sam wypełnia tabelę (1M wierszy, deterministycznie) |
| konfiguracja | `cache_size=-131072` (128 MB), `temp_store=MEMORY` |
| bramka wartości | `--digest` — FNV-1a po wszystkich kolumnach wszystkich wierszy |
| bramka kolejności | `CHECK` — FNV-1a po wierszach w kolejności kursora; stock vs ultra muszą być równe |

Test **300 (ORDER BY … LIMIT 10) został usunięty** — SQLite obsługuje go efemerycznym
b-tree, nie `VdbeSorter`, więc fast path nigdy się nie włącza, a pojedynczy pomiar
łapał resztki cache po poprzednich dużych sortowaniach. `speedtest1` test 145 pokrywa
ten przypadek poprawnie (ratio 0.99).

---

## Wyniki (prawdziwy upstream 3.53.3 jako baseline)

### macOS Apple Silicon — ARM64 / Apple libc (1M rows)

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a        (INT 1-key) | 0.359 s | 0.228 s | **1.57×** |
| 142b ORDER BY a,b      (INT 2-key) | 0.399 s | 0.250 s | **1.60×** |
| 142c ORDER BY c        (TEXT 1-key) | 0.542 s | 0.290 s | **1.87×** |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.433 s | 0.262 s | **1.65×** |

### Alpine Linux / musl libc — IoT / router (1M rows)

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a        (INT 1-key) | 0.581 s | 0.278 s | **2.09×** |
| 142b ORDER BY a,b      (INT 2-key) | 0.573 s | 0.349 s | **1.64×** |
| 142c ORDER BY c        (TEXT 1-key) | 0.853 s | 0.520 s | **1.64×** |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.552 s | 0.414 s | **1.33×** |

### Windows / MSYS2-MinGW64 — msvcrt (1M rows)

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a        (INT 1-key) | 0.521 s | 0.293 s | **1.78×** |
| 142b ORDER BY a,b      (INT 2-key) | 0.580 s | 0.380 s | **1.53×** |
| 142c ORDER BY c        (TEXT 1-key) | 0.768 s | 0.453 s | **1.70×** |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.556 s | 0.379 s | **1.47×** |

### Linux ARM64 / glibc — QEMU user-mode, 200k rows (emulacja, nie sprzęt)

| test | stock | ultra | speedup |
|---|---|---|---|
| 142  ORDER BY a        (INT 1-key) | 0.686 s | 0.479 s | **1.43×** |
| 142b ORDER BY a,b      (INT 2-key) | 0.764 s | 0.588 s | **1.30×** |
| 142c ORDER BY c        (TEXT 1-key) | 0.903 s | 0.583 s | **1.55×** |
| 142d ORDER BY a,b,rowid (INT 3-key) | 0.768 s | 0.617 s | **1.24×** |

### Podsumowanie

**Zakres: 1.24× – 2.09×, mediana ≈ 1.60×, na czterech platformach, bez regresji
w żadnym z 16 pomiarów.** Bramki `--digest` i `CHECK` przeszły na wszystkich platformach,
czyli wyjście stock i ultra jest identyczne co do wartości i co do kolejności.

---

## Pomiar kontrolny: prawdziwy stock vs "stock" z poprzedniego CI

Wcześniejszy workflow budował "stock" z **tego samego zmodyfikowanego `sqlite3.c`**,
różniącego się tylko `-DULTRA_INT1_GATHER` — a to wyłącza **wyłącznie** równoległy gather.
Predecode i fast sort działały w obu buildach.

Trzy buildy z jednego drzewa, ten sam harness, przeplatane przebiegi (5×),
500 000 wierszy, 2 vCPU (Debian):

| test | stock (prawdziwy) | "stock" ze starego CI | ultra |
|---|---|---|---|
| 142  INT1 | 0.267 s | 0.186 s | 0.139 s |
| 142b INT2 | 0.444 s | 0.428 s | 0.168 s |
| 142c TEXT | 0.389 s | 0.274 s | 0.200 s |
| 142d INT3 | 0.345 s | 0.300 s | 0.183 s |

| relacja | 142 | 142b | 142c | 142d |
|---|---|---|---|---|
| ultra / **prawdziwy stock** | 1.92× | 2.64× | 1.95× | 1.89× |
| ultra / "stock" ze starego CI | 1.34× | 2.55× | 1.37× | 1.64× |
| "stock" CI / prawdziwy stock | **1.44×** | 1.04× | **1.42×** | 1.15× |

Czyli stary baseline był **1.04–1.44× szybszy od prawdziwego stocka**, więc opublikowane
wtedy ilorazy **zaniżały** zysk. To zgadza się z nowymi liczbami CI powyżej, które są
wyższe niż stare na 12 z 16 pozycji.

---

## Historia (zapis, nie do cytowania)

### 2026-07-13, run #21, commit `4532e71` — WYCOFANE

Baseline = `sqlite3.c` bez `-DULTRA_INT1_GATHER` (**nie** upstream). Bramka "md5 parity"
hashowała czas, nie wyniki. Tabela zachowana wyłącznie jako zapis historyczny:

| platforma | 142 | 142b | 142c | 142d |
|---|---|---|---|---|
| macOS ARM64 | 1.18× | 1.66× | 1.60× | 1.43× |
| Alpine/musl | 1.42× | 1.24× | 1.22× | ~1.0× |
| Windows/MSYS2 | 1.41× | 1.40× | 1.13× | 1.27× |
| Linux ARM64/QEMU (200k) | 1.08× | 1.50× | 1.09× | 1.10× |

*(do starej tabeli wchodził też test 300, usunięty później — patrz nota na górze)*

---

## Jak to odtworzyć

```sh
cd Sqlite-Claude-Code
./run_orderby_ab.sh 500000 5      # trzy warianty: prawdziwy stock / bez gather / ultra
```

Workflow robi to samo na czterech platformach i publikuje liczby jako adnotacje
(`::notice::bench_orderby <platforma> …`), bo logi zadań są serwowane z magazynu
blob, który nie zawsze jest osiągalny.
