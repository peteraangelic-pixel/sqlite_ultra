#!/usr/bin/env bash
# =============================================================================
# SQLite Ultra - test runner
# =============================================================================
# Porownuje wyjscie testowanego exe z oryginalnym sqlite3.exe (md5) i wypisuje
# PASS/FAIL. Wykrywa crashe (niezerowy exit). NIE modyfikuje sqlite3.c ani
# lib.rs - tylko uruchamia gotowe binarki.
#
# Uzycie:
#   ./run_tests.sh                      # pelny zestaw poprawnosci
#   ./run_tests.sh --exe FILE.exe       # testuj inny build (domyslnie gather)
#   ./run_tests.sh --orig FILE.exe      # inny "zloty" oryginal do porownania
#   ./run_tests.sh --bench              # dodatkowo bench_memory.sql (50M, wolne)
#   ./run_tests.sh --quick              # mniejsze N (szybki smoke test)
#
# Kod wyjscia: 0 gdy wszystko PASS, 1 gdy cokolwiek FAIL/CRASH.
# =============================================================================
set -u
export PATH="/c/msys64/mingw64/bin:$PATH"
cd "$(dirname "$0")" || exit 2

ORIG="./sqlite3.exe"
ULTRA="./sqlite3_ultra_gather.exe"
RUN_BENCH=0
N=300000          # domyslny rozmiar dla testow anty-minowych
NPMA=2000000      # rozmiar wymuszajacy spill na dysk

while [ $# -gt 0 ]; do
  case "$1" in
    --exe)   ULTRA="$2"; shift 2 ;;
    --orig)  ORIG="$2"; shift 2 ;;
    --bench) RUN_BENCH=1; shift ;;
    --quick) N=60000; NPMA=800000; shift ;;
    -h|--help) sed -n '2,20p' "$0"; exit 0 ;;
    *) echo "nieznany argument: $1"; exit 2 ;;
  esac
done

for e in "$ORIG" "$ULTRA"; do
  if [ ! -x "$e" ]; then echo "BRAK exe: $e"; exit 2; fi
done

TMP=".testtmp"
mkdir -p "$TMP"
pass=0; fail=0; crash=0
FAILED_NAMES=""

echo "============================================================"
echo " SQLite Ultra test runner"
echo "   orig : $ORIG"
echo "   ultra: $ULTRA"
echo "   N=$N  (spill N=$NPMA)"
echo "============================================================"

# --- porownuje wyjscie ORIG vs ULTRA dla zadanego SQL ---
# argumenty: nazwa, potem linie SQL
run_case() {
  local name="$1"; shift
  printf '%s\n' "$@" > "$TMP/case.sql"
  "$ORIG"  :memory: ".read $TMP/case.sql" > "$TMP/o.out" 2>/dev/null
  local rco=$?
  ULTRA_TIMING=1 "$ULTRA" :memory: ".read $TMP/case.sql" > "$TMP/u.out" 2> "$TMP/u.err"
  local rcu=$?
  local path="fallback"; grep -q "ultraC" "$TMP/u.err" 2>/dev/null && path="ULTRA+gather"
  if [ $rcu -ne 0 ]; then
    printf '  CRASH  %-28s (exit=%s)\n' "$name" "$rcu"
    crash=$((crash+1)); FAILED_NAMES="$FAILED_NAMES $name(crash)"; return
  fi
  if [ $rco -ne 0 ]; then
    printf '  ERR    %-28s (orig exit=%s - test invalid)\n' "$name" "$rco"
    fail=$((fail+1)); FAILED_NAMES="$FAILED_NAMES $name(origerr)"; return
  fi
  local ho hu; ho=$(md5sum < "$TMP/o.out"); hu=$(md5sum < "$TMP/u.out")
  if [ "$ho" = "$hu" ]; then
    printf '  PASS   %-28s [%s]\n' "$name" "$path"
    pass=$((pass+1))
  else
    printf '  FAIL   %-28s [%s]\n' "$name" "$path"
    fail=$((fail+1)); FAILED_NAMES="$FAILED_NAMES $name(diff)"
    diff "$TMP/o.out" "$TMP/u.out" | head -4 | sed 's/^/         /'
  fi
}

# --- porownuje dla pliku .sql (verify_*.sql) ---
run_file() {
  local name="$1" sql="$2"
  "$ORIG"  :memory: < "$sql" > "$TMP/o.out" 2>/dev/null
  "$ULTRA" :memory: < "$sql" > "$TMP/u.out" 2>/dev/null; local rcu=$?
  if [ $rcu -ne 0 ]; then printf '  CRASH  %-28s (exit=%s)\n' "$name" "$rcu"; crash=$((crash+1)); FAILED_NAMES="$FAILED_NAMES $name(crash)"; return; fi
  if [ "$(md5sum<"$TMP/o.out")" = "$(md5sum<"$TMP/u.out")" ]; then
    printf '  PASS   %-28s\n' "$name"; pass=$((pass+1))
  else
    printf '  FAIL   %-28s\n' "$name"; fail=$((fail+1)); FAILED_NAMES="$FAILED_NAMES $name(diff)"
  fi
}

