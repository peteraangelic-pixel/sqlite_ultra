# Audyt warsztatu benchmarkowego — 5 usterek, naprawa i pomiar kontrolny

**Data:** 2026-11-04
**Zakres:** `bench_harness.c`, `bench_orderby.c`, `.github/workflows/cross_platform_bench.yml`,
`Sqlite-Claude-Code/stock_3533/`
**Punkt wyjścia:** niezależny audyt z `codex/locality-lab-20261104`
(`research/locality-lab-2026-11-04/audits/ctrader-2026-11-04/REVIEW.txt`) opisał trzy usterki
w commicie `b875f02`. Potwierdziłem wszystkie trzy na kodzie, znalazłem dwie dalsze,
naprawiłem i wykonałem pomiar kontrolny, który pokazuje **skalę błędu w opublikowanych liczbach**.

Ten dokument jest napisany tak, żeby dało się go pokazać recenzentowi SQLite. Nie ukrywa niczego.

---

## 1. Pięć usterek

### A. "stock" w CI nie był stockiem

`cross_platform_bench.yml` budował **dwa razy ten sam, zmodyfikowany `sqlite3.c`**.
Jedyna różnica to `-DULTRA_INT1_GATHER`. A ten `#ifdef` (linie 108542–108578, 108605–108680
w `sqlite3.c`) obejmuje **wyłącznie fazę gather-copy**. Predecode i fast sort (`nElem>=2000`,
linia 108742) działają w obu buildach.

Zmierzone bezpośrednio: build bez `ULTRA_INT1_GATHER` nadal emituje znaczniki
`[ultraC] int1 n=... decode=... sort=... relink=...`.

**Skutek:** porównanie w CI to *gather vs relink*, a nie *patch vs upstream*.

### B. Bramka "md5 parity" hashowała CZAS, nie wyniki

`bench_harness.c` pisał czas na `stdout`, a wartości wyników na `stderr`.
Workflow robił `... 2>/dev/null | md5` — czyli odrzucał wyniki i hashował czas.

Dowód: `md5("0.000\n") = fe6d69cd30fbdce7fbf67afbb4ba55b4`. Dla szybkich zapytań oba czasy
zaokrąglają się do `0.000`, więc bramka przechodziła **w próżni**. To nie kolizja MD5 —
to zły strumień wejściowy. Zamiana MD5 na SHA-256 niczego by nie naprawiła.

**Skutek:** międzyplatformowe twierdzenie "md5 parity: OK" w CI nie było żadnym dowodem.

> **Ważne zawężenie:** `run_tests.sh` i `stress_gather.sh` hashują **prawdziwe pliki wyjściowe**
> zapytań (`md5sum < "$TMP/o.out"`) i porównują z osobnym, prawdziwym `sqlite3` stock.
> Te bramki są poprawne i pozostają w mocy. Zepsuta była **tylko** bramka w workflow CI.

### C. `bench_orderby.c` zwracał 0 mimo błędu SQL

`run_test()` zwracał `void`; błąd `sqlite3_prepare_v2` kończył tylko tę funkcję,
`main()` kontynuował i zwracał 0. Pętla `step` nie sprawdzała końcowego `SQLITE_DONE`.
Zły SQL → komunikat na `stderr`, reszta testów wykonana, exit 0.

To klasyczny "zielony test, który nic nie testuje".

### D. `bench_orderby.c` w ogóle nie weryfikował KOLEJNOŚCI (znalezione przeze mnie)

Wszystkie cztery testy miały postać:

```sql
SELECT count(*) FROM (SELECT a,b,c FROM z1 ORDER BY a)
```

`count(*)` jest **niewrażliwy na kolejność**. Patch, który posortowałby wiersze źle,
dostałby dokładnie ten sam wynik i ten sam czas.

Czyli: benchmark mierzył czas sortowania, ale **nie sprawdzał, czy wynik jest posortowany**.
Przy patchu, którego cała treścią jest zmiana kolejności, to jest luka fundamentalna.

### E. Budowa bazy 2M wierszy tworzyła PUSTĄ tabelę (znalezione przeze mnie)

Workflow wołał:

```
./sqlite3_stock bench.db "PRAGMA..." "CREATE TABLE ...; INSERT ... FROM c;" "SELECT count(*) FROM t;"
```

`bench_harness.c` przekazywał argument 3 do `sqlite3_prepare_v2`, a **`sqlite3_prepare_v2`
kompiluje tylko pierwsze polecenie** i po cichu porzuca resztę. Wykonywał się sam
`CREATE TABLE`. `INSERT` (i `SELECT`) nigdy.

Argument 4 był ignorowany całkowicie. Weryfikacja: po "zbudowaniu bazy" `count(*)` = 0.

**Skutek:** sekcja "Benchmark harness (3 runs)" w CI mierzyła zapytania na pustej tabeli.
Liczby z niej (gdyby ktoś je cytował) są bezwartościowe. Liczby z `bench_orderby`
są **niezależne** od tego błędu, bo `bench_orderby` sam wypełnia tabelę.

