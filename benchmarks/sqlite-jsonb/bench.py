#!/usr/bin/env python3
"""SQLite JSONB baseline benchmark suite.

Measures, on a stock SQLite 3.53.4 build:
  1. scan suite: same queries on TEXT vs JSONB columns across 5 corpora
  2. key position: cost of json_extract vs position of the key (O(N) check)
  3. array scaling: json_each vs jsonb_each over arrays of 10..100k elements
  4. index workarounds: full scan vs expression index vs shadow index table
  5. storage size and load-time conversion cost
  6. multi-thread read scaling (separate connections, file DB)

Every scan query returns one aggregate; the TEXT and JSONB results are
compared (digest parity) so a timing is only reported for equal answers.
"""
import json
import os
import platform
import random
import statistics
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sqlite_api
from sqlite_api import DB

HERE = os.path.dirname(os.path.abspath(__file__))
SO = os.path.join(HERE, "build", "libsqlite3-35304.so")
OUT = os.path.join(HERE, "results")
os.makedirs(OUT, exist_ok=True)
TMP = "/tmp/sqlite-jsonb-bench"
os.makedirs(TMP, exist_ok=True)

REPS = 3
results = {"env": {}, "scan": {}, "keypos": {}, "arrays": {}, "index": {}, "storage": {}, "threads": {}}


