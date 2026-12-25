# SQLite JSONB benchmark suite

This directory contains the Python harness, raw results, captured output, and charts for a stock SQLite 3.53.4 JSON TEXT-versus-JSONB baseline. The original run used ARM64 Neoverse-N1 (6 vCPU), Linux, GCC 13.3, and Python 3.12. Results are machine-specific; treat them as a measured baseline, not a universal performance guarantee.

GitHub Actions validation on x86-64, including three independent AMD EPYC allocations and one Intel Xeon allocation, is documented in [`../../docs/sqlite-jsonb-x86-validation-2026-12-25.md`](../../docs/sqlite-jsonb-x86-validation-2026-12-25.md). Raw results and runner hardware are under `results/x86-github-actions-51756281543/`; the first Intel run is archived separately under `results/x86-github-actions-2026-12-25/`.

The suite tests aggregate-result parity and records timing for five JSON document corpora, key-position scaling, `json_each`/`jsonb_each`, path lookup/index strategies, storage and conversion cost, and multithreaded reads. The original measurements are in `results/results.json` and `results/reuse.json`; `results/run.log` captures the run output. Six PNGs under `charts/` are rendered from the results.

## Reproduce the baseline

Requirements: Linux, Python 3, GCC, `curl`, `unzip`, and the official SQLite 3.53.4 amalgamation. The amalgamation and compiled shared library are intentionally not checked in.

From this directory:

```sh
mkdir -p build
curl -fSLo build/sqlite-amalgamation-3530400.zip https://www.sqlite.org/2026/sqlite-amalgamation-3530400.zip
unzip -q build/sqlite-amalgamation-3530400.zip -d build
gcc -O2 -fPIC -shared -DSQLITE_THREADSAFE=1 -DSQLITE_DEFAULT_MEMSTATUS=0 \
    -DSQLITE_ENABLE_DBSTAT_VTAB -o build/libsqlite3-35304.so \
    build/sqlite-amalgamation-3530400/sqlite3.c -lm
python3 bench.py
python3 reuse.py
```

To regenerate charts, install `matplotlib` and `numpy` in your Python environment, then run:

```sh
python3 charts.py
```

`bench.py` and `reuse.py` overwrite the checked-in result JSON files when rerun. Inspect the `parity` fields before comparing timings. The ctypes wrapper currently targets a shared-library build named `libsqlite3-35304.so`; running on macOS or Windows requires adapting the library filename/build flags and the Linux-specific environment reporting.

## Files

- `bench.py`: scan, key-position, arrays, index-workaround, storage, and thread benchmarks.
- `reuse.py`: repeated JSON-function and parse/cache workarounds.
- `sqlite_api.py`: minimal SQLite ctypes wrapper.
- `charts.py`: chart generation from `results/results.json`.
- `results/`: raw measurements and captured console output.
- `charts/`: six PNG charts from the baseline.
