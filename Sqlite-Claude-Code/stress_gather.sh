#!/usr/bin/env bash
# =============================================================================
# SQLite Ultra - stress testy sciezki gather (vdbeSorterSort + ultra_gather_sorted)
# =============================================================================
# Kazdy test:
#   - porownuje stdout ULTRA vs oryginalny sqlite3.exe (md5) dla zapytan w pelni
#     zdeterminowanych (pelny tie-break), albo robi weryfikacje semantyczna
#     (posortowanie + multizbior) dla zapytan z remisami bez tie-breaka,
#   - klasyfikuje sciezke po stderr przy ULTRA_TIMING=1:
#       gather   = jest "[ultra] gather"            (pelna sciezka ultra)
#       relink   = "[ultraC]" bez "[ultra] gather"  (sort ultra, gather odrzucony)
#       fallback = brak "[ultraC]"                  (oryginalny merge sort)
#     i FAILUJE gdy sciezka != oczekiwana,
#   - wykrywa crash po kodzie wyjscia.
#
# Poziomy (uruchamiany jest TYLKO wybrany poziom):
#   --quick   (domyslny)  2k-200k wierszy, sekundy
#   --medium              1M-5M wierszy, minuty          (wymaga osobnej zgody)
#   --heavy               10M-50M / payload >2GB /
#                         hard_heap_limit / mem_ultra.db (wymaga osobnej zgody)
#
# Inne flagi: --exe FILE (testowany exe), --orig FILE (oryginal do porownan)
# Kod wyjscia: 0 gdy wszystko PASS, 1 gdy cokolwiek FAIL/CRASH.
#
# Dane sa DETERMINISTYCZNE (zadnego random() - dwa procesy mialyby inne dane):
# pelny zakres i64 z ujemnymi przez staly mnoznik + shift, oraz jawne wartosci
# graniczne serial-type (celuja w reczny sign-extension w lib.rs).
# =============================================================================
set -u
export PATH="/c/msys64/mingw64/bin:$PATH"
cd "$(dirname "$0")" || exit 2

ORIG="./sqlite3.exe"
ULTRA="./sqlite3_ultra_gather.exe"
TIER="quick"

while [ $# -gt 0 ]; do
  case "$1" in
    --exe)    ULTRA="$2"; shift 2 ;;
    --orig)   ORIG="$2"; shift 2 ;;
    --quick)  TIER=quick;  shift ;;
    --medium) TIER=medium; shift ;;
    --heavy)  TIER=heavy;  shift ;;
    -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
    *) echo "nieznany argument: $1"; exit 2 ;;
  esac
done

for e in "$ORIG" "$ULTRA"; do
  [ -x "$e" ] || { echo "BRAK exe: $e"; exit 2; }
done

TMP=".stresstmp"
mkdir -p "$TMP"
# tasklist nie jest na PATH w minimalnym MSYS2 - pelna sciezka systemowa
TASKLIST="/c/Windows/System32/tasklist.exe"
pass=0; fail=0
FAILED=""

echo "============================================================"
echo " SQLite Ultra - stress gather  [tier: $TIER]"
echo "   orig : $ORIG"
echo "   ultra: $ULTRA"
echo "============================================================"

# --- klasyfikacja sciezki po stderr (wymaga ULTRA_TIMING=1 przy uruchomieniu) --
# Markery: Rust drukuje "[ultra] gather"; czysty C drukuje "[ultraC] intN/text1
# ... gather=X" (kompakcja) albo "... relink=X" (sort ultra, kompakcja
# odrzucona). Linia "[ultraC] pma ..." to diagnostyka faz spillu (galaz
# c-port-pma-timing) — spill to fallback, wiec NIE jest markerem szybkiej
# sciezki.
classify() {
  if   grep -qE '\[ultra\] gather|\[ultraC\] (int|text).* gather=' "$1" 2>/dev/null; then echo gather
  elif grep -qE '\[ultraC\] (int|text)' "$1" 2>/dev/null; then echo relink
  else echo fallback; fi
}

report() { # status name path why
  if [ "$1" = PASS ]; then
    pass=$((pass+1)); printf '  PASS   %-36s [%s]\n' "$2" "$3"
  else
    fail=$((fail+1)); FAILED="$FAILED $2($4)"
    printf '  %-6s %-36s [%s] %s\n' "$1" "$2" "$3" "$4"
  fi
}

