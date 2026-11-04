#!/bin/sh
# run_orderby_ab.sh -- uczciwe A/B/C dla ORDER BY, z PRAWDZIWYM stockiem.
#
#   A = stock_3533/sqlite3.c   (prawdziwa amalgamacja 3.53.3, zero ULTRA)
#   B = sqlite3.c, bez -DULTRA_INT1_GATHER  (predecode + fast sort, serial relink;
#       to jest to, co CI do 2026-11-04 nazywalo "stock")
#   C = sqlite3.c z -DULTRA_INT1_GATHER     (pelny patch: + rownolegly gather)
#
# Uruchom z katalogu Sqlite-Claude-Code. Wymaga gcc.
# Wynik: surowe linie RESULT/CHECK + tabela ilorazow (C/A, C/B, B/A).
set -e
CC=${CC:-gcc}
CFLAGS="-O3 -DSQLITE_THREADSAFE=1 -DSQLITE_TEMP_STORE=2"
N=${1:-500000}
RUNS=${2:-5}
OUT=${OUT:-/tmp/orderby_ab}
mkdir -p "$OUT"

build() { # name src extra
  $CC $CFLAGS $3 -I. "$2" bench_orderby.c -o "$OUT/$1" -lpthread -lm
}
echo "== building three variants (this takes a while: amalgamation is 9 MB)"
build ob_stock    stock_3533/sqlite3.c ""
build ob_nogather sqlite3.c           ""
build ob_ultra    sqlite3.c           "-DULTRA_INT1_GATHER"
echo "== done"

i=0
while [ $i -lt "$RUNS" ]; do
  i=$((i+1))
  for v in ob_stock ob_nogather ob_ultra; do
    taskset -c 0 "$OUT/$v" "$N" > "$OUT/$v.$i.log" 2>&1 || {
      echo "FAILED: $v run $i"; cat "$OUT/$v.$i.log"; exit 1; }
    printf '%-13s run%d  ' "$v" "$i"
    grep '^RESULT' "$OUT/$v.$i.log" | awk '{printf "%s=%s  ", $2, $NF}'
    echo
  done
done

echo
echo "== order parity (CHECK digests must be identical for all three)"
for v in ob_stock ob_nogather ob_ultra; do
  grep '^CHECK' "$OUT/$v.1.log" > "$OUT/$v.chk"
  test -s "$OUT/$v.chk" || { echo "no CHECK from $v"; exit 1; }
done
if diff -u "$OUT/ob_stock.chk" "$OUT/ob_nogather.chk" \
   && diff -u "$OUT/ob_stock.chk" "$OUT/ob_ultra.chk"; then
  echo "ORDER PARITY OK - all three produce identical sorted output"
else
  echo "ORDER PARITY FAIL"; exit 1
fi

python3 - "$OUT" "$RUNS" <<'PY'
import sys, statistics, glob, re, os
out, runs = sys.argv[1], int(sys.argv[2])
def med(v):
    d={}
    for f in glob.glob(os.path.join(out, v+'.[0-9]*.log')):
        for line in open(f):
            if line.startswith('RESULT'):
                p=line.split()
                d.setdefault(p[1],[]).append(float(p[-1]))
    return {k:statistics.median(x) for k,x in d.items()}
A,B,C = med('ob_stock'), med('ob_nogather'), med('ob_ultra')
print()
print(f"{'test':<6}{'A stock':>10}{'B nogather':>12}{'C ultra':>10}"
      f"{'C/A':>8}{'C/B':>8}{'B/A':>8}")
for k in sorted(A):
    a,b,c = A[k], B[k], C[k]
    print(f"{k:<6}{a:>10.3f}{b:>12.3f}{c:>10.3f}"
          f"{a/c:>8.2f}{b/c:>8.2f}{a/b:>8.2f}")
print()
print("C/A = prawdziwy zysk patcha vs upstream")
print("C/B = co widzialo CI (gather vs relink)")
print("B/A = jak bardzie 'optymistyczny' byl baseline CI (>1 = zanizone ilorazy)")
PY
