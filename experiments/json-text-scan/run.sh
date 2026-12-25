#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$root/../.." && pwd)
twitter=$(realpath "$1")
citm=$(realpath "$2")
parent=$(realpath -m "$3")
mkdir -p "$parent"
out=$(mktemp -d "$parent/sqlite-json.XXXXXX")
printf 'out=%s\n' "$out"

printf '%s  %s\n' \
    30721e496a8d73cfc50658923c34eb2c0fbe15ee6835005e43ee624d8dedf200 "$twitter" \
    a73e7a883f6ea8de113dff59702975e60119b4b58d451d518a929f31c92e2059 "$citm" |
    sha256sum --check
if [[ "${4:-stock}" == ultra ]]; then
    source="$repo/Sqlite - Claude Code/Best/sqlite3.c"
elif [[ "${4:-stock}" == stock ]]; then
    curl -fsSL https://www.sqlite.org/2026/sqlite-amalgamation-3530400.zip -o "$out/stock.zip"
    printf '%s  %s\n' 1e71ddf93849c6a6ecf58b827c0692073d2dd7ee40196158068f7b29f422e87d "$out/stock.zip" |
        sha256sum --check
    unzip -q "$out/stock.zip" -d "$out"
    source="$out/sqlite-amalgamation-3530400/sqlite3.c"
else
    printf '%s\n' 'Expected stock or ultra as build source.' >&2
    exit 2
fi
cc=${CC:-gcc}
cpu=$(awk '/^Cpus_allowed_list:/{split($2, cpus, /[,-]/); print cpus[1]}' /proc/self/status)
flags=(-O2 -fPIC -shared -DSQLITE_THREADSAFE=1 -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_ENABLE_DBSTAT_VTAB)
link_flags=(-Wl,-z,defs -lm)
if [[ "${4:-stock}" == ultra ]]; then
    flags+=(-D_GNU_SOURCE)
    mkdir -p "$out/rust"
    cp "$repo/Cargo.toml" "$repo/Cargo.lock" "$out/rust/"
    cp "$repo/Sqlite - Claude Code/Best/lib.rs" "$out/rust/lib.rs"
    RUSTFLAGS="-C relocation-model=pic" cargo build --release --locked \
        --manifest-path "$out/rust/Cargo.toml" --target-dir "$out/rust/target"
    link_flags=("$out/rust/target/release/libsqlite_ultra.a" -Wl,-z,defs -ldl -lpthread -lm)
fi
{
    "$cc" --version
    lscpu
    printf 'pinned_cpu=%s\n' "$cpu"
    printf 'flag=%s\n' "${flags[@]}"
    sha256sum "$source" "$root/sqlite-3.53.4.patch"
} > "$out/environment.txt"
cp "$source" "$out/sqlite3.c"
patch --batch --forward -d "$out" -p1 < "$root/sqlite-3.53.4.patch"
"$cc" "${flags[@]}" -o "$out/libbase.so" "$source" "${link_flags[@]}"
"$cc" "${flags[@]}" -o "$out/libcandidate.so" "$out/sqlite3.c" "${link_flags[@]}"
PYTHONDONTWRITEBYTECODE=1 taskset -c "$cpu" python3 "$root/verify_and_bench.py" \
    "$out/libbase.so" "$out/libcandidate.so" "$twitter" "$citm" "$out/samples.json" |
    tee "$out/summary.txt"