# --- run_case NAME EXPECTED_PATH SQL...  (md5 stdout ORIG vs ULTRA) ----------
# EXPECTED_PATH: gather | relink | fallback | any
run_case() {
  local name="$1" want="$2"; shift 2
  printf '%s\n' "$@" > "$TMP/case.sql"
  "$ORIG" :memory: ".read $TMP/case.sql" > "$TMP/o.out" 2>"$TMP/o.err"; local rco=$?
  ULTRA_TIMING=1 "$ULTRA" :memory: ".read $TMP/case.sql" > "$TMP/u.out" 2>"$TMP/u.err"; local rcu=$?
  local got; got=$(classify "$TMP/u.err")
  if [ $rcu -ne 0 ]; then report CRASH "$name" "$got" "ultra-exit=$rcu"; return; fi
  if [ $rco -ne 0 ]; then report FAIL  "$name" "$got" "orig-exit=$rco (test invalid)"; return; fi
  if [ "$(md5sum <"$TMP/o.out")" != "$(md5sum <"$TMP/u.out")" ]; then
    report FAIL "$name" "$got" "output-diff"
    diff "$TMP/o.out" "$TMP/u.out" | head -4 | sed 's/^/         /'
    return
  fi
  if [ "$want" != any ] && [ "$got" != "$want" ]; then
    report FAIL "$name" "$got" "oczekiwano sciezki: $want"; return
  fi
  report PASS "$name" "$got" ""
}

# --- sem_case NAME EXPECTED_PATH SETUP_SQL QUERY_SQL KEYEXPR -----------------
# Dla zapytan z remisami bez pelnego tie-breaka (md5 nie jest miarodajne, bo
# par_sort_unstable daje inna legalna kolejnosc remisow niz stock):
#   1) ULTRA wykonuje SETUP+QUERY (csv), sciezka wg EXPECTED_PATH
#   2) ORIG weryfikuje: (a) niemalejacosc KEYEXPR w kolejnosci pliku,
#      (b) zgodnosc multizbioru wynikow z tabela zrodlowa (EXCEPT w obie strony)
# KEYEXPR: pojedyncza kolumna klucza ASC (np. "b").
sem_case() {
  local name="$1" want="$2" setup="$3" query="$4" key="$5"
  {
    echo "$setup"
    echo ".mode csv"
    echo "$query"
  } > "$TMP/sem.sql"
  ULTRA_TIMING=1 "$ULTRA" :memory: ".read $TMP/sem.sql" > "$TMP/sem.csv" 2>"$TMP/u.err"; local rcu=$?
  local got; got=$(classify "$TMP/u.err")
  if [ $rcu -ne 0 ]; then report CRASH "$name" "$got" "ultra-exit=$rcu"; return; fi
  {
    echo "$setup"
    echo "CREATE TABLE imp(a INTEGER,b INTEGER,c INTEGER);"
    echo ".mode csv"
    echo ".import $TMP/sem.csv imp"
    echo ".mode list"
    echo "SELECT 'BADSORT='||count(*) FROM (SELECT $key - lag($key) OVER (ORDER BY rowid) AS d FROM imp) WHERE d<0;"
    echo "SELECT 'MSDIFF='||((SELECT count(*) FROM (SELECT a,b,c,count(*) FROM imp GROUP BY a,b,c EXCEPT SELECT a,b,c,count(*) FROM t GROUP BY a,b,c)) + (SELECT count(*) FROM (SELECT a,b,c,count(*) FROM t GROUP BY a,b,c EXCEPT SELECT a,b,c,count(*) FROM imp GROUP BY a,b,c)));"
    echo "SELECT 'NROWS='||(SELECT count(*) FROM imp)||'/'||(SELECT count(*) FROM t);"
  } > "$TMP/semchk.sql"
  "$ORIG" :memory: ".read $TMP/semchk.sql" > "$TMP/semchk.out" 2>"$TMP/o.err"; local rco=$?
  if [ $rco -ne 0 ]; then report FAIL "$name" "$got" "checker-exit=$rco"; return; fi
  if ! grep -q '^BADSORT=0$' "$TMP/semchk.out"; then report FAIL "$name" "$got" "niemonotoniczny klucz"; return; fi
  if ! grep -q '^MSDIFF=0$'  "$TMP/semchk.out"; then report FAIL "$name" "$got" "rozny multizbior"; return; fi
  if [ "$want" != any ] && [ "$got" != "$want" ]; then
    report FAIL "$name" "$got" "oczekiwano sciezki: $want"; return
  fi
  report PASS "$name" "$got" ""
}

