#!/bin/bash
# bench_musl_native.sh — benchmark na musl libc bez Dockera
#
# Pobiera musl-cross-make toolchain (x86_64-linux-musl-native),
# kompiluje statycznie stock i ultra, mierzy jak bench_linux.sh.
# Alternatywa dla Dockerfile.alpine gdy Docker jest niedostępny.
#
# Użycie (z katalogu Sqlite-Claude-Code/):
#   bash bench_musl_native.sh [--runs 3] [--out DIR]
#
# Wymaga: wget lub curl, tar, gcc (do bootstrap musl-gcc)
# Czas: ~3 min (pierwsze uruchomienie: ściąganie toolchain ~15 MB)

set -eu

RUNS=3
OUT=./_bench_musl
MUSL_DIR=/tmp/musl-toolchain

while [ $# -gt 0 ]; do
  case "$1" in
    --runs) RUNS=$2; shift 2;;
    --out)  OUT=$2;  shift 2;;
    *) echo "unknown arg: $1" >&2; exit 1;;
  esac
done

mkdir -p "$OUT" "$MUSL_DIR"

# ─── toolchain musl ────────────────────────────────────────────────────────
MUSL_GCC="$MUSL_DIR/bin/musl-gcc"

if [ ! -x "$MUSL_GCC" ]; then
  echo "=== pobieranie musl-cross toolchain ==="
  # musl-cross-make: static binary wrapper wokół systenowego gcc
  # (nie pełny cross-compiler — kompiluje x86_64 → x86_64-musl-static)
  MUSL_VER="1.2.5"
  MUSL_URL="https://musl.libc.org/releases/musl-${MUSL_VER}.tar.gz"

  cd /tmp
  wget -q "$MUSL_URL" -O musl.tar.gz || curl -sL "$MUSL_URL" -o musl.tar.gz
  tar xf musl.tar.gz
  cd "musl-${MUSL_VER}"
  ./configure --prefix="$MUSL_DIR" --disable-shared >/dev/null 2>&1
  make -j"$(nproc)" >/dev/null 2>&1
  make install >/dev/null 2>&1
  cd /tmp && rm -rf musl.tar.gz "musl-${MUSL_VER}"
  echo "musl zainstalowany: $($MUSL_GCC --version 2>&1 | head -1)"
fi

cd "$(dirname "$0")"  # Sqlite-Claude-Code/

STOCK_SRC=../sqlite3.c        # root = stock 3.53.3
ULTRA_SRC=./sqlite3.c         # patch Ultra
SHELL_SRC=./shell.c

STOCK_EXE="$OUT/sqlite3_stock_musl"
ULTRA_EXE="$OUT/sqlite3_ultra_musl"

CFLAGS="-O3 -DSQLITE_THREADSAFE=1 -DSQLITE_MAX_WORKER_THREADS=8 -DSQLITE_TEMP_STORE=2"

build_musl(){
  local src=$1 exe=$2 extra=${3:-}
  [ -x "$exe" ] && return 0
  echo "== build $(basename "$exe") (musl static) =="
  "$MUSL_GCC" $CFLAGS $extra "$src" "$SHELL_SRC" -o "$exe" \
      -static -lpthread -lm
  file "$exe" | grep -o "statically linked\|musl\|LSB" || true
}

build_musl "$STOCK_SRC" "$STOCK_EXE"
build_musl "$ULTRA_SRC" "$ULTRA_EXE" "-DULTRA_INT1_GATHER"

echo "stock: $("$STOCK_EXE" :memory: 'SELECT sqlite_version();')"
echo "ultra: $("$ULTRA_EXE" :memory: 'SELECT sqlite_version();')"

# Sanity: czy fast-path aktywny w ultra
echo "CREATE TABLE t(a INTEGER); \
      WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c WHERE x<3000) \
      INSERT INTO t SELECT x FROM c; \
      SELECT count(*) FROM (SELECT * FROM t ORDER BY a);" \
| ULTRA_TIMING=1 "$ULTRA_EXE" 2>&1 | grep -E "ultraC|3000"

# Używamy bench_linux.sh ze wskazaniem naszych binarek
echo
echo "╔══════════════════════════════════════════════════════════════════╗"
echo "║  SQLite Ultra — musl libc static (x86_64)                       ║"
echo "║  musl ${MUSL_VER}, gcc -O3 -static, 10M wierszy, mediany z ${RUNS} biegów   ║"
echo "╚══════════════════════════════════════════════════════════════════╝"

bash bench_linux.sh \
    --runs "$RUNS" \
    --stock-src "$STOCK_SRC" \
    --ultra-src "$ULTRA_SRC" \
    --out "$OUT" \
2>&1
