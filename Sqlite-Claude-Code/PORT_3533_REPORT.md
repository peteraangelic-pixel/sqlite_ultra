# Port C-portu INT1/2/3 na SQLite 3.53.3 — raport

Data: 2026-07-04. Gałąź: `c-port-3533-port` (od tagu `c-port-int123-v0`, commit ec3fc42).
Baza: oficjalna amalgamacja sqlite-amalgamation-3530300 (SQLite 3.53.3, 2026-06-26).

## Przebieg portu

- Sekcja vdbesort.c (2799 linii: VdbeSorter, SorterRecord, vdbeSorterSort/Write/ListToPMA,
  typeMask) oraz `vdbeRecordDecodeInt` i `sqlite3GetVarint32` są **bajt-w-bajt identyczne**
  między pristine 3.51.1 a 3.53.3 (zweryfikowane diffem wyciętych sekcji).
- Nasz diff vs pristine 3.51.1 to 8 hunków. Przeniesione 4 właściwe: pole `u8 bStable`
  w VdbeSorter + jego init, blok ULTRA (UltraIntKey1/N, dekodery, merge sorty,
  ultraSorterRelinkSorted) i przebudowany vdbeSorterSort. `patch` nałożył **4/4 hunki
  bez fuzz** (offset +1378 linii).
- Odrzucone 4 śmieciowe hunki z historii gałęzi 3.51.1: include `_OPENMP`, komentarz po
  wycofanym AVX2, `rc=(a>b)-(a<b)` w vdbeRecordCompareInt, kosmetyka vdbeSorterCompare.
- **Przywrócone 3 stockowe asserty** usunięte kiedyś w vdbeSorterSort:
  `iNext<sqlite3MallocSize` (pre-pass), `i<ArraySize(aSlot)` z oryginalnym komentarzem,
  końcowy `errCode==SQLITE_OK||SQLITE_NOMEM`.

Patch na 3.53.3 jest przez to czystszy niż analogiczny stan gałęzi 3.51.1.

## Walidacja (wszystko względem stock 3.53.3)

| Bramka | Wynik |
|---|---|
| `run_tests.sh` | 22/22 PASS × obie binarki (relink i gather), 0 crashy |
| Celowany suite md5 INT2/3 (mk_test.sh, 28 przypadków) | 56/56 — wszystkie kombinacje ASC/DESC 2- i 3-key, ciężkie remisy, granice serial-typów z i64 MIN/MAX, fallbacki NULL/REAL/TEXT/NOCASE/BLOB byte-identical |
| Oficjalny podzbiór (sort, sort2, orderby1/2/4, select1, types, types2, e_select) | 1472 testy, **0 błędów** × oba warianty testfixture |
| veryquick (59 469 testów) | **0 regresji vs stock 3.53.3** — patrz uwaga niżej |

### Uwaga metodologiczna o veryquick

veryquick uruchomiono na istniejącym harnessie TCL z drzewa źródeł **3.51.1**
(build_text), linkując rdzeń **3.53.3**. Stock 3.53.3 i c-port 3.53.3 dały
**identyczne listy porażek** (1000/59469 po obu stronach, diff list pusty):
979× date4 (znane środowiskowe na Windows, padają od zawsze także na stocku 3.51.1)
oraz 21× auth/autoindex1/bestindex8/bestindexC/collate5/corruptL/cost — artefakt
uruchamiania skryptów testowych 3.51.1 na rdzeniu 3.53.3 (zmiany plannera w 3.53).

Jest to więc wynik **„0 regresji względem stocka 3.53.3 na dostępnym harnessie"**,
a NIE „czysty pass veryquick na natywnym harnessie 3.53.3" (ten — patrz niżej).

Logi: `~/sqlite_testsuite/build_text/veryquick_3533g.log` (c-port gather),
`veryquick_3533stock.log` (kontrolny stock 3.53.3, testfixture_3533stock.exe).