# --- dane deterministyczne ---------------------------------------------------
TBL="CREATE TABLE t(a INTEGER PRIMARY KEY, b INTEGER, c INTEGER);"

# pelny zakres i64 (ujemne i dodatnie, ~[-2^62, +2^62]), bez overflow:
fullrange_b="((((x*2654435761)&0x7fffffff)<<32)|((x*40503)&0xffffffff)) - 4611686018427387904"
fill_fullrange() { # N
  echo "WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$1) INSERT INTO t SELECT x, $fullrange_b, x%97 FROM cnt;"
}

# jawne granice szerokosci serial-type (1/2/3/4/6/8 bajtow + staleve 0/1):
BVALS="(0),(1),(-1),(2),(-2),(127),(-127),(128),(-128),(-129),(255),(-255),(256),(32767),(-32767),(32768),(-32768),(-32769),(65535),(65536),(8388607),(-8388607),(8388608),(-8388608),(-8388609),(16777215),(16777216),(2147483647),(-2147483647),(2147483648),(-2147483648),(-2147483649),(4294967295),(4294967296),(140737488355327),(-140737488355327),(140737488355328),(-140737488355328),(-140737488355329),(281474976710655),(281474976710656),(9223372036854775807),(-9223372036854775807),(-9223372036854775808)"
# 44 wartosci x 50 powtorzen = 2200 wierszy (>=2000); (b,c) unikalne
FILL_BOUNDS="WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<50), vals(v) AS (VALUES $BVALS) INSERT INTO t(b,c) SELECT v, x FROM vals CROSS JOIN cnt;"

fill_mod() { # N MOD  (b = x % MOD - ciezkie remisy)
  echo "WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$1) INSERT INTO t SELECT x, x%$2, x%97 FROM cnt;"
}

# =============================================================================
# QUICK
# =============================================================================
run_quick() {

echo "-- Q1. granice szerokosci serial-type + pelny zakres i64 -------"
run_case "q1 bounds ORDER BY b,a"        gather "PRAGMA temp_store=MEMORY;" "$TBL$FILL_BOUNDS" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
run_case "q1 bounds ORDER BY b DESC,a"   gather "PRAGMA temp_store=MEMORY;" "$TBL$FILL_BOUNDS" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC,a;"
run_case "q1 bounds 2-key b,c"           gather "PRAGMA temp_store=MEMORY;" "$TBL$FILL_BOUNDS" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c;"
run_case "q1 bounds 3-key c,b,a"         gather "PRAGMA temp_store=MEMORY;" "$TBL$FILL_BOUNDS" ".mode csv" "SELECT a,b,c FROM t ORDER BY c,b,a;"
run_case "q1 bounds mix b DESC,c ASC"    gather "PRAGMA temp_store=MEMORY;" "$TBL$FILL_BOUNDS" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC,c ASC;"
run_case "q1 fullrange 200k b,a"         gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 200000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
run_case "q1 fullrange 200k b DESC,a"    gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 200000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC,a;"
run_case "q1 fullrange 200k b,c,a"       gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 200000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "q1 zero/one (serial 8/9)"      gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 10000 2)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
run_case "q1 heavy ties b%3 (tiebrk c,a)" gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 100000 3)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "q1 long rows int+1KB TEXT"     gather "PRAGMA temp_store=MEMORY;" \
  "CREATE TABLE t(a INTEGER PRIMARY KEY, b INTEGER, p TEXT);" \
  "WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<3000) INSERT INTO t SELECT x, $fullrange_b, replace(hex(zeroblob(500)),'00',substr('qwzx',1+(x%3),2)) FROM cnt;" \
  ".mode csv" "SELECT a,b,length(p),p FROM t ORDER BY b,a;"

echo "-- Q2. CREATE INDEX / GROUP BY / DISTINCT ----------------------"
# CREATE INDEX: bStable=(nField && nWorker==0)=1 -> oczekiwany fallback.
# Gdyby wyszlo gather, to samo w sobie jest znaleziskiem (niestabilny sort
# duplikatow klucza indeksu). integrity_check musi wypisac "ok".
run_case "q2 CREATE INDEX (dups) + integrity" fallback "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 50000 500)" \
  "CREATE INDEX i1 ON t(b);" "PRAGMA integrity_check;" \
  ".mode csv" "SELECT a,b FROM t INDEXED BY i1 WHERE b IN (0,250,499);" "SELECT count(*) FROM t WHERE b=123;"
