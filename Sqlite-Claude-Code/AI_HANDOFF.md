# AI_HANDOFF.md — przewodnik dla przyszłych modeli/agentów kontynuujących SQLite Ultra

Cel tego pliku: dowolny model (Opus/Sonnet/Codex/inny), w świeżej sesji, po przeczytaniu
tego pliku wie, czym jest projekt, co jest zwalidowane, czego nie wolno ruszać i jak
bezpiecznie kontynuować. Czytaj razem z: `VALIDATION_STATUS.md` (co i jak zostało
przetestowane), `C_PORT_DESIGN.md` (plan portu C), `PMA_SPILL_ACCELERATION_DESIGN.md`
(ścieżka spill), `official_testsuite_HOWTO.md` (oficjalne testy TCL na MSYS2).

## 0. Aktualny kierunek główny (Current primary direction, stan 2026-07-05)

- **Kierunek bieżący = czysty C-port na SQLite 3.53.3** (bez Rusta; `gcc sqlite3.c
  shell.c`, zero nowych zależności) z myślą o upstreamie — patrz `C_PORT_DESIGN.md`,
  `PORT_3533_REPORT.md`, `UPSTREAM_PITCH.md` (DRAFT).
- **Gałąź stabilna:** `c-port-3533-port` — od 2026-07-05 (decyzja użytkownika)
  AWANSOWANA fast-forwardem do pełnego stanu parsort (INT1/2/3 + TEXT1 +
  równoległy sort/gather; commit e85009d, tagi `c-port-parsort-v1-stable`
  i `c-port-parsort-v1-validated`). TEXT 2,7×, INT2 3,4×. Komplet walidacji:
  veryquick ×2 (fail-listy == stock), stressy, tortura remisów, pełny `all.test`
  UKOŃCZONY 2026-07-05 — 4,29 mln testów, 30 porażek wyłącznie znane rodziny
  środowiskowe (migawka w `VALIDATION_STATUS.md`). Poprzedni konserwatywny stan
  INT-only pozostaje dostępny pod tagiem `c-port-3533-int123-v0`.
- **Wątek Rust/text-fastpath ZAMROŻONY** (decyzja użytkownika 2026-07-05):
  gałęzie `correctness-predecode` i `text-fastpath` (tag `text-fastpath-v0`,
  `lib.rs`) = historyczny proof-of-concept i punkt odniesienia w benchmarkach;
  bez dalszego rozwoju i bez merge'u; planowany kiedyś pełny all.test na
  buildzie TEXT (Rust) jest bezprzedmiotowy.
- Sekcja 1 niżej opisuje projekt od strony historycznej (start na 3.51.1 + Rust);
  czytaj ją jako tło, nie jako pierwsze wrażenie o bieżącym stanie.

## 1. Czym jest projekt

Fork amalgamacji SQLite 3.51.1 przyspieszający `ORDER BY` przez podmianę sortowania
w `vdbeSorterSort()` (sqlite3.c, sekcja vdbesort): predecode kluczy + równoległy sort
(biblioteka Rust/Rayon, `lib.rs`) + **gather-compaction** (fizyczna kompakcja
posortowanych rekordów do ciągłego bufora — to główne źródło zysku: iteracja wyników
przestaje skakać po losowej pamięci). Wszystko z twardym fallbackiem do stockowego
kodu. Cel nadrzędny: **poprawność bajt-w-bajt ze stockiem**, szybkość jest wtórna.

Kierunek strategiczny (decyzja użytkownika, 2026-07-03): **port zalet do czystego C**
(bez Rust) z myślą o adopcji/upstreamie SQLite — patrz `C_PORT_DESIGN.md`. Wersja
Rust pozostaje jako proof-of-concept i punkt odniesienia w benchmarkach.

## 2. Mapa gałęzi i tagów

