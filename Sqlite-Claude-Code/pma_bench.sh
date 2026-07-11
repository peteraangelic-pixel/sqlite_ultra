#!/bin/bash
# pma_bench.sh — pomiar faz ścieżki PMA (spill) na 10M wierszy.
#
# Cel (PMA_SPILL_ACCELERATION_DESIGN.md §5 pkt 1): ile czasu przy DOMYŚLNYM
# cache zjada sort chunków (to, co przyspieszy strategia A) vs zapis PMA vs
# merge/odczyt (iter). Wymaga binarki z instrumentacją [ultraC] pma
# (gałąź c-port-pma-timing) i stocka do referencji czasu całkowitego.
#
# Użycie: ./pma_bench.sh [--ultra EXE] [--stock EXE] [--runs N]
# Baza 10M budowana raz w ../pma_bench_10m.db (deterministyczna, bez random()).
# NIE uruchamiać równolegle z all.test/stress (zafałszowanie czasów).

set -u
ULTRA=./sqlite3_ultra_pmatiming.exe
STOCK=./sqlite3_3533_stock.exe
RUNS=3
while [ $# -gt 0 ]; do
  case "$1" in
    --ultra) ULTRA=$2; shift 2;;
    --stock) STOCK=$2; shift 2;;
    --runs)  RUNS=$2; shift 2;;
    *) echo "unknown arg: $1"; exit 1;;
  esac
done

DB=../pma_bench_10m.db
N=10000000

if [ ! -f "$DB" ]; then
  echo "== budowa bazy 10M (jednorazowa) =="
  "$ULTRA" "$DB" <<EOF
PRAGMA journal_mode=OFF;
PRAGMA synchronous=OFF;
PRAGMA cache_size=-2000000;
CREATE TABLE t(
  id INTEGER PRIMARY KEY,
  a INTEGER,
  b INTEGER,
  name TEXT
);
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

# Zapytania: TEXT 1-key i INT 2-key, wynik przez count(*) (iteracja pełna,
# bez kosztu wypisywania). LIMIT celowo nieużywany (omija VdbeSorter).
q_text="SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY name);"
q_int2="SELECT count(*) FROM (SELECT id,a,b,name FROM t ORDER BY a,b);"

run_case(){ # exe label pragmas query
  local exe=$1 label=$2 pragmas=$3 query=$4 i t
  echo "-- $label --"
  for i in $(seq 1 "$RUNS"); do
    t=$( { ULTRA_TIMING=1 "$exe" "$DB" <<EOF
$pragmas
.timer on
$query
EOF
    } 2>&1 | grep -E '^\[ultraC\]|Run Time' )
    echo "$t" | sed "s/^/  run$i: /"
  done
}

echo "== ULTRA: $ULTRA | STOCK: $STOCK | runs=$RUNS =="

# 1. Domyślny cache (spill) — sedno pomiaru
run_case "$ULTRA" "TEXT default-cache (spill) ULTRA" "" "$q_text"
run_case "$STOCK" "TEXT default-cache (spill) STOCK" "" "$q_text"
run_case "$ULTRA" "INT2 default-cache (spill) ULTRA" "" "$q_int2"
run_case "$STOCK" "INT2 default-cache (spill) STOCK" "" "$q_int2"

# 2. Domyślny cache + workery (spill z wątkami tła)
run_case "$ULTRA" "TEXT default-cache threads=8 ULTRA" "PRAGMA threads=8;" "$q_text"
run_case "$STOCK" "TEXT default-cache threads=8 STOCK" "PRAGMA threads=8;" "$q_text"

# 3. Referencja: duży cache (fast path in-memory, bez spillu)
big="PRAGMA cache_size=-4000000; PRAGMA temp_store=MEMORY;"
run_case "$ULTRA" "TEXT big-cache (in-memory) ULTRA" "$big" "$q_text"
run_case "$STOCK" "TEXT big-cache (in-memory) STOCK" "$big" "$q_text"