run_case "q2 CREATE UNIQUE INDEX + integrity" fallback "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 50000)" \
  "CREATE UNIQUE INDEX u1 ON t(b);" "PRAGMA integrity_check;" \
  ".mode csv" "SELECT count(*) FROM t WHERE b>0;"
# GROUP BY / DISTINCT: sciezka zalezna od planera -> any (logujemy, gate to md5)
run_case "q2 GROUP BY b (int, 50k)"      any "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 50000 1000)" ".mode csv" "SELECT b,count(*),sum(a) FROM t GROUP BY b ORDER BY b;"
run_case "q2 DISTINCT b (int, 50k)"      any "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 50000 1000)" ".mode csv" "SELECT DISTINCT b FROM t ORDER BY b;"

echo "-- Q3. wycieki pamieci (100 iteracji, RSS plateau) -------------"
leak_test 100 100000

echo "-- Q4. prog nElem>=2000 (1998/1999/2000/2001) ------------------"
for n in 1998 1999; do
  run_case "q4 MEMORY $n wierszy"  fallback "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange $n)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
  run_case "q4 default $n wierszy" fallback "$TBL$(fill_fullrange $n)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
done
for n in 2000 2001; do
  run_case "q4 MEMORY $n wierszy"  gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange $n)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
  run_case "q4 default $n wierszy" gather "$TBL$(fill_fullrange $n)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
done

echo "-- Q5. temp_store MEMORY (free per-rekord) vs FILE (bulk) ------"
run_case "q5 MEMORY 200k (ultra_sort_addr)" gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 200000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "q5 FILE 200k (bulk free)"         gather "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-200000;" "$TBL$(fill_fullrange 200000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"

echo "-- Q6. granica spill/PMA (cache_size=-1000, temp_store=FILE) ---"
run_case "q6 5k wierszy (pod progiem spill)"    gather   "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-1000;" "$TBL$(fill_fullrange 5000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
run_case "q6 200k wierszy (spill -> fallback)"  fallback "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-1000;" "$TBL$(fill_fullrange 200000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
}

# --- test wyciekow: dlugozyjacy proces, N iteracji, probkowanie RSS ----------
leak_test() { # ITERS ROWS
  local iters="$1" rows="$2"
  local sql="$TMP/leak.sql" exename
  exename=$(basename "$ULTRA")
  {
    echo "PRAGMA temp_store=MEMORY;"
    echo "$TBL"
    local i=1
    while [ $i -le "$iters" ]; do
      echo "DELETE FROM t;"
      fill_fullrange "$rows"
      echo "SELECT count(*) FROM (SELECT a,b,c FROM t ORDER BY b,c,a);"
      echo "SELECT a FROM t ORDER BY b DESC LIMIT 3;"
      i=$((i+1))
    done
  } > "$sql"

  ULTRA_TIMING=1 "$ULTRA" :memory: ".read $sql" > "$TMP/leak.out" 2>"$TMP/leak.err" &
  local pid=$!
  local samples=""
  local nsamp=0
  while kill -0 $pid 2>/dev/null; do
    local kb
    kb=$("$TASKLIST" //FI "IMAGENAME eq $exename" //FO CSV //NH 2>/dev/null \
         | head -1 | awk -F'","' '{print $5}' | tr -dc '0-9')
    if [ -n "$kb" ]; then samples="$samples $kb"; nsamp=$((nsamp+1)); fi
    sleep 0.4
  done
  wait $pid; local rcu=$?

  local got; got=$(classify "$TMP/leak.err")
  if [ $rcu -ne 0 ]; then report CRASH "q3 leak ($iters iter)" "$got" "ultra-exit=$rcu"; return; fi
  local ok_iters
  ok_iters=$(grep -c "^$rows\$" "$TMP/leak.out")
  if [ "$ok_iters" -ne "$iters" ]; then
    report FAIL "q3 leak ($iters iter)" "$got" "count-check $ok_iters/$iters"; return
  fi
  # jeden gather na iteracje (pelny sort); zapytanie z LIMIT nie uzywa
  # VdbeSorter (efemeryczny b-tree), wiec nie liczy sie do gather
  local ngather
  ngather=$(grep -cE '\[ultra\] gather|\[ultraC\].* gather=' "$TMP/leak.err")
  if [ "$ngather" -lt "$iters" ]; then
    report FAIL "q3 leak ($iters iter)" "$got" "gather tylko w $ngather/$iters sortow"; return
  fi
  if [ $nsamp -lt 8 ]; then
    report FAIL "q3 leak ($iters iter)" "$got" "za malo probek RSS ($nsamp)"; return
  fi
  # plateau: srednia 2. cwiartki vs srednia 4. cwiartki probek
  local q2avg q4avg growth
  read -r q2avg q4avg <<EOF
$(echo "$samples" | awk '{
  n=NF;
  a=int(n/4)+1; b=int(n/2); c=int(3*n/4)+1;
  s1=0; k1=0; for(i=a;i<=b;i++){s1+=$i;k1++}
  s2=0; k2=0; for(i=c;i<=n;i++){s2+=$i;k2++}
  printf "%d %d", (k1?s1/k1:0), (k2?s2/k2:0);
}')
EOF
  growth=$((q4avg - q2avg))
  if [ $growth -gt 30000 ]; then
    report FAIL "q3 leak ($iters iter)" "$got" "RSS rosnie: ${q2avg}KB -> ${q4avg}KB (+${growth}KB)"
  else
    report PASS "q3 leak ($iters iter, RSS ${q2avg}->${q4avg}KB, ${nsamp} probek)" "$got" ""
  fi
}

