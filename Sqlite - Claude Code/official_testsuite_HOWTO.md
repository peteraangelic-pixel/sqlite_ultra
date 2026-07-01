# Uruchamianie oficjalnego TCL test suite SQLite na MSYS2/Windows

Data: 2026-07-01. SQLite 3.51.1 (source id `281fc0e9...`, 2025-11-28).
Cel: przepuścić wersję ULTRA przez oficjalne testy TCL SQLite (`testfixture`).

## Wynik (TL;DR)

Zbudowano `testfixture` (stock i ULTRA) i uruchomiono podzbiór:

| Test            | STOCK 3.51.1 | ULTRA (gather-hardened) |
|-----------------|-------------|--------------------------|
| `orderby1.test` | 0/65 błędów | **0/65 błędów** ✓        |
| `sort.test`     | 0/96 błędów | **12/96 błędów** ✗       |

**KRYTYCZNE:** `sort.test` wykrył, że **ULTRA nie sortuje kolumn REAL/float** —
`ORDER BY <kol REAL>` zwraca wiersze w kolejności wstawiania (patrz
`known_issues` niżej). INTEGER i TEXT działają. Lokalny anti-mine suite tego nie
złapał, bo test float używał danych już posortowanych — oficjalny suite złapał.

## Wymagania i jak je spełniono

1. **TCL 8.6** — runtime był (`/mingw64/bin/tclsh.exe`, `tcl86.dll`), ale
   BRAKOWAŁO dev-plików (`tcl.h`, `libtcl86.dll.a`). Bez pacmana pobrano
   wersjonowany pakiet MSYS2 i wypakowano nagłówki + import lib do
   `/mingw64/include` i `/mingw64/lib`:
   ```
   curl -sL -o tcl.zst https://mirror.msys2.org/mingw/mingw64/mingw-w64-x86_64-tcl-8.6.17-1-any.pkg.tar.zst
   zstd -d tcl.zst -o tcl.tar && mkdir p && tar -xf tcl.tar -C p
   cp -n p/mingw64/include/*.h  /mingw64/include/
   cp -rn p/mingw64/include/tcl8.6 /mingw64/include/
   cp -n p/mingw64/lib/libtcl*.a /mingw64/lib/
   ```
2. **Pełne źródła** (amalgamacja nie ma katalogu `test/`):
   ```
   curl -s -o src.zip https://sqlite.org/2025/sqlite-src-3510100.zip
   unzip -q src.zip        # -> sqlite-src-3510100/ (1174 plikow .test)
   ```
3. **`make`** — jest w `/c/msys64/usr/bin` (dodać do PATH). Autosetup
   `configure` wymaga jawnego tclsh (inaczej gubi ścieżkę w Git-bash):
   ```
   export PATH="/c/msys64/mingw64/bin:/c/msys64/usr/bin:/usr/bin:$PATH"
   cd sqlite-src-3510100
   CC=gcc ./configure --with-tclsh="C:/msys64/mingw64/bin/tclsh.exe" \
                      --with-tcl="C:/msys64/mingw64/lib"
   ```

## Budowa testfixture (STOCK)

Cel nazywa się `testfixture.exe` (z sufiksem `$(T.exe)`), nie `testfixture`.
Dwa haczyki środowiskowe MSYS2:

- **`TMP`/`TEMP`**: MSYS2 `make` gubi je z recept → `cc` próbuje pisać do
  `C:\WINDOWS` (Permission denied). Trzeba `make -e TMP=... TEMP=...`
  (wariant `-e` + zmienne make propaguje je do recept).
- **`ext/misc/fileio.c`**: używa POSIX-owych rzeczy (`struct dirent`, `S_ISLNK`)
  i Win32 API, ale `windirent.h` definiuje `struct dirent` tylko dla `_MSC_VER`
  (MSVC). Na mingw trzeba dopisać shim na początku `ext/misc/windirent.h`:
  ```c
  #if (defined(__MINGW32__) || defined(__MINGW64__)) && !defined(SQLITE_WINDIRENT_H)
  #  define SQLITE_WINDIRENT_H
  #  include <windows.h>
  #  include <dirent.h>
  #  ifndef S_ISLNK
  #    define S_ISLNK(m) (0)
  #  endif
  #  ifndef lstat
  #    define lstat stat
  #  endif
  #endif
  ```
Potem:
```
mkdir -p /c/msys64/tmp
make -e TMP="C:/msys64/tmp" TEMP="C:/msys64/tmp" testfixture.exe   # ~9.4 MB
```

## Budowa testfixture (ULTRA)

Domyślny build używa amalgamacji (`sqlite3.c` w katalogu build). Podmieniamy ją
na wersję ULTRA i doklejamy do linkowania bibliotekę Rust + `-mavx2`:
```
cp sqlite3.c sqlite3.c.stock
cp "<PROJ>/sqlite3.c" sqlite3.c        # <PROJ> = "Sqlite - Claude Code"
# wyciagnij komende linkowania testfixture z logu buildu (build.log),
# zamien:  -o testfixture.exe  ->  -mavx2 -o testfixture_ultra.exe
# dodaj przed -lz:  "<PROJ>/target/release/libsqlite_ultra.a" -lbcrypt -lntdll -luserenv -lws2_32 -ladvapi32
# uruchom z ustawionym TMP (export na poczatku skryptu linkowania)
```
Wynik: `testfixture_ultra.exe` (~14.7 MB — zawiera rayona).

## Uruchamianie podzbioru

```
export TMP="C:/msys64/tmp" TEMP="C:/msys64/tmp"
./testfixture_ultra.exe test/sort.test        # sorter — najwazniejszy
./testfixture_ultra.exe test/orderby1.test    # planer ORDER BY
# caly zestaw (dlugi):  ./testfixture_ultra.exe test/all.test
```
Wyjście kończy się linią `N errors out of M tests`.

## known_issues (znalezione przez suite)

**BUG-REAL-SORT (krytyczny):** `ORDER BY <kolumna REAL>` w wersji ULTRA zwraca
wiersze w kolejności wstawiania zamiast posortowanej. Powtarzalne na standalone
`sqlite3_ultra_gather.exe` dla N od 8 do 3000, single- i multi-column, dla
wartości fractional i całkowitych w kolumnie REAL. INTEGER i TEXT sortują się
poprawnie. Przyczyna leży w którejś z 17 modyfikacji "ultra" w `sqlite3.c`
(ścieżka ogólnego komparatora rekordów dla typu serial 7 / float), niezależnie
od nowej ścieżki gather. Wymaga poprawki w `sqlite3.c` (poza zakresem tego
zadania — nie wolno było ruszać sqlite3.c/lib.rs).

Test lokalny łapiący ten bug dodano do `run_tests.sh` (przypadki "REAL sort").

**Różnice stabilności (sort-1.8..1.11):** dla ORDER BY z remisami bez pełnego
tie-breakera ULTRA daje inną (ale dopuszczalną wg SQL) kolejność remisów niż
stabilny sorter SQLite. Do rozważenia, czy zachować stabilność dla zgodności.