| Gałąź/tag | Co zawiera | Status |
|---|---|---|
| `master` | baza projektu | historyczna |
| `correctness-predecode` | INTEGER gather/predecode | zwalidowana pełnym `all.test` (~4,69 mln podtestów, 0 regresji) |
| `text-fastpath` | + TEXT BINARY 1-key fast path | walidacja celowana (22 pliki/2864 podtesty + edge-case'y); **wątek ZAMROŻONY 2026-07-05** — all.test na buildzie TEXT bezprzedmiotowy |
| `c-port` | czysty C na 3.51.1, INT 1/2/3-key predecode+gather (fazy 2–3) | tag `c-port-int123-v0` |
| `c-port-3533-port` | **GŁÓWNY STABILNY KIERUNEK**: C-port na SQLite 3.53.3; od 2026-07-05 = pełny stan parsort (INT1/2/3 + TEXT1 + równoległy sort/gather, commit e85009d) | tagi `c-port-parsort-v1-stable`/`c-port-parsort-v1-validated`; komplet walidacji z pełnym all.test 4,29 mln testów (patrz §0); konserwatywny stan INT-only: tag `c-port-3533-int123-v0` (veryquick ~306k **0 regresji vs stock**, `PORT_3533_REPORT.md`) |
| `c-port-text1` | + TEXT 1-key BINARY w czystym C (faza 4) | tag `c-port-text1-v0`; poprawność domknięta (36/36 md5, subset 0 błędów), speedup solo 1,37–1,45×; **od 2026-07-05 wchodzi w skład linii stabilnej** (przez awans parsort) |
| `c-port-parsort-proto` | + faza 5: równoległy sort keyed-array + gather (wątki SQLite, polityka A+B: PRAGMA threads / env dev-only) | tagi `c-port-parsort-v0/v1/v1-validated/v1-stable`; TEXT 2,7× (2,33 s — szybciej niż Rust), INT2 3,4×; ciężka walidacja czysta + pełny all.test 4,29 mln (szczegóły `PARSORT_PROTO_REPORT.md`); **AWANSOWANA 2026-07-05 do `c-port-3533-port`** (fast-forward, ten sam commit e85009d) |
| `c-port-pma-timing` | + instrumentacja ULTRA_TIMING dla faz ścieżki PMA (chunkSort/chunkWrite/finalFlush/setupMerge/iter) + rozbicie iter (`pmaiter`: nextEst/cmpEst, próbkowanie ×64) + `pma_bench.sh` | pomiar zakończony 2026-07-04: **strategia A = NO-GO** (chunkSort 14%/21%, sufit ~1,1×); **C1 = NO-GO/odłożona** (czyste xCompare to 26–28% total, realistycznie ~1,15×); przyjęta strategia B-dokumentacyjna — wątek spillu ZAMKNIĘTY; szczegóły i anomalia threads=8 (niepubliczna) w `PMA_TIMING_REPORT.md` |
| tag `text-fastpath-v0` | zamrożony zwalidowany stan TEXT (Rust) | punkt odniesienia |
| tag `gather-stress-clean` | stan po przejściu stress heavy | punkt odniesienia |

**Uwaga (2026-07-04):** od gałęzi `c-port-*` na 3.53.3 biblioteka Rust (`lib.rs`,
`Cargo.toml`, `target/`) NIE jest potrzebna do builda — czysty C, `gcc sqlite3.c shell.c`.
Rust pozostaje tylko jako proof-of-concept na starych gałęziach (correctness-predecode,
text-fastpath). **Odkrycie metodologiczne:** veryquick z aktywnym `date4.test` na tej
maszynie NIE dochodzi do końca — budżet 1000 błędów przerywa bieg w środku date4
(wykonuje ~59k z ~306k testów). Przed veryquick neutralizować date4 (ULTRA-ENV-SKIP),
jak w metodologii all.test.

**Wątek Rust (`correctness-predecode`, `text-fastpath`) jest ZAMROŻONY decyzją
użytkownika (2026-07-05):** żadnego dalszego rozwoju, żadnego merge'u (dawny plan
merge `text-fastpath` → `correctness-predecode` nieaktualny), pełny all.test na
buildzie TEXT bezprzedmiotowy. Gałęzie i tag `text-fastpath-v0` zostają w repo jako
proof-of-concept i punkt odniesienia w benchmarkach. Odmrożenie tylko jawną decyzją
użytkownika.