# =============================================================================
# MEDIUM (1M-5M; NIE uruchamiac bez osobnej zgody)
# =============================================================================
run_medium() {

echo "-- M1. pelny zakres i64, 2M wierszy ----------------------------"
run_case "m1 2M ORDER BY b,a"       gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 2000000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
run_case "m1 2M ORDER BY b DESC,a"  gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 2000000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC,a;"
run_case "m1 2M ORDER BY b,c,a"     gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 2000000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"

echo "-- M2. remisy bez tie-breaka: weryfikacja semantyczna ----------"
sem_case "m2 1M ties b%10 ORDER BY b (sem)" gather \
  "PRAGMA temp_store=MEMORY;${TBL}$(fill_mod 1000000 10)" \
  "SELECT a,b,c FROM t ORDER BY b;" "b"
sem_case "m2 1M all-equal b=42 (sem)" gather \
  "PRAGMA temp_store=MEMORY;${TBL}WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<1000000) INSERT INTO t SELECT x,42,x%97 FROM cnt;" \
  "SELECT a,b,c FROM t ORDER BY b;" "b"

echo "-- M3. NULLS FIRST/LAST i NULL w kluczu 2 ----------------------"
# NULL w kluczu 1 -> typeMask=0 -> fallback juz w C
run_case "m3 NULL w kluczu 1"        fallback "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<1000000) INSERT INTO t SELECT x,CASE WHEN x%7=0 THEN NULL ELSE $fullrange_b END,x%97 FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
# NULL w kluczu 2 -> guard C przechodzi (typeMask sledzi tylko klucz 1),
# fallback wymusza dopiero Rust (decode None -> return 0)
run_case "m3 NULL w kluczu 2 (rust-fallback)" fallback "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<1000000) INSERT INTO t SELECT x,$fullrange_b,CASE WHEN x%11=0 THEN NULL ELSE x%97 END FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
# TEXT w kluczu 2 -> jw.
run_case "m3 TEXT w kluczu 2 (rust-fallback)" fallback "PRAGMA temp_store=MEMORY;" "CREATE TABLE t(a INTEGER PRIMARY KEY, b INTEGER, c); WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<1000000) INSERT INTO t SELECT x,$fullrange_b,CASE WHEN x%13=0 THEN 'txt'||x ELSE x%97 END FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,c,a;"
# NULLS LAST/FIRST na KLUCZU 1: BIGNULL(0x02) w aSortFlags[0] zeruje typeMask
# juz w vdbeSorterInit (~linia 106206) -> guard C odrzuca, fallback BY DESIGN
run_case "m3 NULLS LAST klucz 1 (bignull->fb)" fallback "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 1000000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b NULLS LAST, a;"
run_case "m3 DESC NULLS FIRST klucz 1 (fb)"    fallback "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 1000000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC NULLS FIRST, a;"
# NULLS LAST/FIRST na KLUCZU 2+: typeMask sprawdza TYLKO aSortFlags[0], wiec
# guard przechodzi i gather DZIALA; Rust ignoruje bit 0x02 - poprawne, bo bez
# NULL-i kolejnosc NULLS LAST == zwykly ASC, a NULL w kluczu 2 i tak wymusza
# fallback w Rust (decode None). Zweryfikowane md5 empirycznie 2026-07-02.
run_case "m3 NULLS LAST klucz 2 (gather)"  gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 1000000 50)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b, a NULLS LAST;"
run_case "m3 DESC NULLS FIRST klucz 2 (gather)" gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 1000000 50)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b DESC, a DESC NULLS FIRST;"
run_case "m3 NULLe w kluczu 2 + NULLS LAST" fallback "PRAGMA temp_store=MEMORY;" "$TBL WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<1000000) INSERT INTO t SELECT x,$fullrange_b,CASE WHEN x%11=0 THEN NULL ELSE x%97 END FROM cnt;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b, c NULLS LAST, a;"