### Natywny harness 3.53.3 (sqlite-src-3530300) — wykonany 2026-07-04

Oficjalne drzewo źródeł `sqlite-src-3530300` skonfigurowane wg
`official_testsuite_HOWTO.md` (shim windirent dla mingw, TMP/TEMP, configure
z jawnym tclsh); zbudowane `testfixture.exe` (stock natywny) oraz
`testfixture_cportg.exe` (nasza amalgamacja + `-DULTRA_INT1_GATHER`,
skrypt `relink_cportg.sh`). Drzewo: `~/sqlite_testsuite/sqlite-src-3530300`.

- Podzbiór celowany (sort, sort2, orderby1/2/4, select1, types, types2,
  e_select): **1472 testy, 0 błędów × stock i c-port**.
- veryquick, bieg 1: fail-listy identyczne, jedyna rodzina = date4; budżet
  1000 błędów PRZERWAŁ bieg w środku date4 („*** Giving up..."). Ustalenie
  metodologiczne: veryquick z aktywnym date4 wykonuje na tej maszynie tylko
  ~59k z ~306k testów — dotyczy też wcześniejszych biegów veryquick.
- veryquick, bieg 2 (date4 zneutralizowany komentarzem ULTRA-ENV-SKIP, jak
  przy all.test): **c-port 1/306314, stock 1/306350, fail-listy identyczne**;
  jedyna porażka to `vtabH-3.1` — znany środowiskowy test (porównuje listing
  C:\ z migawką; rozjazd przez pliki systemowe), pada identycznie na stocku.

**Wniosek: pełny natywny veryquick 3.53.3 = 0 regresji ULTRA; jedyny błąd
jest środowiskowy i wspólny ze stockiem.**
Logi: `vq_native_{cportg,stock}{,2}.log` w drzewie źródeł.

### Uwaga o uruchamianiu binarek (DLL/PATH)

Binarki budowane mingw-owym gcc wymagają w PATH katalogu
`C:\msys64\mingw64\bin` (m.in. `libwinpthread-1.dll`); bez tego start kończy
się kodem `-1073741515` (0xC0000135, brak DLL). Alternatywa na przyszłość:
link z `-static`.

## Benchmark 10M wierszy (mediany z 5, mk_bench; stock 3.53.3 → c-port gather)

| tryb | klucze | stock [s] | gather [s] | speedup | (na 3.51.1) |
|---|---|---|---|---|---|
| bulk | 1 | 4,51 | 1,74 | 2,59× | 2,88× |
| bulk | 2 | 6,63 | 2,25 | 2,94× | 2,90× |
| bulk | 3 | 6,62 | 2,35 | 2,82× | 2,81× |
| per-rekord | 1 | 7,37 | 2,48 | 2,97× | 2,98× |
| per-rekord | 2 | 7,84 | 3,04 | 2,58× | 2,66× |
| per-rekord | 3 | 8,08 | 3,05 | 2,65× | 2,58× |

Stock 3.53.3 jest na 1-key bulk nieco szybszy od stocka 3.51.1 (4,51 vs 4,74 s), stąd
niższy mnożnik przy porównywalnym czasie bezwzględnym gathera (1,74 vs 1,65 s).
Bez regresji.

## Artefakty

- `sqlite3.c` — spatchowana amalgamacja 3.53.3 (ten commit)
- binarki (ignorowane przez git): `sqlite3_3533_stock.exe`, `sqlite3_3533_cport.exe`,
  `sqlite3_3533_cport_gather.exe` (gcc -O3 -mavx2; gather = `-DULTRA_INT1_GATHER`)
- testfixture: `~/sqlite_testsuite/build_text/testfixture_3533cport{,g}.exe`
  + kontrolny `testfixture_3533stock.exe` (skrypty `relink_3533*.sh` tamże)
- `port3533_kept_hunks.diff` (untracked) — dokładnie te 4 hunki, które przeniesiono