TBL="CREATE TABLE t(a INTEGER,b INTEGER,c INTEGER);"
FILL="WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,(x*2654435761)&0x7fffffff,x%1000 FROM cnt;"

echo "-- 1. verify_*.sql --------------------------------------------"
[ -f verify_order.sql ] && run_file "verify_order" verify_order.sql
[ -f verify_ties.sql  ] && run_file "verify_ties"  verify_ties.sql
[ -f verify_mixed.sql ] && run_file "verify_mixed" verify_mixed.sql

echo "-- 2. anti-mine (poprawnosc vs typy / tryby) ------------------"
run_case "int single-key"      "PRAGMA temp_store=MEMORY;" "$TBL$FILL" ".mode csv" "SELECT a,b,c FROM t ORDER BY b;"
run_case "int multikey b,c,a"  "PRAGMA temp_store=MEMORY;" "$TBL$FILL" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "int keyed2 b,c"      "PRAGMA temp_store=MEMORY;" "$TBL$FILL" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c;"
run_case "int DESC full"       "PRAGMA temp_store=MEMORY;" "$TBL$FILL" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC;"
run_case "int LIMIT 100"       "PRAGMA temp_store=MEMORY;" "$TBL$FILL" ".mode csv" "SELECT a,b,c FROM t ORDER BY b LIMIT 100;"
run_case "int DESC LIMIT 100"  "PRAGMA temp_store=MEMORY;" "$TBL$FILL" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC LIMIT 100;"
run_case "INT + NULL"          "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,CASE WHEN x%7=0 THEN NULL ELSE (x*2654435761)&0x7fffffff END,x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b;" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "all-NULL key"        "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,NULL,x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c;"
run_case "TEXT key"            "PRAGMA temp_store=MEMORY;" "CREATE TABLE t(a INTEGER,b TEXT,c INTEGER); WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,'k'||((x*2654435761)&0xffff),x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "mixed int/text key"  "PRAGMA temp_store=MEMORY;" "CREATE TABLE t(a INTEGER,b,c INTEGER); WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,CASE WHEN x%3=0 THEN 'txt'||x ELSE (x*2654435761)&0x7fffffff END,x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b;"
run_case "REAL/float key (random)" "PRAGMA temp_store=MEMORY;" "CREATE TABLE t(a INTEGER,b REAL,c INTEGER); WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,((x*2654435761)%1000000)/7.0,x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b;"
run_case "REAL single-col"     "PRAGMA temp_store=MEMORY;" "CREATE TABLE t(x REAL); WITH RECURSIVE cnt(v) AS (SELECT 1 UNION ALL SELECT v+1 FROM cnt WHERE v<$N) INSERT INTO t SELECT ((v*2654435761)%1000000)/7.0 FROM cnt;" ".mode csv" "SELECT x FROM t ORDER BY x;"
run_case "REAL small (8 rows)" "PRAGMA temp_store=MEMORY;" "CREATE TABLE t(x REAL); INSERT INTO t VALUES(3.14),(2.15),(4221.0),(-0.0013),(-11),(0.123),(123.0),(-1.6);" ".mode csv" "SELECT x FROM t ORDER BY x;"
run_case "negatives multikey"  "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x-($N/2),((x*2654435761)&0x7fffffff)-1073741824,(x%200)-100 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;" "SELECT a,b,c FROM t ORDER BY b DESC,c ASC,a DESC;"
run_case "heavy ties b%100"    "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,x%100,(x/100)%100 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "4-key (nKey>3)"      "PRAGMA temp_store=MEMORY;" "CREATE TABLE t(a INTEGER,b INTEGER,c INTEGER,d INTEGER); WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$N) INSERT INTO t SELECT x,x%10,x%100,x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c,d FROM t ORDER BY b,c,d,a;"
run_case "temp_store=FILE bulk" "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-500000;" "$TBL$FILL" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "PMA spill (disk)"    "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-1000;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$NPMA) INSERT INTO t SELECT x,(x*2654435761)&0x7fffffff,x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a LIMIT 500000;"
run_case "below 2000 rows"     "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<1500) INSERT INTO t SELECT x,(x*2654435761)&0x7fffffff,x%1000 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"

if [ $RUN_BENCH -eq 1 ] && [ -f bench_memory.sql ]; then
  echo "-- 3. bench_memory.sql (50M in-memory) -----------------------"
  echo "   ULTRA:"
  "$ULTRA" :memory: < bench_memory.sql 2>&1 | grep "Run Time" | sed 's/^/     /'
fi

echo "============================================================"
echo " WYNIK: PASS=$pass  FAIL=$fail  CRASH=$crash"
if [ $((fail+crash)) -eq 0 ]; then
  echo " >>> WSZYSTKO OK <<<"
  rm -rf "$TMP"
  exit 0
else
  echo " >>> PROBLEMY:$FAILED_NAMES"
  echo " (pliki wejscia/wyjscia w $TMP/)"
  exit 1
fi