echo "-- M4. watki robocze (PRAGMA threads) --------------------------"
for th in 4 8; do
  run_case "m4 threads=$th in-memory"  gather   "PRAGMA threads=$th;" "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 2000000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
  run_case "m4 threads=$th spill"      fallback "PRAGMA threads=$th;" "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-1000;" "$TBL$(fill_fullrange 2000000)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a LIMIT 500000;"
  # UWAGA: przy threads>0 bStable=0 takze dla CREATE INDEX (nField&&nWorker==0)
  # - jesli tu wyjdzie gather zamiast fallback, to kandydat na realny bug
  # (niestabilny sort duplikatow klucza indeksu); dlatego expected=fallback.
  run_case "m4 threads=$th CREATE INDEX dups" fallback "PRAGMA threads=$th;" "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 100000 500)" "CREATE INDEX i1 ON t(b);" "PRAGMA integrity_check;" ".mode csv" "SELECT a,b FROM t INDEXED BY i1 WHERE b IN (0,250,499);"
done

echo "-- M5. transakcje / cykl zycia ---------------------------------"
# UWAGA: ORDER BY + LIMIT w ogole NIE uzywa VdbeSorter (select.c ~155209:
# SORTFLAG_UseSorter tylko gdy iLimit==0; z LIMIT idzie efemeryczny b-tree,
# nawet dla LIMIT >> 2000). Dlatego testy gather musza byc bez LIMIT.
run_case "m5 BEGIN/sort/ROLLBACK/sort" gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 1000000)" \
  "BEGIN;" "DELETE FROM t WHERE a%2=0;" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;" "ROLLBACK;" \
  "SELECT a,b,c FROM t ORDER BY b,a;" "SELECT count(*) FROM t;"
run_case "m5 wiele sortow w sesji"     gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 300000)" ".mode csv" \
  "SELECT a,b,c FROM t ORDER BY b,a;" \
  "SELECT a,b,c FROM t ORDER BY b DESC,a;" \
  "SELECT a,b,c FROM t ORDER BY c,b,a;" \
  "SELECT a,b,c FROM t ORDER BY b,c,a;"
run_case "m5 ORDER BY+LIMIT (eph. btree, nie sorter)" fallback "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 1000000)" ".mode csv" \
  "SELECT a,b,c FROM t ORDER BY b,a LIMIT 3;" "SELECT a,b,c FROM t ORDER BY b DESC,a LIMIT 5000;"

echo "-- M6. bisekcja granicy spill (cache_size=-1000) ---------------"
spill_bisect

echo "-- M7. CREATE INDEX na 2M z duplikatami ------------------------"
run_case "m7 CREATE INDEX 2M dups + integrity" fallback "PRAGMA temp_store=MEMORY;" "$TBL$(fill_mod 2000000 1000)" \
  "CREATE INDEX i1 ON t(b);" "PRAGMA integrity_check;" ".mode csv" "SELECT count(*) FROM t WHERE b=777;"
}

