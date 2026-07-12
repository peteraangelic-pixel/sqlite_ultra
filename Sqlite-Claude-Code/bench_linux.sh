#!/bin/bash
# bench_linux.sh — sanity check wyników na Linuksie (WSL2), niezależny od MSYS2.
#
# Powód: wszystkie liczby w UPSTREAM_PITCH.md pochodzą z Windows/MSYS2-MinGW64,
# a maintainerzy SQLite pracują na Linuksie. Ten skrypt odtwarza tabelę wyników
# z pitcha (INT 2-key, INT 3-key, TEXT 1-key; stock vs serial vs threads=8)
# na natywnym gcc/glibc i wypisuje MEDIANY, żeby dało się je porównać 1:1.
#
# Wymaga: gcc, dwa źródła amalgamacji:
#   --stock-src  czysty stock 3.53.3 (w repo: ../sqlite3.c, untracked)
#   --ultra-src  sqlite3.c z tej gałęzi (linia stabilna)
# Buduje binarki do $OUT (domyślnie ./_bench_linux), bazę 10M do $OUT/bench_10m.db.
#
# Użycie: ./bench_linux.sh [--runs 5] [--threads 8] [--out DIR]
#         [--stock-src PATH] [--ultra-src PATH]

set -eu

RUNS=5
THREADS=8
OUT=./_bench_linux
STOCK_SRC=../sqlite3.c
ULTRA_SRC=./sqlite3.c

while [ $# -gt 0 ]; do
  case "$1" in
    --runs)      RUNS=$2; shift 2;;
    --threads)   THREADS=$2; shift 2;;
    --out)       OUT=$2; shift 2;;
    --stock-src) STOCK_SRC=$2; shift 2;;
    --ultra-src) ULTRA_SRC=$2; shift 2;;
    *) echo "unknown arg: $1" >&2; exit 1;;
  esac
done

command -v gcc >/dev/null || { echo "brak gcc — zainstaluj: sudo apt install -y build-essential" >&2; exit 1; }
[ -f "$STOCK_SRC" ] || { echo "brak stock source: $STOCK_SRC" >&2; exit 1; }
[ -f "$ULTRA_SRC" ] || { echo "brak ultra source: $ULTRA_SRC" >&2; exit 1; }

mkdir -p "$OUT"
STOCK_EXE=$OUT/sqlite3_stock
ULTRA_EXE=$OUT/sqlite3_ultra
DB=$OUT/bench_10m.db
N=10000000

# Te same flagi dla obu binarek; różnica wyłącznie w źródle i -DULTRA_INT1_GATHER.
CFLAGS="-O3 -DSQLITE_THREADSAFE=1 -DSQLITE_MAX_WORKER_THREADS=8 -DSQLITE_TEMP_STORE=2"
LIBS="-lpthread -lm -ldl"

build(){ # src exe extra
  local src=$1 exe=$2 extra=${3:-}
  [ -x "$exe" ] && return 0
  echo "== build $(basename "$exe") =="
  gcc $CFLAGS $extra "$src" shell.c -o "$exe" $LIBS
}

build "$STOCK_SRC" "$STOCK_EXE"
build "$ULTRA_SRC" "$ULTRA_EXE" "-DULTRA_INT1_GATHER"

echo "stock: $("$STOCK_EXE" :memory: 'SELECT sqlite_version();')"
echo "ultra: $("$ULTRA_EXE" :memory: 'SELECT sqlite_version();')"

# Baza identyczna jak w pma_bench.sh (deterministyczna, bez random()).
if [ ! -f "$DB" ]; then
  echo "== budowa bazy 10M (jednorazowa, kilka minut) =="
  "$STOCK_EXE" "$DB" <<EOF
PRAGMA journal_mode=OFF;
PRAGMA synchronous=OFF;
PRAGMA cache_size=-2000000;
CREATE TABLE t(id INTEGER PRIMARY KEY, a INTEGER, b INTEGER, name TEXT);
WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c WHERE x<$N)
INSERT INTO t
SELECT x,
       (x*2654435761)%1000000000,
       (x*48271)%99991,
       printf('%08x-%012d-payloadpayload', (x*2654435761)&268435455, (x*40503)%999999937)
FROM c;
EOF
  echo "baza gotowa: $(du -h "$DB" | cut -f1)"
fi