---

## 2. Co zostało naprawione

| # | Naprawa | Plik |
|---|---|---|
| A | `stock` budowany z **prawdziwej amalgamacji 3.53.3** (`stock_3533/sqlite3.c`, 0 wystąpień `ULTRA`, przywrócona z `c-port-release`) | workflow, `stock_3533/` |
| B | nowy tryb `--digest`: `stdout` = **wyłącznie** `DIGEST <hex16> ROWS <n> COLS <k>`, liczony po **wartościach wszystkich kolumn wszystkich wierszy**; czas idzie na `stderr` | `bench_harness.c` |
| B | bramka CI porównuje `--digest` stock vs ultra; pusty odcisk = twardy błąd | workflow |
| C | `run_timed()`/`run_check()` zwracają kod błędu; `main()` sumuje błędy i zwraca ≠ 0; sprawdzany końcowy `SQLITE_DONE` | `bench_orderby.c` |
| D | nowy przebieg `CHECK <label> <hex> <rows>`: pobiera wszystkie wiersze i liczy FNV-1a **w kolejności kursora**; CI robi `diff` między stock i ultra | `bench_orderby.c`, workflow |
| E | nowy tryb `--exec` (przez `sqlite3_exec`, wykonuje cały skrypt); CI buduje bazę przez `--exec` i **asyrtuje `count(*)`** równy oczekiwanej liczbie wierszy | `bench_harness.c`, workflow |
| — | błąd `PRAGMA` jest teraz fatalny (wcześniej tylko komunikat) | `bench_harness.c` |

Dodatkowo przywrócono pojedynczą wartość na `stderr` (`result: N`) w trybie czasu,
bo krok budowy bazy asyrtuje **wartość**, a nie tylko czas.

### Weryfikacja lokalna (Debian, x86-64, 2 vCPU)

```
DB build:  ./sqlite3_stock --exec bench.db "PRAGMA..." "<skrypt>"   -> 0.204 s
           count(*) = 300000  ->  DB GATE OK

digest:    INT2  stock DIGEST e4017bb9ee4f1084 ROWS 300000 COLS 4
           INT2  ultra DIGEST e4017bb9ee4f1084 ROWS 300000 COLS 4   -> OK
           TEXT  stock DIGEST 243e024ec5c6f5d2 ROWS 300000 COLS 4
           TEXT  ultra DIGEST 243e024ec5c6f5d2 ROWS 300000 COLS 4   -> OK

kolejnosc: 4 linie CHECK identyczne stock vs ultra (200k)          -> ORDER PARITY OK
bledy:     zly SQL -> exit 1;  zly PRAGMA -> exit 1
```

To jest pierwszy raz, kiedy "wynik jest identyczny" zostało faktycznie sprawdzone
przez bramkę, która porównuje **wynik**, a nie czas.

---

## 3. Pomiar kontrolny: ile było błędu w opublikowanych liczbach

Trzy buildy z **jednego** drzewa, ten sam harness, ta sama maszyna, przebiegi przeplatane
(5×), 500 000 wierszy, `-O3`, `temp_store=MEMORY`, `cache_size=-131072`:

| test | stock (prawdziwy 3.53.3) | "stock" z CI (= bez gather) | ultra (gather) |
|---|---|---|---|
| 142  INT1 | 0.267 s | 0.186 s | **0.139 s** |
| 142b INT2 | 0.444 s | 0.428 s | **0.168 s** |
| 142c TEXT | 0.389 s | 0.274 s | **0.200 s** |
| 142d INT3 | 0.345 s | 0.300 s | **0.183 s** |

Ilorazy:

| test | ultra / **stock** (prawda) | ultra / "stock" z CI | "stock" z CI / stock |
|---|---|---|---|
| 142  INT1 | **1.92×** | 1.34× | **1.44×** |
| 142b INT2 | **2.64×** | 2.55× | 1.04× |
| 142c TEXT | **1.95×** | 1.37× | **1.42×** |
| 142d INT3 | **1.89×** | 1.64× | 1.15× |

### Interpretacja

1. **Bramka była źle zbudowana, ale nie w stronę, którą można by zarzucić "zawyżaniem".**
   Baseline CI (bez gather) był **1.04–1.44× szybszy od prawdziwego stocka**, więc
   opublikowane ilorazy **zaniżały** realny zysk.
2. Realny zysk na tej maszynie to **1.9–2.6×**, a nie 1.1–1.7×, jak podano w
   `BENCH_ORDERBY_RESULTS.md`.
3. Różnica między platformami w tamtych wynikach (macOS 1.66×, ARM64 1.02×) jest
   prawdopodobnie w dużej mierze różnicą **kosztu relinku**, nie różnicą zysku z patcha.
   To wymaga ponownego przebiegu CI z prawdziwym stockiem — **nie jest to jeszcze zmierzone**.