# bisekcja: najwiekszy N ze sciezka gather przy cache_size=-1000, potem test
# N (gather) i N+krok (fallback) z pelnym md5
spill_bisect() {
  local lo=5000 hi=200000 mid last_gather=0
  while [ $((hi-lo)) -gt 1000 ]; do
    mid=$(((lo+hi)/2))
    printf '%s\n' "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-1000;" "$TBL$(fill_fullrange $mid)" "SELECT count(*) FROM (SELECT a,b,c FROM t ORDER BY b,a);" > "$TMP/bis.sql"
    ULTRA_TIMING=1 "$ULTRA" :memory: ".read $TMP/bis.sql" > /dev/null 2>"$TMP/bis.err"
    if [ "$(classify "$TMP/bis.err")" = gather ]; then last_gather=$mid; lo=$mid; else hi=$mid; fi
  done
  echo "   granica spill ~${lo}-${hi} wierszy (ostatni gather: $last_gather)"
  [ $last_gather -gt 0 ] && \
    run_case "m6 spill: N=$last_gather (gather)" gather "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-1000;" "$TBL$(fill_fullrange $last_gather)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
  run_case "m6 spill: N=$hi (fallback)" fallback "PRAGMA temp_store=FILE;" "PRAGMA cache_size=-1000;" "$TBL$(fill_fullrange $hi)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a;"
}

# =============================================================================
# HEAVY (>2GB payload / hard_heap_limit / mem_ultra.db / 10M+;
#        NIE uruchamiac bez osobnej zgody; wymaga duzo RAM)
# =============================================================================
run_heavy() {

echo "-- H1. granica totalSize<=0x7fffff00 (payload ~2GB) ------------"
# ~8KB payload/wiersz. 230k wierszy ~ 1.9GB -> gather (szczyt RAM ~4GB:
# stare rekordy + nowy bufor). 270k ~ 2.2GB -> relink (guard totalSize).
h1_payload 230000 gather
h1_payload 270000 relink

echo "-- H2. realna awaria malloc: PRAGMA hard_heap_limit ------------"
# Opcjonalna (STRESS_HL=1): przy niskim hard_heap_limit czesto padaja
# WCZESNIEJSZE alokacje (INSERT/ppArr) zanim padnie malloc bufora gather,
# wiec okno relink bywa waskie lub nie istnieje. Sama galaz relink jest juz
# deterministycznie kryta przez h1 270k (guard totalSize > 0x7fffff00).
if [ "${STRESS_HL:-0}" = 1 ]; then
  heaplimit_probe 3000000
else
  echo "   SKIP (ustaw STRESS_HL=1 aby uruchomic sonde; galaz relink kryje h1-270k)"
fi

echo "-- H3. mem_ultra.db (50M, reuzycie bazy) -----------------------"
if [ -f mem_ultra.db ]; then
  # sorter/gather odpala tylko zapytanie BEZ LIMIT (wrapper count(*));
  # prefiks z LIMIT idzie efemerycznym b-tree - osobny test poprawnosci md5
  run_case_db "h3 mem_ultra 50M count-wrapper" gather mem_ultra.db \
    "PRAGMA temp_store=MEMORY;" ".mode csv" \
    "SELECT count(*) FROM (SELECT a,b,c FROM t ORDER BY b,c,a);"
  run_case_db "h3 mem_ultra prefix 100k (btree)" fallback mem_ultra.db \
    "PRAGMA temp_store=MEMORY;" ".mode csv" \
    "SELECT a,b,c FROM t ORDER BY b,c,a LIMIT 100000;"
else
  report FAIL "h3 mem_ultra.db" "-" "brak pliku mem_ultra.db"
fi

echo "-- H4. 10M wierszy in-memory -----------------------------------"
run_case "h4 10M ORDER BY b,a"   gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 10000000)" ".mode csv" "SELECT count(*) FROM (SELECT a,b,c FROM t ORDER BY b,a);" "SELECT a,b,c FROM t ORDER BY b,a LIMIT 100000;"
run_case "h4 10M ORDER BY b,c,a" gather "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange 10000000)" ".mode csv" "SELECT count(*) FROM (SELECT a,b,c FROM t ORDER BY b,c,a);" "SELECT a,b,c FROM t ORDER BY b,c,a LIMIT 100000;"
}

h1_payload() { # ROWS EXPECTED  (klucz int + ~8KB TEXT payload)
  local rows="$1" want="$2"
  # WAZNE: w wyniku musi byc samo `p` (nie length(p) i bez LIMIT):
  #  - LIMIT calkowicie omija VdbeSorter (efemeryczny b-tree),
  #  - length(p) jest liczone PRZED sorterem, wiec rekord nioslby maly int
  #    zamiast 8KB payloadu i totalSize nigdy nie przekroczylby guardu 2GB.
  # Relink przy 270k sam potwierdza, ze payload jedzie w rekordach.
  # Koszt: ~2GB stdout na exe (md5 liczone ze strumienia pliku).
  run_case "h1 payload ${rows}x8KB ($want)" "$want" "PRAGMA temp_store=MEMORY;" \
    "CREATE TABLE t(a INTEGER PRIMARY KEY, b INTEGER, p TEXT);" \
    "WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<$rows) INSERT INTO t SELECT x, $fullrange_b, replace(hex(zeroblob(4096)),'00',substr('qwzx',1+(x%3),2)) FROM cnt;" \
    ".mode csv" "SELECT a,b,p FROM t ORDER BY b,a;"
}

