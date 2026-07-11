# Faza 5: równoległy sort keyed-array — raport gałęzi c-port-parsort-proto

Data: 2026-07-04. Gałąź `c-port-parsort-proto` (od `c-port-text1`/84a3963, baza:
port 3.53.3 + TEXT1). Status: **candidate performance branch — NIE gałąź stabilna,
NIE scalać do `c-port-3533-port`.**

> **AKTUALIZACJA 2026-07-05:** status powyżej NIEAKTUALNY. Po ukończonym pełnym
> `all.test` (4,29 mln testów, 30 porażek — wyłącznie środowiskowe, patrz
> `VALIDATION_STATUS.md`) użytkownik zaakceptował awans: `c-port-3533-port`
> przesunięta fast-forwardem na e85009d (tag `c-port-parsort-v1-stable`).
> Ten stan JEST linią stabilną.

## Wersje

- **v0** (commit 7e6e002, tag `c-port-parsort-v0`): równoległy sort keyed-array —
  podział na T ciągłych chunków, chunk-sort istniejącymi serialnymi merge sortami,
  potem pairwise merge passes z regułą „lewy run wygrywa remis".
- **v1** (commit d8a89fe, tag `c-port-parsort-v1`): + równoległy gather
  (prefix-sumy per chunk, rozłączne zakresy docelowe) + **merge-path split**
  (gdy par jest mniej niż wątków, każdy merge dzielony binary-searchem na
  segmenty; split przy regule lewego jest jednoznaczny, więc duplikaty nie mogą
  zmienić kolejności).

## Polityka wątków (A+B)

- **A (docelowa):** budżet = `pSorter->nTask`, czyli `PRAGMA threads` przez
  `vdbeSorterInit`; automatycznie 1 przy `temp_store=MEMORY`, `THREADSAFE=0`
  i trybie single-thread. `PRAGMA threads` NIE ustawia `bUsePMA` (ten rośnie
  wyłącznie przy spillu), więc guardy fast pathów działają bez zmian.
- **B (dev/benchmark):** env `ULTRA_SORT_THREADS=N` nadpisuje A; env
  `ULTRA_SORT_MIN` obniża próg (domyślnie 500k elementów) wyłącznie do testów.
  Domyślnie oba wyłączone.
- Wątki przez `sqlite3ThreadCreate`/`sqlite3ThreadJoin`; porażka create ⇒ job
  inline; `SQLITE_MAX_WORKER_THREADS==0` ⇒ kompilacja czysto serialna.

## Wydajność (10M wierszy, mediany z 5, vs stock 3.53.3)

| ścieżka | stock | serial fast path | parsort v1 (T=8) | speedup |
|---|---|---|---|---|
| TEXT 1-key | 6,35 s | 4,66 s (1,4×) | **2,33 s** | **2,7×** |
| INT 2-key | 7,02 s | 2,29 s | **2,09 s** | **3,4×** |
| INT 3-key | — | 2,41 s | 2,24 s | — |

Ścieżka A (`PRAGMA threads=8`) daje 2,37 s na TEXT — praktycznie tyle co B.
Fazy TEXT: sort 2,81→0,88 s, gather 0,44→0,21 s. Dla porównania: wersja
Rust/Rayon (gałąź text-fastpath) miała 2,88 s — **czysty C jest szybszy**.

## Walidacja

- md5 vs stock 3.53.3: suite INT 56/56 i TEXT 36/36 przy T=3/5/8/16
  (wymuszone `ULTRA_SORT_MIN`), sweep `PRAGMA threads=0/1/2/4/8/16`.
- **Tortura remisów:** 2M wierszy z identycznym kluczem INT oraz identycznym
  długim TEXT (ASC i DESC) — wynik równoległy **bajt-w-bajt** równy serialnemu
  i stockowi.
- **Suite CREATE INDEX** (`mk_index.sh`): indeksy 1/2/3-kolumnowe, DESC,
  mieszane ASC/DESC, UNIQUE, ciężkie remisy; `integrity_check` + 9 zapytań
  INDEXED BY (md5 vs stock) + egzekwowanie UNIQUE — PASS przy threads=0..8.
  Ustalenie: **CREATE INDEX nigdy nie wchodzi w fast pathy** (brak `[ultraC]`
  nawet przy threads=8 z dużym cache).
- run_tests.sh 22/22 × obie binarki (także z wymuszonym parallel);
  build `-DSQLITE_THREADSAFE=0` działa serialnie (22/22).
- **stress_gather** (klasyfikator naprawiony: rozpoznaje markery `[ultraC] …
  gather=`): quick **28/28**, medium **25/25**, 0 crashy, z wymuszonym
  parallel (T=8, MIN=2000).
- **Natywny harness 3.53.3, podzbiór celowany:** 9 plików domyślnie +
  16 plików z wymuszonym parallel — **0 błędów**.
- **Natywny veryquick 3.53.3** (date4 zneutralizowany jak w metodologii
  all.test), dwa biegi: patrz sekcja niżej.

## Natywny veryquick 3.53.3 na parsort

- Bieg domyślny (bez env; testy TCL biegają z PRAGMA threads=0, więc to
  sprawdza, że build niczego nie psuje w konfiguracji domyślnej):
  **1/306320, fail-lista identyczna ze stockiem** (tylko vtabH-3.1).
- Bieg z wymuszonym parallel (`ULTRA_SORT_THREADS=8 ULTRA_SORT_MIN=2000` —
  każdy sort ≥2000 wierszy idzie równolegle):
  **1/306332, fail-lista identyczna ze stockiem** (tylko vtabH-3.1).
  ⇒ **0 regresji ULTRA w obu trybach.**
- Referencja stock 3.53.3 (ten sam harness): 1/306350, jedyny fail
  `vtabH-3.1` (środowiskowy listing C:\).

## Uwagi eksploatacyjne

- Binarki mingw wymagają `C:\msys64\mingw64\bin` w PATH (0xC0000135 bez tego).
- Env `ULTRA_SORT_THREADS`/`ULTRA_SORT_MIN` to narzędzia deweloperskie — nie
  dokumentować użytkownikom końcowym; docelowe sterowanie to `PRAGMA threads`.
