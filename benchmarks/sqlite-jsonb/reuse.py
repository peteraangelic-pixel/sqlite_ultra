#!/usr/bin/env python3
"""How much is lost when one query applies several JSON functions to the same
TEXT document (two parses per row), compared with parsing it to JSONB once
and with storing JSONB."""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sqlite_api
import bench
from sqlite_api import DB

sqlite_api.load(bench.SO)
docs = list(bench.gen_small_wide(100_000))
db = DB(":memory:")
db.exec("CREATE TABLE tt(doc TEXT); CREATE TABLE tb(doc BLOB)")
db.exec("BEGIN")
for d in docs:
    db.query("INSERT INTO tt VALUES(?)", (d,))
db.exec("INSERT INTO tb SELECT jsonb(doc) FROM tt; COMMIT")

FILTER = "json_extract(%s,'$.nested.x')>3 AND json_extract(%s,'$.price')>50"
Q = {
    "two json_extract on TEXT (2 parses/row)": "SELECT count(*) FROM tt WHERE " % () + FILTER % ("doc", "doc"),
    "jsonb(doc) once in subquery, then 2 lookups": "SELECT count(*) FROM (SELECT jsonb(doc) AS jd FROM tt) WHERE " + FILTER % ("jd", "jd"),
    "two lookups on JSONB column": "SELECT count(*) FROM tb WHERE " + FILTER % ("doc", "doc"),
    "four json_extract on TEXT (4 parses/row)":
        "SELECT count(*) FROM tt WHERE " + FILTER % ("doc", "doc") + " AND json_extract(doc,'$.id')%2=0 AND length(json_extract(doc,'$.name'))>3",
    "jsonb(doc) once in subquery, then 4 lookups":
        "SELECT count(*) FROM (SELECT jsonb(doc) AS jd FROM tt) WHERE " + FILTER % ("jd", "jd") + " AND json_extract(jd,'$.id')%2=0 AND length(json_extract(jd,'$.name'))>3",
}
out = {"n_docs": len(docs), "queries": []}
vals = {}
for label, sql in Q.items():
    best = float("inf"); val = None
    for _ in range(4):
        t0 = time.perf_counter(); val = db.scalar(sql); best = min(best, time.perf_counter() - t0)
    out["queries"].append({"label": label, "ms": round(best * 1000, 2), "value": val})
    vals.setdefault('four' if ('four' in label or '4 lookups' in label) else 'two', set()).add(val)
    print(f"  {label:46} {best * 1000:8.2f} ms  value={val}")
out["parity"] = all(len(v) == 1 for v in vals.values())
print("  parity:", out["parity"])
with open(os.path.join(bench.OUT, "reuse.json"), "w") as f:
    json.dump(out, f, indent=1)