# szuka okna hard_heap_limit, w ktorym pada TYLKO malloc bufora gather
# (sciezka relink, wynik nadal poprawny, exit=0); schodzi od gornej granicy
heaplimit_probe() { # ROWS
  local rows="$1"
  # referencyjne wyjscie bez limitu (z ORIG)
  printf '%s\n' "PRAGMA temp_store=MEMORY;" "$TBL$(fill_fullrange $rows)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a LIMIT 100000;" > "$TMP/hl_ref.sql"
  "$ORIG" :memory: ".read $TMP/hl_ref.sql" > "$TMP/hl_ref.out" 2>/dev/null
  local found=0 mb
  for mb in 400 360 320 280 240 220 200 180 160; do
    printf '%s\n' "PRAGMA temp_store=MEMORY;" "PRAGMA hard_heap_limit=$((mb*1024*1024));" "$TBL$(fill_fullrange $rows)" ".mode csv" "SELECT a,b,c FROM t ORDER BY b,a LIMIT 100000;" > "$TMP/hl.sql"
    ULTRA_TIMING=1 "$ULTRA" :memory: ".read $TMP/hl.sql" > "$TMP/hl.out" 2>"$TMP/hl.err"
    local rcu=$? got; got=$(classify "$TMP/hl.err")
    echo "   hard_heap_limit=${mb}MB -> path=$got exit=$rcu"
    if [ $rcu -eq 0 ] && [ "$got" = relink ]; then
      if [ "$(md5sum <"$TMP/hl.out")" = "$(md5sum <"$TMP/hl_ref.out")" ]; then
        report PASS "h2 heaplimit ${mb}MB: relink poprawny" relink ""
      else
        report FAIL "h2 heaplimit ${mb}MB" relink "output-diff przy relink"
      fi
      found=1; break
    fi
  done
  [ $found -eq 0 ] && report FAIL "h2 heaplimit probe" "-" "nie znaleziono okna relink (dostroic listy MB)"
}

# jak run_case, ale na wspolnym PLIKU bazy (read-only) zamiast :memory:
run_case_db() { # NAME EXPECTED DBFILE SQL...
  local name="$1" want="$2" db="$3"; shift 3
  printf '%s\n' "$@" > "$TMP/case.sql"
  "$ORIG" "file:$db?mode=ro" ".read $TMP/case.sql" > "$TMP/o.out" 2>/dev/null; local rco=$?
  ULTRA_TIMING=1 "$ULTRA" "file:$db?mode=ro" ".read $TMP/case.sql" > "$TMP/u.out" 2>"$TMP/u.err"; local rcu=$?
  local got; got=$(classify "$TMP/u.err")
  if [ $rcu -ne 0 ]; then report CRASH "$name" "$got" "ultra-exit=$rcu"; return; fi
  if [ $rco -ne 0 ]; then report FAIL  "$name" "$got" "orig-exit=$rco"; return; fi
  if [ "$(md5sum <"$TMP/o.out")" != "$(md5sum <"$TMP/u.out")" ]; then report FAIL "$name" "$got" "output-diff"; return; fi
  if [ "$want" != any ] && [ "$got" != "$want" ]; then report FAIL "$name" "$got" "oczekiwano: $want"; return; fi
  report PASS "$name" "$got" ""
}

# =============================================================================
case "$TIER" in
  quick)  run_quick ;;
  medium) run_medium ;;
  heavy)  run_heavy ;;
esac

echo "============================================================"
echo " WYNIK [$TIER]: PASS=$pass  FAIL/CRASH=$fail"
if [ $fail -eq 0 ]; then
  echo " >>> WSZYSTKO OK <<<"
  rm -rf "$TMP"
  exit 0
else
  echo " >>> PROBLEMY:$FAILED"
  echo " (artefakty w $TMP/)"
  exit 1
fi