## 3. Architektura (gdzie co jest)

- Hak: `vdbeSorterSort()` w `sqlite3.c` (~106613). Guard: `bStable==0 && bUsePMA==0
  && nElem>=2000 && (typeMask==INTEGER z 1–3 kluczami || typeMask==TEXT z 1 kluczem)`.
  `typeMask` to STOCKOWA infrastruktura (`SORTER_TYPE_*`, ustawiana w `vdbeSorterInit`,
  zerowana per-rekord w `sqlite3VdbeSorterWrite`).
- Rust (`lib.rs`): `ultra_sort_multi_integers` (1–3 klucze INT, sort NIEstabilny —
  równoważność semantyczna), `ultra_sort_text` (1 klucz TEXT BINARY, prefiks u128,
  sort STABILNY po `reverse()` — bajt-w-bajt ze stockiem), `ultra_gather_sorted`
  (kompakcja + relink `pNext`), `ultra_sort_addr` (adresy przed per-rekord `free`).
- Inwarianty ABI zakotwiczone static assertami w sqlite3.c: `sizeof(SorterRecord)==16`,
  `offsetof(u.pNext)==8`, dane od offsetu 16 (SRVAL).
- Instrumentacja: env `ULTRA_TIMING=1` → stderr `[ultra] ...` (Rust) i `[ultraC] ...` (C).
  Tymczasowa — nie opieraj na niej logiki, tylko diagnostykę/klasyfikację ścieżki.

## 4. Zakres obsługiwany vs fallback (stan text-fastpath-v0)

Fast path: INTEGER 1–3 klucze (ASC/DESC per klucz) oraz TEXT BINARY 1 klucz (ASC/DESC),
tylko sort w pamięci (bez spillu), ≥2000 rekordów.
Fallback (poprawny, stockowy): NULL/BLOB/REAL/mixed na pierwszym polu, NOCASE/RTRIM/
custom collation, multi-key TEXT, BIGNULL na kluczu 1, spill do PMA, CREATE INDEX
(bStable), <2000 wierszy, NOMEM w dowolnym punkcie.
`ORDER BY + LIMIT` w ogóle nie używa VdbeSorter (efemeryczny b-tree) — nie testuj
sortera LIMIT-em.

## 5. Twarde zasady

NIGDY:
- nie modyfikuj `sqlite3.c`/`lib.rs` bez zaakceptowanego planu lub reprodukowalnego buga;
- nie nadpisuj stockowych artefaktów porównawczych (`sqlite3.exe`, `testfixture.exe`) —
  buduj pod NOWĄ nazwą (`sqlite3_ultra_<cecha>.exe`);
- nie przywracaj AVX2 RecordUnpack (OOB read, segfault na NULL/mixed — patrz pamięć
  projektu) ani komparatora-callbacka Rust→SQLite (wolny, porzucony);
- nie odmrażaj wątku Rust/text-fastpath (ZAMROŻONY 2026-07-05) i niczego z niego
  nie scalaj bez jawnej decyzji użytkownika;
- nie rozszerzaj fast path (NOCASE/BLOB/multi-key) inaczej niż na OSOBNEJ gałęzi —
  reguła użytkownika;
- nie uznawaj FAIL-a oficjalnego testu za regresję ULTRA, dopóki nie porównasz ze
  stockiem NA TEJ SAMEJ maszynie (date4/crash8/vtabH itd. padają też na stocku);
- nie benchmarkuj równolegle z all.test/stressami (zafałszowanie czasów);
- nie commituj logów, baz `.db`, archiwów, `target/`;
- nie pushuj i nie merguj bez zgody użytkownika.

ZAWSZE:
- `git status` + `git log --oneline -5` na starcie sesji; większa zmiana = nowa gałąź;
- po KAŻDEJ zmianie sortera: `./run_tests.sh --exe <nowy.exe>` (22 przypadki md5 vs
  stock), potem `./stress_gather.sh --quick`;
