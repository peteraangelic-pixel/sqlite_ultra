#!/usr/bin/env python3
"""Verify scan semantics and compare two SQLite builds on the same SQL."""
import json
from pathlib import Path
import random
import statistics
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "benchmarks/sqlite-jsonb"))
import bench
import sqlite_api
from sqlite_api import DB


def parity(libraries, real):
    # Test byte boundaries, both JSON5 delimiters, and all byte values.
    probes = [doc.encode() for doc in real]
    for width in range(41):
        for byte in range(256):
            for delimiter in (b'"', b"'"):
                probes.append(delimiter + b"x" * width + bytes([byte]) + b"tail" + delimiter)
    for width in range(41):
        for suffix in (b"", b"\\", b"\\u0", b"\\u00e9", b"\\x3C", b"\\\r\n"):
            probes.append(b'"' + b"x" * width + suffix)
    randomizer = random.Random(42)
    for _ in range(2000):
        width = randomizer.randrange(7, 250)
        text = "".join(randomizer.choice("aéą😀'\\\r\x00") for _ in range(width))
        probes.append(json.dumps({"a": text}, ensure_ascii=randomizer.choice((False, True))).encode())

    def collect(lib):
        sqlite_api._lib = lib
        db = DB()
        query = db.prepare("""
            SELECT json_error_position(cast(?1 AS TEXT)), json_valid(cast(?1 AS TEXT),2),
                   CASE WHEN json_valid(cast(?1 AS TEXT),2)
                        THEN hex(jsonb(cast(?1 AS TEXT))) END
        """)
        result = []
        for doc in probes:
            query.bind((doc,))
            result.append(query.rows())
            assert query.reset() == sqlite_api.SQLITE_OK
        query.finalize()
        db.close()
        return result

    base, candidate = map(collect, libraries)
    for probe, before, after in zip(probes, base, candidate, strict=True):
        if before != after:
            raise AssertionError(f"mismatch for {probe!r}: {before!r} != {after!r}")
    return len(probes)


def load_tables(lib, rows):
    sqlite_api._lib = lib
    db = DB()
    for name, documents in rows.items():
        db.exec(f"CREATE TABLE {name}(doc TEXT); BEGIN")
        st = db.prepare(f"INSERT INTO {name} VALUES (?)")
        for doc in documents:
            st.bind((doc,))
            assert st.step() == sqlite_api.SQLITE_DONE
            assert st.reset() == sqlite_api.SQLITE_OK
        st.finalize()
        db.exec("COMMIT")
    db.exec("CREATE TABLE small_jsonb AS SELECT jsonb(doc) AS doc FROM small_wide")
    return db


def measure(libraries, real):
    rows = {name: list(generate()) for name, (generate, _) in bench.CORPORA.items()}
    rows.update({label: [doc] for label, doc in zip(("twitter", "citm"), real, strict=True)})
    databases = [load_tables(lib, rows) for lib in libraries]
    tasks = {
        "small_text": "SELECT sum(json_extract(doc,'$.id')) FROM small_wide",
        "small_jsonb": "SELECT sum(json_extract(doc,'$.id')) FROM small_jsonb",
        "medium_text": "SELECT sum(json_extract(doc,'$.meta.ver')) FROM medium_nested",
        "large_array": "SELECT sum(json_array_length(doc,'$.events')) FROM large_array",
        "escaped_unicode": "SELECT count(*) FROM escaped_unicode WHERE json_error_position(doc)=0",
        "huge_mixed": "SELECT sum(json_array_length(doc,'$.a')) FROM huge_doc",
        "twitter": "SELECT sum(length(jsonb(doc))) FROM twitter",
        "citm": "SELECT sum(length(jsonb(doc))) FROM citm",
    }

    def run(index, sql):
        sqlite_api._lib = libraries[index]
        return databases[index].scalar(sql)

    expected = {}
    for label, sql in tasks.items():
        before, after = [run(i, sql) for i in range(2)]
        if before != after:
            raise AssertionError(f"{label}: {before!r} != {after!r}")
        expected[label] = before
    result = {name: [] for name in tasks}
    names = list(tasks)
    for r in range(12):
        shift = r % len(names)
        for label in names[shift:] + names[:shift]:
            pair = [0, 0]
            for i in (0, 1) if r % 2 == 0 else (1, 0):
                start = time.perf_counter_ns()
                iterations = 0
                while True:
                    value = run(i, tasks[label])
                    iterations += 1
                    elapsed = time.perf_counter_ns() - start
                    if elapsed >= 75_000_000:
                        break
                pair[i] = elapsed / iterations
                assert value == expected[label], label
            result[label].append(pair)
    for i, db in enumerate(databases):
        sqlite_api._lib = libraries[i]
        db.close()
    return result


def main():
    if len(sys.argv) not in (6, 7) or (len(sys.argv) == 7 and sys.argv[6] != "--verify-only"):
        raise SystemExit("usage: verify_and_bench.py BASE_SO CANDIDATE_SO TWITTER CITM OUT [--verify-only]")
    paths = [Path(p).resolve() for p in sys.argv[1:6]]
    libraries = [sqlite_api.load(str(p)) for p in paths[:2]]
    versions = {lib.sqlite3_libversion() for lib in libraries}
    if len(versions) != 1 or not versions <= {b"3.53.4", b"3.51.1"}:
        raise ValueError(f"mismatched or unsupported SQLite versions: {versions}")
    assert libraries[0]._handle != libraries[1]._handle
    real = [p.read_text() for p in paths[2:4]]
    cases = parity(libraries, real)
    print(f"{cases} documents with identical validation, error positions and JSONB bytes", flush=True)
    if len(sys.argv) == 7:
        return
    samples = measure(libraries, real)
    paths[4].write_text(json.dumps({"parity_cases": cases, "samples_ns": samples}, indent=2) + "\n")
    for label, pairs in samples.items():
        saved = [100 * (1 - cand / base) for base, cand in pairs]
        iqr = statistics.quantiles(saved, n=4, method="inclusive")
        wins = sum(cand < base for base, cand in pairs)
        print(f"{label}: {statistics.median(saved):+.2f}% (IQR {iqr[2] - iqr[0]:.2f} pp), {wins}/{len(pairs)}")


if __name__ == "__main__":
    main()