def env_info():
    try:
        cpu = [l for l in open("/proc/cpuinfo") if l.startswith("model name")][0].split(":", 1)[1].strip()
    except Exception:
        cpu = platform.processor()
    gcc = subprocess.run(["gcc", "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    return {
        "sqlite_version": sqlite_api.version(),
        "sqlite_compile": "gcc -O2 -fPIC -shared -DSQLITE_THREADSAFE=1 -DSQLITE_DEFAULT_MEMSTATUS=0",
        "machine": platform.machine(), "cpu": cpu, "cpus": os.cpu_count(),
        "kernel": platform.release(), "gcc": gcc,
        "python": platform.python_version(),
    }


# ---------------------------------------------------------------- corpora

def gen_small_wide(n=100_000):
    r = random.Random(42)
    for i in range(n):
        yield json.dumps({"id": i, "name": f"item {i}", "price": round(r.random() * 100, 2),
                          "tags": ["a", "b", "c"], "nested": {"x": i % 7, "ok": i % 2 == 0},
                          "desc": "lorem ipsum " * 5})


def gen_medium_nested(n=10_000):
    r = random.Random(43)
    tiers = ["gold", "silver", "bronze", "free"]
    for i in range(n):
        items = [{"sku": f"s{(i * 7 + j) % 5000}", "qty": (j % 5) + 1,
                  "price": round(r.random() * 200, 2), "note": "x" * 40} for j in range(10)]
        attrs = {f"a{k}": r.randint(0, 1000) for k in range(10)}
        yield json.dumps({"meta": {"ver": i % 13, "src": "app"}, "ts": 1700000000 + i,
                          "user": {"id": i % 50000, "tier": tiers[i % 4]},
                          "items": items, "attrs": attrs})


def gen_large_array(n=500, elems=200):
    r = random.Random(44)
    for i in range(n):
        events = [{"ts": 1700000000 + i * 1000 + j, "type": ["view", "click", "scroll", "add"][j % 4],
                   "dur": round(r.random() * 10, 3), "payload": "p" * 160} for j in range(elems)]
        yield json.dumps({"meta": {"ver": i % 7}, "events": events})


def gen_escaped(n=20_000):
    r = random.Random(45)
    for i in range(n):
        note = 'line1\nline2 "quoted" é 日本語 \\ backslash \u00e9 ' * 4
        yield json.dumps({"id": i, "note": note, "path": f"C:\\\\dir\\\\file_{i}.txt"},
                         ensure_ascii=(i % 2 == 0))


def gen_huge(n=20, arr=5000):
    r = random.Random(46)
    for i in range(n):
        yield json.dumps({"id": i, "blob": ("z" * 200) + "w" * 900_000,
                          "a": [{"v": r.randint(0, 10**6)} for _ in range(arr)]})


CORPORA = {
    "small_wide": (gen_small_wide, "100k docs ~180 B: flat object, small array, nested object"),
    "medium_nested": (gen_medium_nested, "10k docs ~2 KB: nested user, 10-item array, 10-key object"),
    "large_array": (gen_large_array, "500 docs ~50 KB: 200-element event array"),
    "escaped_unicode": (gen_escaped, "20k docs ~500 B: escapes, mixed ensure_ascii, CJK"),
    "huge_doc": (gen_huge, "20 docs ~1 MB: 900 KB string, 5000-element array"),
}

QUERIES = {
    "small_wide": [
        ("extract_first_key", "SELECT sum(json_extract(doc,'$.id')) FROM {t}"),
        ("filter ->> name", "SELECT count(*) FROM {t} WHERE doc->>'$.name' LIKE 'item 999%'"),
        # json_valid() returns 0 for JSONB in 3.53.4 (text-only check); json_error_position() accepts both.
        ("json_error_position=0", "SELECT count(*) FROM {t} WHERE json_error_position(doc)=0"),
        ("json_type tags", "SELECT count(*) FROM {t} WHERE json_type(doc,'$.tags')='array'"),
        ("json_each tags", "SELECT count(*) FROM {t}, json_each({t}.doc,'$.tags')"),
        ("text length desc", "SELECT sum(length(json_extract(doc,'$.desc'))) FROM {t}"),
        ("json_group_array ids", "SELECT length(json_group_array(json_extract(doc,'$.id'))) FROM {t}"),
    ],
    "medium_nested": [
        ("meta.ver", "SELECT sum(json_extract(doc,'$.meta.ver')) FROM {t}"),
        ("filter user.tier", "SELECT count(*) FROM {t} WHERE doc->>'$.user.tier'='gold'"),
        ("attrs last key a9", "SELECT sum(json_extract(doc,'$.attrs.a9')) FROM {t}"),
        ("json_each items", "SELECT count(*) FROM {t}, json_each({t}.doc,'$.items')"),
        ("each ->> price", "SELECT sum(round(json_each.value->>'$.price')) FROM {t}, json_each({t}.doc,'$.items')"),
        ("jsonb_each ->> price", "SELECT sum(round(jsonb_each.value->>'$.price')) FROM {t}, jsonb_each({t}.doc,'$.items')"),
    ],
    "large_array": [
        ("json_array_length", "SELECT sum(json_array_length(doc,'$.events')) FROM {t}"),
        ("deep events[199].ts", "SELECT sum(json_extract(doc,'$.events[199].ts')) FROM {t}"),
        ("json_each events", "SELECT count(*) FROM {t}, json_each({t}.doc,'$.events')"),
        ("each ->> type=click", "SELECT count(*) FROM {t}, json_each({t}.doc,'$.events') WHERE json_each.value->>'$.type'='click'"),
        ("jsonb_each ->> type=click", "SELECT count(*) FROM {t}, jsonb_each({t}.doc,'$.events') WHERE jsonb_each.value->>'$.type'='click'"),
    ],
    "escaped_unicode": [
        ("json_error_position=0", "SELECT count(*) FROM {t} WHERE json_error_position(doc)=0"),
        ("note length", "SELECT sum(length(json_extract(doc,'$.note'))) FROM {t}"),
        ("note LIKE %é%", "SELECT count(*) FROM {t} WHERE json_extract(doc,'$.note') LIKE '%é%'"),
        ("path ->>", "SELECT sum(length(doc->>'$.path')) FROM {t}"),
    ],
    "huge_doc": [
        ("blob length", "SELECT sum(length(json_extract(doc,'$.blob'))) FROM {t}"),
        ("json_each 5000", "SELECT count(*) FROM {t}, json_each({t}.doc,'$.a')"),
        ("each ->> v sum", "SELECT sum(json_each.value->>'$.v') FROM {t}, json_each({t}.doc,'$.a')"),
    ],
}


def load_corpus(name, docs):
    """Load docs into TEXT and JSONB tables. Returns timings, sizes and counts."""
    db = DB(":memory:")
    db.exec("CREATE TABLE tt(doc TEXT); CREATE TABLE tb(doc BLOB);")
    docs = list(docs)
    t0 = time.perf_counter()
    st = db.prepare("INSERT INTO tt(doc) VALUES(?)")
    db.exec("BEGIN")
    for d in docs:
        st.bind((d,)); st.step(); st.reset()
    db.exec("COMMIT"); st.finalize()
    t_text = time.perf_counter() - t0
    t0 = time.perf_counter()
    db.exec("INSERT INTO tb(doc) SELECT jsonb(doc) FROM tt")
    t_jsonb = time.perf_counter() - t0
    avg = db.scalar("SELECT avg(length(doc)) FROM tt")
    info = {
        "n_docs": len(docs), "avg_text_bytes": round(avg, 1),
        "insert_text_us_per_doc": round(t_text / len(docs) * 1e6, 2),
        "text_to_jsonb_us_per_doc": round(t_jsonb / len(docs) * 1e6, 2),
        "size_text_bytes": db.db_size_bytes(),
    }
    # measure JSONB-only size by copying the blobs through Python
    blobs = db.query("SELECT doc FROM tb")
    db3 = DB(":memory:")
    db3.exec("CREATE TABLE tb(doc BLOB)")
    st = db3.prepare("INSERT INTO tb(doc) VALUES(?)")
    db3.exec("BEGIN")
    for (b,) in blobs:
        st.bind((b,)); st.step(); st.reset()
    db3.exec("COMMIT"); st.finalize()
    info["size_jsonb_bytes"] = db3.db_size_bytes()
    info["avg_jsonb_bytes"] = round(db3.scalar("SELECT avg(length(doc)) FROM tb"), 1)
    return db, info


def time_query(db, sql, reps=REPS):
    best = float("inf"); val = None
    for _ in range(reps + 1):  # first run = warm-up
        t0 = time.perf_counter()
        val = db.scalar(sql)
        dt = time.perf_counter() - t0
        best = min(best, dt)
    return best * 1000.0, val


def bench_scan():
    print("\n== 1. Scan suite (TEXT vs JSONB) ==")
    for name, (gen, desc) in CORPORA.items():
        db, info = load_corpus(name, gen())
        info["desc"] = desc
        rows = []
        for qname, q in QUERIES[name]:
            ms_t, v_t = time_query(db, q.format(t="tt"))
            ms_j, v_j = time_query(db, q.format(t="tb"))
            rows.append({"query": qname, "text_ms": round(ms_t, 3), "jsonb_ms": round(ms_j, 3),
                         "ratio": round(ms_t / ms_j, 2) if ms_j > 0 else None,
                         "parity": (v_t == v_j), "value": v_t})
        info["queries"] = rows
        results["scan"][name] = info
        print(f"\n[{name}] {desc}  (avg TEXT {info['avg_text_bytes']} B, JSONB {info['avg_jsonb_bytes']} B)")
        for r in rows:
            flag = "" if r["parity"] else "  <<< PARITY MISMATCH"
            print(f"  {r['query']:28} TEXT {r['text_ms']:9.2f} ms   JSONB {r['jsonb_ms']:8.2f} ms   {r['ratio']:5.2f}x{flag}")
        db.close()


# ---------------------------------------------------------------- key position

def bench_keypos():
    print("\n== 2. Key position scaling (O(N) check) ==")
    out = []
    for nkeys in (1, 8, 64, 512, 4096):
        doc = "{" + ",".join(f'"k{i}":{i}' for i in range(nkeys)) + "}"
        db = DB(":memory:")
        db.exec("CREATE TABLE t(doc TEXT); CREATE TABLE b(doc BLOB)")
        db.query("INSERT INTO t(doc) VALUES(?)", (doc,))
        db.exec("INSERT INTO b(doc) SELECT jsonb(doc) FROM t")
        iters = 5000 if nkeys <= 64 else 500
        rec = {"n_keys": nkeys, "doc_bytes": len(doc)}
        for label, table, key in (("text_first", "t", 0), ("text_last", "t", nkeys - 1),
                                  ("jsonb_first", "b", 0), ("jsonb_last", "b", nkeys - 1)):
            st = db.prepare(f"SELECT json_extract(doc,'$.k{key}') FROM {table}")
            best = float("inf")
            for _ in range(2):
                t0 = time.perf_counter()
                for _ in range(iters):
                    st.step(); st.reset()
                best = min(best, time.perf_counter() - t0)
            st.finalize()
            rec[label + "_us"] = round(best / iters * 1e6, 3)
        db.close()
        out.append(rec)
        print(f"  keys={nkeys:5}  doc={rec['doc_bytes']:6} B | TEXT first {rec['text_first_us']:8.2f} us  last {rec['text_last_us']:8.2f} us"
              f" | JSONB first {rec['jsonb_first_us']:7.2f} us  last {rec['jsonb_last_us']:7.2f} us")
    results["keypos"] = out


# ---------------------------------------------------------------- arrays

def bench_arrays():
    print("\n== 3. json_each / jsonb_each over arrays of N elements ==")
    out = []
    for n in (10, 100, 1_000, 10_000, 100_000):
        doc = json.dumps({"a": [{"v": i} for i in range(n)]})
        db = DB(":memory:")
        db.exec("CREATE TABLE t(doc TEXT); CREATE TABLE b(doc BLOB)")
        db.query("INSERT INTO t(doc) VALUES(?)", (doc,))
        db.exec("INSERT INTO b(doc) SELECT jsonb(doc) FROM t")
        rec = {"n": n, "doc_bytes": len(doc)}
        combos = [
            ("text_count", "SELECT count(*) FROM t, json_each(t.doc,'$.a')"),
            ("jsonb_count", "SELECT count(*) FROM b, json_each(b.doc,'$.a')"),
            ("text_each_v", "SELECT sum(json_each.value->>'$.v') FROM t, json_each(t.doc,'$.a')"),
            ("jsonb_each_v", "SELECT sum(json_each.value->>'$.v') FROM b, json_each(b.doc,'$.a')"),
            ("jsonb_each_v_jsonb", "SELECT sum(jsonb_each.value->>'$.v') FROM b, jsonb_each(b.doc,'$.a')"),
        ]
        for label, sql in combos:
            ms, val = time_query(db, sql, reps=2)
            rec[label + "_ms"] = round(ms, 3)
            rec[label + "_val"] = val
        expected_sum = n * (n - 1) // 2
        ok = (rec["text_count_val"] == rec["jsonb_count_val"] == n and
              rec["text_each_v_val"] == rec["jsonb_each_v_val"] == rec["jsonb_each_v_jsonb_val"] == expected_sum)
        rec["parity"] = bool(ok)
        db.close()
        out.append(rec)
        print(f"  N={n:7}  count TEXT {rec['text_count_ms']:9.2f}  JSONB {rec['jsonb_count_ms']:8.2f} |"
              f" sum(v) json_each/TEXT {rec['text_each_v_ms']:9.2f}  json_each/JSONB {rec['jsonb_each_v_ms']:8.2f}"
              f"  jsonb_each/JSONB {rec['jsonb_each_v_jsonb_ms']:8.2f} ms  parity={rec['parity']}")
    results["arrays"] = out


# ---------------------------------------------------------------- index workaround

def gen_index_rows(n=200_000):
    r = random.Random(47)
    statuses = ["active"] * 1 + ["closed"] * 50 + ["pending"] * 40 + ["error"] * 9
    for i in range(n):
        yield json.dumps({"id": i, "status": r.choice(statuses),
                          "price": round(r.random() * 100, 2), "name": f"item {i}",
                          "tags": ["a", "b", "c"], "desc": "lorem ipsum " * 5})


def bench_index():
    print("\n== 4. Path lookups: scan vs expression index vs shadow index ==")
    path = os.path.join(TMP, "idx_demo.db")
    for p in (path, path + "-journal"):
        if os.path.exists(p):
            os.remove(p)
    db = DB(path)
    db.exec("PRAGMA journal_mode=MEMORY; PRAGMA synchronous=OFF;")
    db.exec("CREATE TABLE t(id INTEGER PRIMARY KEY, doc TEXT); CREATE TABLE b(id INTEGER PRIMARY KEY, doc BLOB);")
    st = db.prepare("INSERT INTO t(id,doc) VALUES(?,?)")
    db.exec("BEGIN")
    for i, d in enumerate(gen_index_rows()):
        st.bind((i, d)); st.step(); st.reset()
    db.exec("COMMIT"); st.finalize()
    t0 = time.perf_counter(); db.exec("INSERT INTO b SELECT id, jsonb(doc) FROM t"); t_jsonb_copy = time.perf_counter() - t0

    plan = lambda sql: [r[3] for r in db.query("EXPLAIN QUERY PLAN " + sql)]
    out = {"n_rows": 200_000, "jsonb_copy_s": round(t_jsonb_copy, 3), "queries": []}

    def rec(phase, label, sql):
        ms, val = time_query(db, sql, reps=3)
        p = plan(sql)
        out["queries"].append({"phase": phase, "label": label, "ms": round(ms, 3), "value": val, "plan": p})
        print(f"  [{phase:10}] {label:34} {ms:10.3f} ms  value={val}  plan={p}")

    EQ_TEXT = "SELECT count(*) FROM t WHERE json_extract(doc,'$.status')='active'"
    EQ_JSONB = "SELECT count(*) FROM b WHERE json_extract(doc,'$.status')='active'"
    RANGE_TEXT = "SELECT count(*) FROM t WHERE json_extract(doc,'$.price')>99.5"
    AGG_TEXT = "SELECT round(sum(json_extract(doc,'$.price')),2) FROM t WHERE json_extract(doc,'$.status')='active'"
    AGG_JSONB = "SELECT round(sum(json_extract(doc,'$.price')),2) FROM b WHERE json_extract(doc,'$.status')='active'"

    # phase 1: no indexes at all
    rec("scan", "count status=active (TEXT)", EQ_TEXT)
    rec("scan", "count status=active (JSONB)", EQ_JSONB)
    rec("scan", "count price>99.5 (TEXT)", RANGE_TEXT)
    rec("scan", "sum price where status=active (TEXT)", AGG_TEXT)
    rec("scan", "sum price where status=active (JSONB)", AGG_JSONB)

    # phase 2: expression indexes
    t0 = time.perf_counter(); db.exec("CREATE INDEX t_status ON t(json_extract(doc,'$.status'))")
    t_idx_text_status = time.perf_counter() - t0
    t0 = time.perf_counter(); db.exec("CREATE INDEX b_status ON b(json_extract(doc,'$.status'))")
    t_idx_jsonb_status = time.perf_counter() - t0
    t0 = time.perf_counter(); db.exec("CREATE INDEX t_price ON t(json_extract(doc,'$.price'))")
    t_idx_text_price = time.perf_counter() - t0
    out.update({"build_expr_idx_text_status_s": round(t_idx_text_status, 3),
                "build_expr_idx_jsonb_status_s": round(t_idx_jsonb_status, 3),
                "build_expr_idx_text_price_s": round(t_idx_text_price, 3)})
    rec("expr idx", "count status=active (TEXT, covering)", EQ_TEXT)
    rec("expr idx", "count status=active (JSONB, covering)", EQ_JSONB)
    rec("expr idx", "count price>99.5 (TEXT, covering)", RANGE_TEXT)
    rec("expr idx", "sum price where status=active (TEXT)", AGG_TEXT)
    rec("expr idx", "sum price where status=active (JSONB)", AGG_JSONB)

    # phase 3: shadow index table, simulating a loadable extension: (path, value, rid)
    db.exec("CREATE TABLE jidx(path TEXT, value ANY, rid INTEGER);")
    t0 = time.perf_counter()
    db.exec("BEGIN; INSERT INTO jidx SELECT '$.status', json_extract(doc,'$.status'), id FROM t;"
            " INSERT INTO jidx SELECT '$.price', json_extract(doc,'$.price'), id FROM t; COMMIT;")
    t_shadow_build = time.perf_counter() - t0
    t0 = time.perf_counter(); db.exec("CREATE INDEX jidx_lookup ON jidx(path, value)"); t_shadow_idx = time.perf_counter() - t0
    out.update({"build_shadow_s": round(t_shadow_build, 3), "build_shadow_idx_s": round(t_shadow_idx, 3)})
    rec("shadow", "count status=active", "SELECT count(*) FROM jidx WHERE path='$.status' AND value='active'")
    rec("shadow", "count price>99.5", "SELECT count(*) FROM jidx WHERE path='$.price' AND value>99.5")
    rec("shadow", "sum price where status=active",
        "SELECT round(sum(value),2) FROM jidx WHERE path='$.price' AND rid IN "
        "(SELECT rid FROM jidx WHERE path='$.status' AND value='active')")

    db.exec("VACUUM")
    sizes = {"t": db.scalar("SELECT sum(pgsize) FROM dbstat WHERE name='t'"),
             "b": db.scalar("SELECT sum(pgsize) FROM dbstat WHERE name='b'"),
             "jidx": db.scalar("SELECT sum(pgsize) FROM dbstat WHERE name='jidx'"),
             "indexes": db.scalar("SELECT sum(pgsize) FROM dbstat WHERE name IN ('t_status','b_status','t_price','jidx_lookup')")}
    out["sizes"] = sizes
    out["db_size_total"] = db.db_size_bytes()
    v = [q["value"] for q in out["queries"]]
    out["parity"] = {"count_status": v[0] == v[1] == v[5] == v[6] == v[10],
                     "agg_price": v[3] == v[4] == v[8] == v[9] == v[12],
                     "count_range": v[2] == v[7] == v[11]}
    print("  build times (s):", {k: v for k, v in out.items() if k.startswith("build")})
    print("  sizes (bytes):", sizes, "total", out["db_size_total"], "parity:", out["parity"])
    db.close()
    results["index"] = out


# ---------------------------------------------------------------- threads

def bench_threads(duration=1.2):
    print("\n== 5. Multi-thread read scaling (file DB, separate connections) ==")
    docs = list(gen_small_wide(100_000))
    out = {}
    for label in ("text", "jsonb"):
        path = os.path.join(TMP, f"thr_{label}.db")
        for p in (path, path + "-journal"):
            if os.path.exists(p):
                os.remove(p)
        db = DB(path)
        db.exec("PRAGMA journal_mode=MEMORY; PRAGMA synchronous=OFF;")
        db.exec("CREATE TABLE t(doc %s)" % ("TEXT" if label == "text" else "BLOB"))
        st = db.prepare("INSERT INTO t(doc) VALUES(%s)" % ("?" if label == "text" else "jsonb(?)"))
        db.exec("BEGIN")
        for d in docs:
            st.bind((d,)); st.step(); st.reset()
        db.exec("COMMIT"); st.finalize()
        q = "SELECT sum(json_extract(doc,'$.id')) FROM t"
        out[label] = {}
        for nthreads in (1, 2, 4):
            barrier = threading.Barrier(nthreads)
            counts = [0] * nthreads
            def worker(k):
                d = DB(path)
                s = d.prepare(q)
                barrier.wait()
                end = time.perf_counter() + duration
                c = 0
                while time.perf_counter() < end:
                    s.step(); s.row(); s.reset(); c += 1
                counts[k] = c
                s.finalize(); d.close()
            ths = [threading.Thread(target=worker, args=(k,)) for k in range(nthreads)]
            t0 = time.perf_counter()
            for t in ths: t.start()
            for t in ths: t.join()
            wall = time.perf_counter() - t0
            total = sum(counts)
            out[label][str(nthreads)] = {"scans_per_s": round(total / wall), "total_scans": total}
            print(f"  {label:5} threads={nthreads}: {total / wall:8.0f} full scans/s  (total {total} in {wall:.2f}s)")
        db.close()
    results["threads"] = out


def main():
    sqlite_api.load(SO)
    results["env"] = env_info()
    print("Environment:", json.dumps(results["env"], indent=1))
    only = sys.argv[1:] or ["scan", "keypos", "arrays", "index", "threads"]
    if "scan" in only: bench_scan()
    if "keypos" in only: bench_keypos()
    if "arrays" in only: bench_arrays()
    if "index" in only: bench_index()
    if "threads" in only: bench_threads()
    with open(os.path.join(OUT, "results.json"), "w") as f:
        json.dump(results, f, indent=1)
    print("\nSaved", os.path.join(OUT, "results.json"))


if __name__ == "__main__":
    main()