- przy remisach bez pełnego tie-breaka: weryfikacja SEMANTYCZNA, nie samo md5
  (chyba że ścieżka jest stabilna bajt-w-bajt jak TEXT);
- klasyfikuj ścieżkę przez `ULTRA_TIMING=1` (gather/relink/fallback) — test „przeszedł",
  ale poszedł złą ścieżką, to też FAIL metodyczny;
- po kamieniu milowym: zaktualizuj `VALIDATION_STATUS.md` i pamięć projektu;
- odpowiadaj użytkownikowi po polsku; identyfikatory kodu w oryginale.

## 6. Znane pułapki środowiska (MSYS2/Windows)

- Ścieżki ze SPACJAMI łamią testy spawnujące procesy potomne — pracuj z
  `.../Sqlite-Claude-Code` (bez spacji), suite z `~/sqlite_testsuite/...`.
- NIE owijaj `testfixture` w `timeout` — fałszywe "unable to open database file".
- Własnych plików `*.test` nie kładź w `test/` (glob wciąga je do suit).
- PATH do builda: `export PATH="/c/Users/Vizua/.cargo/bin:/c/msys64/mingw64/bin:$PATH"`.
- Link exe (Rust): patrz `VALIDATION_STATUS.md`/pamięć *build-and-bench* — wymaga
  `-mavx2` i bibliotek `-lpthread -lws2_32 -ladvapi32 -lbcrypt -luserenv -lntdll`.

## 7. Jak zacząć nową sesję (po /clear lub w innym narzędziu)

1. Przeczytaj ten plik + `VALIDATION_STATUS.md`.
2. `git status -sb`, `git log --oneline --decorate -10`, `git tag -l`.
3. Ustal gałąź roboczą wg zadania (nowa cecha = nowa gałąź od właściwej bazy).
4. Przed dotknięciem sortera przeczytaj hak w `vdbeSorterSort` i guard — w całości.
5. Po zmianie: procedura z `VALIDATION_PLAYBOOK.md`. Bez zielonego runnera nie ma commita.

## 8. Co powinno wydarzyć się dalej (stan na 2026-07-05, po decyzjach użytkownika)

1. Wątek akceleracji spillu ZAMKNIĘTY (A i C1 odrzucone po pomiarze —
   `PMA_TIMING_REPORT.md`); przy spillu komunikujemy parytet + zalecane pragmy.
2. WYKONANE 2026-07-05 (decyzje użytkownika zaakceptowane tego dnia):
   (a) recenzja `UPSTREAM_PITCH.md` — poprawki naniesione (doprecyzowanie
   median 5/3, dopisany wynik pełnego all.test); **status nadal DRAFT,
   publikacja/wysyłka wyłącznie za jawną zgodą użytkownika**;
   (b) awans `c-port-parsort-proto` → `c-port-3533-port` (fast-forward do
   e85009d, tag `c-port-parsort-v1-stable`);
   (c) formalne zamrożenie wątku Rust/text-fastpath (patrz §0 i §2).
3. Nadal otwarte (tylko decyzją użytkownika):
   (a) akceptacja finalnej treści pitcha i ewentualna publikacja;
   (b) ewentualny stockowy bieg porównawczy all.test na 3.53.3 (baseline'u
   brak; obecne porównanie: stock 3.51.1 all.test + stock 3.53.3 veryquick).
4. Porządki możliwe od zaraz (niedestrukcyjne dla repo): worktree
   `../sqlite_ultra_alltest_parsort` (służył tylko do builda all.test) można
   usunąć (`git worktree remove`); log biegu w `~/sqlite_testsuite/` (poza repo).
5. Uwaga dla przyszłych sesji: docs-tip (najświeższe wersje AI_HANDOFF/
   VALIDATION_STATUS/pitch) żyje na gałęzi `c-port-pma-timing`; kod linii
   stabilnej = `c-port-3533-port` (e85009d).