4. Wniosek dla pitcha: liczby w `BENCH_ORDERBY_RESULTS.md` są **wycofane** jako
   "patch vs upstream". Nowe liczby pojawią się dopiero po przebiegu CI z tym workflow.

---

## 4. Czego ta naprawa NIE dowodzi

- Nie dowodzi, że patch jest wolny od regresji na innych platformach — dotychczasowe
  przebiegi CI mierzyły coś innego, niż sądzono. Potrzebny **nowy przebieg**.
- Nie zmienia statusu walidacji funkcjonalnej: `fuzzcheck` x4, `threadtest3`, TSan, ASan/UBSan,
  `all.test` (~4.52 M testów, symetryczny baseline) były robione **osobno** i pozostają w mocy.
- `speedtest1` neutrality (77.10 vs 77.18 s) też była mierzona osobno i pozostaje w mocy.
- Nie unieważnia lokalnych bramek `run_tests.sh` / `stress_gather.sh` (patrz §1B).

---

## 4b. Przebieg CI po naprawie (run 41827512651, commit 70a99f9)

Wszystkie 4 platformy zielone, obie bramki przeszły. Baseline = **prawdziwa
amalgamacja 3.53.3**:

| platforma | 142 | 142b | 142c | 142d |
|---|---|---|---|---|
| macOS Apple Silicon, 1M | 1.57× | 1.60× | 1.87× | 1.65× |
| Alpine / musl, 1M | 2.09× | 1.64× | 1.64× | 1.33× |
| Windows / MSYS2, 1M | 1.78× | 1.53× | 1.70× | 1.47× |
| Linux ARM64 / QEMU, 200k | 1.43× | 1.30× | 1.55× | 1.24× |

**Zakres 1.24–2.09×, mediana ≈ 1.60×, żadnej regresji w 16 pomiarach.**
Poprzednie, wycofane liczby (1.02–1.66×) były policzone względem builda bez gather.

### Dwie usterki w samym CI, znalezione przy tej naprawie

- **Windows: fałszywy ORDER PARITY FAIL.** Bramka używała `diff -u`, a `diffutils`
  nie jest instalowany przez `msys2/setup-msys2` (tylko `bash coreutils`) → `diff`
  kończył się kodem 127, więc identyczne sumy kontrolne raportowano jako rozbieżność.
  Zamienione na czyste POSIX-owe porównanie napisów.
- **ARM64: exit 100 z `apt-get`** zanim cokolwiek się zbudowało — środowiskowe.
  `runs-on` przypięty do `ubuntu-24.04` (etykieta `ubuntu-latest` migruje do Ubuntu 26),
  plus retry i `apt-cache policy` w logu.

### Ograniczenie obserwowalności

Logi zadań Actions są serwowane z `blob.core.windows.net`, do którego część środowisk
nie ma dostępu — awaria kroku była przez to nierozpoznawalna. Dlatego CI publikuje teraz
liczby i przyczyny awarii jako **adnotacje** (`::notice::` / `::error::`), czytelne przez API.

---

## 5. Lista kontrolna przed publikacją na forum SQLite

- [x] CI zielone na 4 platformach z **prawdziwym** `stock_3533` — nowe liczby w §4b.
- [x] Uzupełnić `BENCH_ORDERBY_RESULTS.md` nowymi liczbami.
- [x] W `UPSTREAM_PITCH.md` zamienić "md5 over full result sets" na `--digest` + `CHECK`.
- [x] `RESULTS_SUMMARY.md` / `PLATFORM_BENCH_REPORT.md`: oznaczyć stare twierdzenia jako
      "vs non-gather build, wycofane".
- [ ] Usunąć deweloperskie `ULTRA_TIMING` / `ULTRA_SORT_THREADS` / `ULTRA_SORT_MIN`
      albo zadeklarować wprost, że nie idą do upstreamu.
- [ ] Nie twierdzić "2.1× end-to-end" bez podania konfiguracji (`temp_store`, `threads`,
      liczba wierszy, platforma).

---

## 6. Odtworzenie pomiaru z §3

```sh
cd Sqlite-Claude-Code
# trzy buildy z jednego drzewa
gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_TEMP_STORE=2 -I. \
    stock_3533/sqlite3.c bench_orderby.c -o ob_stock -lpthread -lm
gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_TEMP_STORE=2 -I. \
    sqlite3.c bench_orderby.c -o ob_nogather -lpthread -lm
gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_TEMP_STORE=2 -DULTRA_INT1_GATHER -I. \
    sqlite3.c bench_orderby.c -o ob_ultra -lpthread -lm

for i in 1 2 3 4 5; do
  for e in ob_stock ob_nogather ob_ultra; do
    printf '%-12s ' "$e"; taskset -c 0 ./$e 500000 2>/dev/null | grep '^RESULT' | awk '{printf "%s=%s ",$2,$NF}'; echo
  done
done
```