# Zapytania przez count(*): pełna iteracja sortera bez kosztu wypisywania.
s_int2="SELECT id,a,b,name FROM t ORDER BY a,b"
s_int3="SELECT id,a,b,name FROM t ORDER BY a,b,id"
s_text="SELECT id,a,b,name FROM t ORDER BY name"

q_int2="SELECT count(*) FROM ($s_int2);"
q_int3="SELECT count(*) FROM ($s_int3);"
q_text="SELECT count(*) FROM ($s_text);"

# Duży cache = sort w pamięci (fast path). Bez tego 10M spilluje do PMA i
# fast path się nie włącza — to udokumentowany zakres patcha, nie błąd pomiaru.
BIG="PRAGMA cache_size=-4000000; PRAGMA temp_store=MEMORY;"

median(){ printf '%s\n' "$@" | sort -n | awk '{v[NR]=$1} END{print (NR%2)? v[(NR+1)/2] : (v[NR/2]+v[NR/2+1])/2}'; }

# Zwraca medianę czasu ściennego w sekundach; klasyfikacja ścieżki z ULTRA_TIMING.
run_case(){ # exe label pragmas query
  local exe=$1 label=$2 pragmas=$3 query=$4
  local i t0 t1 out times=() path=""
  for i in $(seq 1 "$RUNS"); do
    t0=$(date +%s.%N)
    out=$( ULTRA_TIMING=1 "$exe" "$DB" <<EOF 2>&1
$pragmas
$query
EOF
    )
    t1=$(date +%s.%N)
    times+=( "$(awk -v a="$t0" -v b="$t1" 'BEGIN{printf "%.3f", b-a}')" )
    case "$out" in *"[ultraC]"*) path="fast" ;; esac
  done
  printf '%-34s %7.2f s   %s\n' "$label" "$(median "${times[@]}")" "${path:-stock-path}"
}

echo
echo "== wyniki: mediany z $RUNS biegów, 10M wierszy, in-memory (big cache) =="
printf '%-34s %9s   %s\n' "przypadek" "mediana" "ścieżka"

run_case "$STOCK_EXE" "INT 2-key  stock"            "$BIG"                        "$q_int2"
run_case "$ULTRA_EXE" "INT 2-key  ultra serial"     "$BIG"                        "$q_int2"
run_case "$ULTRA_EXE" "INT 2-key  ultra threads=$THREADS" "$BIG PRAGMA threads=$THREADS;" "$q_int2"

run_case "$STOCK_EXE" "INT 3-key  stock"            "$BIG"                        "$q_int3"
run_case "$ULTRA_EXE" "INT 3-key  ultra serial"     "$BIG"                        "$q_int3"
run_case "$ULTRA_EXE" "INT 3-key  ultra threads=$THREADS" "$BIG PRAGMA threads=$THREADS;" "$q_int3"

run_case "$STOCK_EXE" "TEXT 1-key stock"            "$BIG"                        "$q_text"
run_case "$ULTRA_EXE" "TEXT 1-key ultra serial"     "$BIG"                        "$q_text"
run_case "$ULTRA_EXE" "TEXT 1-key ultra threads=$THREADS" "$BIG PRAGMA threads=$THREADS;" "$q_text"

# Diagnostyka z pitcha: stock bywa SZYBSZY przy spillu niż w pamięci.
echo
echo "== diagnostyka: stock spill (domyślny cache) vs stock in-memory =="
run_case "$STOCK_EXE" "TEXT 1-key stock spill"      ""                            "$q_text"
run_case "$STOCK_EXE" "TEXT 1-key stock in-memory"  "$BIG"                        "$q_text"

# Bramka poprawności na tej samej maszynie: md5 wyniku ultra == stock.
echo
echo "== md5 parity (ultra vs stock, in-memory) =="
for full in "$s_int2" "$s_int3" "$s_text"; do
  m_s=$( "$STOCK_EXE" "$DB" <<EOF | md5sum | cut -d' ' -f1
$BIG
.mode list
$full;
EOF
  )
  # .output /dev/null: PRAGMA threads=N wypisuje wartość — bez tego md5 ultra
  # ma dodatkowy wiersz "8" i parity fałszywie failuje.
  m_u=$( "$ULTRA_EXE" "$DB" <<EOF | md5sum | cut -d' ' -f1
$BIG
.output /dev/null
PRAGMA threads=$THREADS;
.output stdout
.mode list
$full;
EOF
  )
  if [ "$m_s" = "$m_u" ]; then echo "  OK   $full"; else echo "  FAIL $full  ($m_s != $m_u)"; fi
done
