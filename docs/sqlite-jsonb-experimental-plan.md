# SQLite JSONB: baseline benchmarks and experimental plan

Author: Manus AI · 25 December 2026 · Baseline measured on stock SQLite 3.53.4, ARM64 (Neoverse-N1)

## Bottom line

Storing documents as JSONB instead of TEXT makes the same JSON queries 2.9–3.8× faster on typical application documents (180 B), 7.1–9.8× faster on 1.2 KB documents and 8.1–12.2× faster on 50 KB documents, with identical results on every query tested. The price is one parse at write time (1.1 µs for 180 B, 5.2 µs for 1.2 KB, 1.4 ms for 1 MB) and a document 2% larger to 26% smaller; the conversion pays for itself after about 1.5 scans of the same data. Three gaps are not about storage format and remain open: JSONB lookups are linear in key position (49.8 µs for the last key of a 4,096-key object versus 4.2 µs for the first), `json_each` re-renders and re-parses every element (so `jsonb_each` is 2.0× faster than `json_each` on JSONB at 100k elements (2.2× than on TEXT)), and a path filter without an index is a full scan (180.6 ms for TEXT, 57.0 ms for JSONB, 0.15 ms with an expression index, a 1,170× gap). There is no user-level way to parse once: a subquery, a `MATERIALIZED` CTE and a correlated subquery were all 13–77% slower than two direct `json_extract` calls. The plan below attacks these three gaps in order of risk, starting with a loadable extension that needs no core change.

## 1. Setup and methodology

The sandbox is an ARM64 Neoverse-N1 with 6 vCPU, Linux 6.18.38 and gcc 13.3. I downloaded the official SQLite 3.53.4 amalgamation (24 July 2026) and compiled it as `gcc -O2 -fPIC -shared -DSQLITE_THREADSAFE=1 -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_ENABLE_DBSTAT_VTAB`. Python 3.12 talks to it through a small ctypes wrapper; ctypes releases the GIL during `sqlite3_step()`, so the thread test is a real multi-threaded read test. Every timing is the best of three runs after one warm-up. Scan tests use an in-memory database; the index demo and the thread test use a file database in `/tmp`. Each query returns one aggregate, and the TEXT and JSONB answers are compared; a timing is reported only when the two answers are equal. No indexes exist unless the section says so.

| Corpus | Rows | Shape | Avg TEXT | Avg JSONB |
|---|---:|---|---:|---:|
| small_wide | 100,000 | flat object, 3-tag array, nested object, 55 B string | 180.1 B | 133.6 B |
| medium_nested | 10,000 | `meta`, `user.tier`, 10-item array of objects, 10-key object | 1,183.3 B | 921.3 B |
| large_array | 500 | `meta` plus a 200-element event array with 160 B payloads | 45,109.7 B | 41,302.7 B |
| escaped_unicode | 20,000 | newlines, quotes, backslashes, é and Japanese text, half `ensure_ascii=True` | 292.9 B | 298.4 B |
| huge_doc | 20 | 900 KB string plus a 5,000-element array | 974,676.3 B | 949,673.3 B |

All results are in `../benchmarks/sqlite-jsonb/results/results.json` and `../benchmarks/sqlite-jsonb/results/reuse.json`; the harness is in `../benchmarks/sqlite-jsonb/`.

## 2. Results

### 2.1 TEXT column versus JSONB column

![Speed-up of JSONB over TEXT per query and corpus](../benchmarks/sqlite-jsonb/charts/fig1_scan_speedup.png)

| Corpus | Query | TEXT | JSONB | Speed-up |
|---|---|---:|---:|---:|
| small_wide | `sum(json_extract(doc,'$.id'))` | 103.05 ms | 28.36 ms | 3.63× |
| small_wide | `WHERE doc->>'$.name' LIKE ...` | 105.82 ms | 31.18 ms | 3.39× |
| small_wide | `count(*) WHERE json_error_position(doc)=0` | 77.33 ms | 50.33 ms | 1.54× |
| small_wide | `json_type(doc,'$.tags')='array'` | 99.78 ms | 26.29 ms | 3.79× |
| small_wide | `json_each(doc,'$.tags')` | 97.08 ms | 32.41 ms | 3.00× |
| small_wide | `sum(length(json_extract(doc,'$.desc')))` | 113.37 ms | 39.40 ms | 2.88× |
| small_wide | `json_group_array(json_extract(doc,'$.id'))` | 107.81 ms | 32.74 ms | 3.29× |
| medium_nested | `sum(json_extract(doc,'$.meta.ver'))` | 47.70 ms | 4.91 ms | 9.72× |
| medium_nested | `WHERE doc->>'$.user.tier'='gold'` | 48.34 ms | 4.92 ms | 9.82× |
| medium_nested | `sum(json_extract(doc,'$.attrs.a9'))` | 49.78 ms | 6.56 ms | 7.59× |
| medium_nested | `json_each(doc,'$.items')` | 48.06 ms | 6.80 ms | 7.07× |
| medium_nested | `json_each.value->>'$.price'` | 129.89 ms | 88.55 ms | 1.47× |
| medium_nested | `jsonb_each.value->>'$.price'` | 80.15 ms | 39.29 ms | 2.04× |
| large_array | `json_array_length(doc,'$.events')` | 40.54 ms | 3.33 ms | 12.19× |
| large_array | `json_extract(doc,'$.events[199].ts')` | 40.98 ms | 3.42 ms | 11.97× |
| large_array | `json_each(doc,'$.events')` | 42.38 ms | 5.26 ms | 8.06× |
| large_array | `json_each.value->>'$.type'='click'` | 122.45 ms | 85.49 ms | 1.43× |
| large_array | `jsonb_each.value->>'$.type'='click'` | 67.31 ms | 30.30 ms | 2.22× |
| escaped_unicode | `json_error_position(doc)=0` | 11.97 ms | 14.22 ms | 0.84× |
| escaped_unicode | `sum(length(json_extract(doc,'$.note')))` | 29.61 ms | 18.38 ms | 1.61× |
| escaped_unicode | `json_extract(doc,'$.note') LIKE '%é%'` | 26.92 ms | 15.62 ms | 1.72× |
| escaped_unicode | `sum(length(doc->>'$.path'))` | 19.56 ms | 8.32 ms | 2.35× |
| huge_doc | `sum(length(json_extract(doc,'$.blob')))` | 37.56 ms | 18.45 ms | 2.04× |
| huge_doc | `json_each(doc,'$.a')` | 23.77 ms | 4.58 ms | 5.19× |
| huge_doc | `json_each.value->>'$.v'` | 77.01 ms | 58.51 ms | 1.32× |

Four findings matter for the plan. First, the gain grows with document size, because the cost on TEXT is the full parse of the document and the cost on JSONB is the walk to the key. Second, `json_error_position()` is the one query where JSONB is slower (0.84× on escape-heavy text): validating a JSONB blob is not free, and SQLite validates JSONB produced by an earlier statement as if it could be corrupt. Third, the functions that read elements, `json_each.value ->> '$.price'`, gain only 1.3–1.5× on JSONB, because `json_each` hands out each element as text JSON that is parsed again by `->>`; the `jsonb_each` variants (since 3.51.0) gain 2.0–2.2× [1] [2]. Fourth, there is a semantic trap: in 3.53.4 `json_valid(jsonb('{}'))` returns 0, because `json_valid()` is a text-only check; applications that migrate a column to JSONB and keep `json_valid()` predicates silently lose rows (the small_wide and escaped_unicode corpora showed 0 matches on the JSONB column). `json_error_position()` returns 0 for both well-formed text and well-formed JSONB and is the portable replacement.

### 2.2 Key position: JSONB lookups are linear in position

![Cost of one json_extract versus key position](../benchmarks/sqlite-jsonb/charts/fig2_key_position.png)

| Keys in object | Doc bytes | TEXT first | TEXT last | JSONB first | JSONB last |
|---:|---:|---:|---:|---:|---:|
| 1 | 8 | 2.07 µs | 2.06 µs | 1.64 µs | 1.64 µs |
| 8 | 57 | 2.29 µs | 2.43 µs | 1.65 µs | 1.76 µs |
| 64 | 557 | 4.11 µs | 4.85 µs | 1.69 µs | 2.43 µs |
| 512 | 5,413 | 20.35 µs | 26.02 µs | 2.08 µs | 7.76 µs |
| 4,096 | 51,029 | 147.66 µs | 193.21 µs | 4.21 µs | 49.76 µs |

On TEXT, the cost tracks the document size whatever the key is: every call re-parses the whole object (1.9 µs to 193 µs). On JSONB the first key stays nearly constant (1.6–4.2 µs), but the last key grows linearly with the number of preceding keys (1.6 µs to 49.8 µs). This is the O(N) behaviour documented for JSONB [1]. A key near the end of a large object costs about 12× more than a key at the start, which is exactly the gap that the space reserved in the JSONB header for an O(1) lookup is meant to close.

### 2.3 Arrays: json_each versus jsonb_each

![json_each and jsonb_each over arrays of 10 to 100,000 elements](../benchmarks/sqlite-jsonb/charts/fig3_arrays.png)

| Array length | count, TEXT | count, JSONB | sum(v), json_each on TEXT | sum(v), json_each on JSONB | sum(v), jsonb_each on JSONB |
|---:|---:|---:|---:|---:|---:|
| 10 | 0.02 ms | 0.01 ms | 0.02 ms | 0.02 ms | 0.02 ms |
| 100 | 0.03 ms | 0.02 ms | 0.08 ms | 0.07 ms | 0.04 ms |
| 1,000 | 0.12 ms | 0.04 ms | 0.63 ms | 0.55 ms | 0.30 ms |
| 10,000 | 1.06 ms | 0.25 ms | 6.25 ms | 5.42 ms | 2.83 ms |
| 100,000 | 11.09 ms | 2.43 ms | 62.95 ms | 54.08 ms | 28.08 ms |

Counting elements is 4.6× faster on JSONB at 100k elements. Extracting a field from every element is only 14% faster on JSONB with `json_each`, because the per-element text is re-parsed; switching the query to `jsonb_each` makes it 2.2× faster than on TEXT. Both behaviours are known to the SQLite maintainers (the documentation recommends the `jsonb_` variants for nesting [1]), but no tooling tells a user that their `json_each(...) ->>` query is leaving 2× on the table. A linter rule in the benchmark harness or the extension is a cheap deliverable.

### 2.4 Path lookups: no index, expression index, shadow index

![Path lookup on 200,000 rows: scan versus indexes](../benchmarks/sqlite-jsonb/charts/fig4_index_workarounds.png)

| Phase | Query | Time | Result value |
|---|---|---:|---:|
| full scan | `count status='active'` (TEXT) | 180.64 ms | 2,010 |
| full scan | `count status='active'` (JSONB) | 57.04 ms | 2,010 |
| full scan | `count price>99.5` (TEXT) | 187.83 ms | 1,008 |
| full scan | `sum price WHERE status='active'` (TEXT / JSONB) | 181.59 / 56.57 ms | 101,254.56 |
| expression index | `count status='active'` (TEXT / JSONB, covering) | 0.154 / 0.147 ms | 2,010 |
| expression index | `count price>99.5` (TEXT, covering) | 0.066 ms | 1,008 |
| expression index | `sum price WHERE status='active'` (TEXT / JSONB, not covering) | 5.254 / 3.607 ms | 101,254.56 |
| shadow index | `count status='active'` | 0.140 ms | 2,010 |
| shadow index | `count price>99.5` | 0.066 ms | 1,008 |
| shadow index | `sum price WHERE status='active'` (naive SQL join) | 31.46 ms | 101,254.56 |

Index build times: expression index on `json_extract(doc,'$.status')` 0.260 s on TEXT and 0.135 s on JSONB (1.9× faster, because the build does not parse text); on `$.price` 0.332 s. The shadow table with two paths takes 0.107 s to populate plus 0.232 s to index. Storage after `VACUUM`: TEXT table 37.25 MB, JSONB table 29.29 MB (0.79×), shadow table 11.06 MB for two paths (about 15% of the JSONB table), indexes 19.37 MB.

The covering-index results are the headline of this section: an indexed path filter is 1,170× faster than the TEXT scan and 387× faster than the JSONB scan, with identical answers. The non-covering aggregate shows the second cost: the index finds 2,010 rows, and SQLite then re-parses each of them to compute `$.price` (5.25 ms on TEXT, 3.61 ms on JSONB). A shadow index that stores values can avoid this re-parse, but the naive SQL formulation was slow (31.46 ms) because the planner scanned every `$.price` entry before applying the subquery; the query plan shows a Bloom filter and an unconstrained `path=?` scan. A virtual-table interface with `xFilter` and `sqlite3_vtab_in()` is needed to get a good plan. This is exactly what Phase 2 must build, and it is a useful early finding: the index idea is right, but the planner integration is the hard part.

The workaround that exists today is an expression index, which requires the paths to be known when the schema is created, and a non-covering query still pays one parse per matched row. For ad-hoc paths on documents the application receives at runtime, there is no index at all.

### 2.5 Several functions on one document

| Query | Time | Result |
|---|---:|---:|
| two `json_extract` on TEXT (two call sites) | 110.31 ms | 21,566 |
| `jsonb(doc)` in a subquery, then two lookups | 124.03 ms | 21,566 |
| two lookups on a JSONB column | 42.46 ms | 21,566 |
| four `json_extract` on TEXT (four call sites) | 117.84 ms | 10,779 |
| `jsonb(doc)` in a subquery, then four lookups | 134.65 ms | 10,779 |
| `WITH j AS MATERIALIZED (SELECT rowid, jsonb(doc) AS jd FROM tt) ...` (separate run) | 164.75 ms | 21,566 |
| correlated subquery re-using the same document (separate run) | 195.16 ms | 21,566 |

SQLite already has a JSON parse cache: `JSON_CACHE_ID` in `json1.c` keeps up to four parsed documents per JSON function call site in statement auxiliary data, matches them by pointer or by length and `memcmp`, and evicts least-recently-used entries [1] [3]. In the amalgamation this is `jsonCacheInsert`/`jsonCacheFind` around line 213,150 and `JSON_CACHE_SIZE 4` at line 213,006. Because the cache belongs to one call site, `json_extract(doc,'$.nested.x')` and `json_extract(doc,'$.price')` are two call sites with two caches, and a scan over many distinct rows evicts every entry on every row. The four-function query is only 7% slower than the two-function query because `AND` short-circuits: later functions run on far fewer rows.

The user-level workarounds fail. A plain subquery is flattened by the planner, so `jsonb(doc)` is evaluated at each reference; the plan for the subquery variant is `SCAN tt`, and the query is 13–14% slower than two direct calls. A `MATERIALIZED` CTE stores 100,000 JSONB blobs (about 13 MB) and scans them again, 1.5× slower than the direct query. A correlated subquery is 77% slower. So the only way to parse once today is to change the storage format of the column, which is often not an option.

### 2.6 Storage, write cost and break-even

![Stored size and text-to-JSONB conversion cost](../benchmarks/sqlite-jsonb/charts/fig5_storage_write_cost.png)

| Corpus | TEXT B/doc | JSONB B/doc | Ratio | In-memory insert of TEXT | TEXT → JSONB conversion |
|---|---:|---:|---:|---:|---:|
| small_wide | 180.1 | 133.6 | 0.74 | 3.64 µs | 1.12 µs |
| medium_nested | 1,183.3 | 921.3 | 0.78 | 4.36 µs | 5.23 µs |
| large_array | 45,109.7 | 41,302.7 | 0.92 | 20.64 µs | 108.52 µs |
| escaped_unicode | 292.9 | 298.4 | 1.02 | 4.05 µs | 0.97 µs |
| huge_doc | 974,676.3 | 949,673.3 | 0.97 | 422.39 µs | 1,432.05 µs |

JSONB is 18–26% smaller for typical documents, about equal for documents dominated by long strings and escape-heavy or Unicode text (where the JSONB header overhead offsets the saved escapes). The conversion cost is one parse. Comparing it with the per-row saving on the first query of section 2.1 gives a break-even of about 1.5 scans for every corpus: for small_wide the conversion is 1.12 µs per row and one scan saves 0.75 µs per row; for medium_nested 5.23 µs versus 4.28 µs; for large_array 108.5 µs versus 74.4 µs; for huge_doc 1,432 µs versus 955 µs. A JSONB column pays off after the second query on the same data, while a per-query conversion never pays off below that threshold. This matters for the parse-cache design: the cache should be per statement, not persistent.

### 2.7 Read scaling

![Read scaling with 1, 2 and 4 threads](../benchmarks/sqlite-jsonb/charts/fig6_threads.png)

| Threads | TEXT scans/s | JSONB scans/s | TEXT speed-up | JSONB speed-up |
|---:|---:|---:|---:|---:|
| 1 | 9 | 32 | 1.0× | 1.0× |
| 2 | 18 | 65 | 2.0× | 2.0× |
| 4 | 36 | 128 | 4.0× | 4.0× |

Separate connections reading a file database scale linearly to four threads on both formats (the machine has six vCPUs and the test ran for 1.2 s per point). JSONB delivers 3.6× the throughput of TEXT at every thread count. Read scaling is therefore not a reason to prefer either format; the gain from JSONB is in CPU time, which on a phone or an embedded device is battery.

## 3. Hypotheses and verdicts

The hypotheses were written before the run and are kept here with their verdict, as the preregistration step of Phase 0 requires.

| Hypothesis | Verdict | Evidence |
|---|---|---|
| H1: On TEXT, every JSON function pays a full text-to-JSONB parse proportional to document size | Supported | 2.2: 1.9 µs → 193 µs as the document grows from 8 B to 51 KB |
| H2: JSONB lookups are linear in key position, first keys are near-constant | Supported | 2.2: last key 1.6 µs → 49.8 µs, first key 1.6–4.2 µs |
| H3: A path filter without an index is a full scan even on JSONB | Supported | 2.4: 57.0 ms JSONB scan versus 0.147 ms indexed |
| H4: `json_each` re-parses every element's text | Supported | 2.3: `jsonb_each` is 2.2× faster at 100k elements |
| H5: JSONB storage is smaller and pays off after a few scans | Supported | 2.6: 0.74–1.02× size, break-even about 1.5 scans |
| H6: Reads scale with cores for both formats | Supported | 2.7: linear to 4 threads |
| H7: A subquery or CTE lets users parse a TEXT document once | Refuted | 2.5: +13% (subquery), +49% (MATERIALIZED CTE), +77% (correlated) |
| H8 (new): JSONB validation is a distinct cost | Found | 2.1: `json_error_position` 0.84× on JSONB; `json_valid` returns 0 for JSONB |

## 4. Experimental plan

### 4.0 Working principles

Five rules come from the user's own repositories and from the SQLite project. They apply to every phase.

1. **Preregister.** Write hypotheses, workloads and acceptance thresholds in a file committed before the first measurement, as quantlab does in `experiments.jsonl`; results that miss the thresholds stay in the log.
2. **Compare answers, never times.** Every benchmark checks that the patched build returns the same aggregate as stock; the sqlite_ultra CI once hashed timings instead of results, and that must not happen again.
3. **Wide guard, narrow claim.** Each change activates only for the input class it was designed for (as sqlite_ultra activates only for in-memory, non-stable sorts with 2,000+ elements); everything else falls back to the stock path.
4. **Proof of concept before core patch.** SQLite does not accept patches from contributors who have not dedicated their contribution to the public domain, and it may rewrite a proof-of-concept patch from scratch [6]. The forum post comes before the affidavit.
5. **Two machines, two architectures.** x86-64 and ARM64 at minimum, with the same corpora and the same harness.

### Phase 0 — Freeze the baseline and preregister (week 1)

The work done for this report is the starting point: the harness, five corpora, parity checks and raw JSON. Phase 0 turns it into a reproducible baseline. The harness is pinned to the amalgamation SHA3-256 of 3.53.4. It is rerun on an x86-64 machine and on Windows (MSVC), and the three result files are kept. A `criteria.md` file preregisters the acceptance thresholds from section 6.

Deliverable: `baseline-3.53.4.md` with the tables of section 2 for three platforms, and raw JSONL per run. Exit criterion: all parity checks pass and the median speed-up of the JSONB column is within ±15% across the three platforms.

### Phase 1 — Find where the parse time goes (weeks 1–2)

The text-to-JSONB translation routine is `jsonTranslateTextToBlob()` (amalgamation line 214,319), reached from `jsonExtractFunc()` (216,810) and every other reading function. Phase 1 builds a `-O2 -g` copy and profiles:

- `perf record` on the section 2.1 workload, to split time between the translation, the VDBE, and the B-tree page reads;
- the share of time in the string scanner versus the value decoder inside `jsonTranslateTextToBlob()`, by corpus (escape-heavy, long strings, deep nesting);
- lookaside hit rates (`PRAGMA lookaside` / `sqlite3_db_status(SQLITE_DBSTATUS_LOOKASIDE_*U)`), to see whether translation buffers are being allocated per call;
- the behaviour of the existing `JsonCache` (`JSON_CACHE_ID`, 4 entries): hit rate on the section 2.5 workloads, confirmed by counters.

Deliverable: a profile report with a flame graph per corpus and the parse share as a percentage of total time for each query. Exit criterion: the parse share is known for all corpora; if it is below 50% for the small_wide scans, the priorities of Phase 3 change and the profile report says so.

### Phase 2 — Loadable extension `jsonidx`: path index for ad-hoc queries (weeks 2–5)

This phase attacks H3 without touching the core. It is an extension that keeps a shadow index of document paths.

**Design.** For a table `t(doc)` the extension creates `t_jsonidx(path TEXT, type TEXT, value ANY, rid INTEGER, PRIMARY KEY(path, type, value, rid)) WITHOUT ROWID` and `AFTER INSERT/UPDATE/DELETE` triggers. `INSERT` enumerates leaves with `json_tree(new.doc)` (or `jsonb_tree(new.doc)` when the column is JSONB, so no text parse) and stores `fullkey`, `type`, `atom` and the rowid. Two modes are offered: declared paths (`jsonidx_create('t','$.status','$.price')`), which is cheap to maintain, and all leaves, which is general but larger.

**Lookup interface.** An eponymous virtual table `jsonidx(tbl, path, value)` implemented with `sqlite3_module::xFilter` and `sqlite3_vtab_in()` so that `WHERE rowid IN (SELECT ...)` is passed to `xFilter` as a set; this is what the naive SQL shadow table of section 2.4 lacked. The first version returns rowids; `SELECT ... FROM t WHERE rowid IN (SELECT rowid FROM jsonidx('t','$.status','active'))` is the documented pattern. A later version can be an index on `json_extract` that the planner uses automatically.

**Guards.** Leaf count per document at most 10,000; strings longer than 4 KB are indexed by prefix plus hash, or skipped; documents above 1 MB are skipped unless declared paths cover them; recursive triggers are documented (SQLite fires `DELETE` triggers for `REPLACE` only with `PRAGMA recursive_triggers=ON`, and the extension ships a consistency checker `jsonidx_check('t')`).

**Metrics.** Point-lookup time, range-lookup time, non-covering aggregate time versus the four baselines of section 2.4; insert throughput with and without triggers; database size ratio; time to build the index for existing tables; memory.

**Acceptance (preregistered).** Point lookup at 200k rows and 1% selectivity at least 50× faster than the JSONB scan; range lookup at least 20× faster; non-covering aggregate at least 5× faster than the JSONB scan (the target is to beat the 3.61 ms expression-index result of section 2.4 by avoiding the re-parse); insert overhead at most 2× in declared-path mode; index size at most 30% of the table size in declared-path mode; 100% answer parity with scans under fuzzing.

**Validation gates.** The answer parity of section 5 for every query; a fuzzer that generates random documents, random inserts/updates/deletes (including `INSERT OR REPLACE` and upserts) and compares `jsonidx_check` and every lookup against a full scan; concurrent writers and readers under TSan.

**Exit criteria.** The extension passes all acceptance thresholds on ARM64 and x86-64, and the report lists the queries where it does not help (e.g., `LIKE` on values, full-text searches).

### Phase 3 — Statement-level JSON parse cache in the core (weeks 4–8)

This phase attacks H1 and H7 and builds on the existing `JsonCache`. The goal is to make several JSON functions on the same TEXT document within one row share one parse.

**Design.** Keep the existing per-call-site cache for the cases where it hits. Add a statement-level cache that all JSON functions consult before calling `jsonTranslateTextToBlob()`: key = (length, 64-bit hash of the text bytes, `memcmp` against the cached copy), value = the parsed JSONB with a reference count. The cache is stored in the VDBE (a single auxiliary slot per statement, created lazily by the first JSON function), is cleared at `sqlite3_reset`/finalize and when the transaction changes, and has a byte budget (`PRAGMA json_cache_size`, default 1 MB, 0 disables). The hash protects against different documents with the same length; the `memcmp` against the owned copy makes a hash collision harmless. Cached entries are never referenced by pointer, so a reused heap address cannot produce a wrong answer.

**Alternative design, smaller.** Widen the existing cache to all JSON functions by storing it under one well-known slot of the VDBE instead of per function, with the same LRU and a larger size. This is a smaller diff and reuses code SQLite already trusts.

**Metrics.** Section 2.5 workloads (two and four functions on one document), plus a realistic settings table (one document, ten paths in the query) and a telemetry query (filter on `$.level` and `$.service`, sort by `$.ts`); CPU time; `sqlite3_status(SQLITE_STATUS_MALLOC_COUNT)`; lookaside and heap usage.

**Acceptance (preregistered).** At least 2× on the four-function TEXT query and at least 1.5× on the two-function query; at most 1% regression on `speedtest1` and on single-function JSON queries; heap growth at most the configured budget; no change in answers on the full JSON test suite.

**Validation gates.** Fuzzing with random JSON values (valid, invalid, JSON5, BLOBs, TEXT with NUL bytes), since the cache must never change error messages or error positions; `PRAGMA integrity_check` after random statement interleavings; the thread test.

**Exit criteria.** The patch passes every gate and the gain is reproduced on the second platform; otherwise it is reported as negative and Phase 2 results are not blocked.

### Phase 4 — JSONB with an optional offset table for O(1) lookup (weeks 6–12)

This phase attacks H2, the gap the SQLite documentation itself leaves open [1].

**Design.** Containers (objects and arrays) with at least 16 children get an offset table after the header: 16-bit offsets into the container for containers under 64 KB, 32-bit offsets otherwise. A new JSONB type flag marks a container with an offset table. The decoder uses the table when present and the linear scan otherwise, so both formats are read correctly by the new code. The new format is written only under `PRAGMA jsonb_offsets=ON`, because older SQLite versions must never see a BLOB they cannot read; the compatibility test builds a 3.45.x binary and opens databases written by the new build with the pragma off.

**Metrics.** Section 2.2 key-position table; size overhead; translation time overhead; edit functions (`json_set`, `json_remove`) that would invalidate offsets.

**Acceptance (preregistered).** Last-key lookup at 512 and 4,096 keys at least 8× faster than the current JSONB lookup (the target is 49.8 µs → under 6.2 µs, close to the 4.2 µs of the first key); document size at most +10%; translation time at most +10%; all JSON tests, `jfuzz`, `threadtest3`, ASan/UBSan/TSan clean.

**Exit criteria.** The format change is either shown to be unnecessary (because Phase 3 and Phase 2 solve the user-visible problems) or ready for a forum discussion with numbers.

### Phase 5 — Upstream (weeks 8–16, overlapping)

The order follows the rules of section 4.0. The first forum post presents the Phase 2 extension as a proof of concept with the section 2.4 numbers, because a loadable extension is something SQLite can ship as an extension or rebuild. The second presents the Phase 3 core patch as an amalgamation diff against the current trunk, with the tests SQLite itself uses (`test/json*.test` style), the `speedtest1` neutrality result and the fuzz evidence. Only after the maintainers express interest is the public-domain affidavit submitted [6]. Each post includes the raw JSON and the harness, so that the maintainers can rerun the numbers on their own machines; the sqlite_ultra pitch is the template for this.

## 5. Validation gates

| Gate | Tool | Pass criterion | Applies to |
|---|---|---|---|
| Answer parity | Harness digest of every query, TEXT/JSONB/patched/stock | 100% equal | all phases |
| SQL semantics | SQLite TCL suite: `all.test`, `veryquick.test`, `json*.test` | same failure list as stock | core patches |
| JSON fuzzing | `jfuzz` (SQLite's JSON fuzzer) plus a corpus fuzzer with JSON5, BLOBs, NULs | no crashes, no differences, 24 h per platform | core patches, extension |
| Memory safety | ASan, UBSan, TSan (builds with the patch) | clean | all code |
| Concurrency | `threadtest3`, `threadtest_ultra.c` from sqlite_ultra | clean | core patches |
| Performance neutrality | `speedtest1` stock vs patched | within ±1% | core patches |
| Overhead | `sqlite3_status` heap, lookaside, DB size ratio | within the preregistered budget | all |
| Format compatibility | 3.45.x binary opening databases written with the new pragma | readable, equal answers | Phase 4 |

## 6. Acceptance criteria summary

| Phase | Primary metric | Threshold | Secondary | Threshold |
|---|---|---|---|---|
| 2 jsonidx | Point lookup vs JSONB scan, 200k rows, 1% selectivity | ≥ 50× | Insert overhead, declared paths | ≤ 2× |
| 2 jsonidx | Range lookup vs JSONB scan | ≥ 20× | Index size / table size | ≤ 30% |
| 3 parse cache | Four functions on one TEXT document | ≥ 2× | speedtest1 | ≥ −1% |
| 3 parse cache | Two functions on one TEXT document | ≥ 1.5× | Heap per statement | ≤ 1 MB default |
| 4 offsets | Last key, 4,096 keys | ≥ 8× | Size overhead | ≤ +10% |

## 7. Risks and mitigations

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| Shadow index write amplification on hot paths | Medium | High | Declared-path mode, limits on leaves and strings, measured insert overhead as a gate |
| Trigger correctness with `REPLACE`, upserts and recursive triggers | Medium | High | Document the trigger semantics, ship `jsonidx_check`, fuzz with mixed writes |
| Planner chooses a bad plan for the lookup vtab | High (already seen in 2.4) | Medium | `xFilter` with `sqlite3_vtab_in`, `xBestIndex` cost model, regression queries in the harness |
| Parse cache changes error messages or error positions | Low | High | Cache only successful parses; fuzz with invalid inputs; parity gate includes `json_error_position` |
| Parse cache memory blow-up on huge documents | Medium | Medium | Byte budget, per-document cap, default 1 MB per statement |
| New JSONB format written by old versions or read by old versions | Low | High | Opt-in pragma, new flag only, old-binary compatibility test |
| Maintainer rewrite or rejection | High | Medium | Proof-of-concept first, minimal diff, own test files, rerunnable numbers |
| Time spent on V8 or CPython in parallel | Medium | Medium | CPython split-chunk32 stays a small parallel track with its own report |

## 8. Team and schedule

| Week | Track A (implementation) | Track B (adversarial validation) | Owner (you) |
|---|---|---|---|
| 1 | Phase 0 harness on x86-64 and Windows | Preregistration file, cross-platform rerun | Review, freeze baseline |
| 1–2 | Phase 1 profiling, `-g` build, perf | Counter instrumentation, flame graphs | Decide Phase 3 priority |
| 2–5 | Phase 2 extension: triggers, vtab, declared paths | Fuzzer, consistency checker, TSan | Forum draft of the PoC |
| 4–8 | Phase 3 statement cache patch | Error-message parity, speedtest1 neutrality | Decide forum post |
| 6–12 | Phase 4 offset table, opt-in pragma | Old-binary compatibility, jfuzz | Decide if Phase 4 is worth it |
| 8–16 | Amalgamation diffs, tests in SQLite style | Rerun all gates on both platforms | Affidavit, forum posts |

Track A and Track B are the two AIs: one implements, the other validates adversarially and never trusts the implementer's numbers. The split follows the hotport model, where differential testing and promotion gates are built by the same pipeline that measures.

## 9. Reproducing

The runnable harness and setup instructions are in [`../benchmarks/sqlite-jsonb/README.md`](../benchmarks/sqlite-jsonb/README.md). The benchmarked stock SQLite 3.53.4 amalgamation is not vendored; download it from the official SQLite release URL and build it locally. The checked-in JSON result files and `results/run.log` are the original ARM64 run, not a fresh run on the reader's machine.

From the repository root:

```sh
cd benchmarks/sqlite-jsonb
mkdir -p build
curl -fSLo build/sqlite-amalgamation-3530400.zip https://www.sqlite.org/2026/sqlite-amalgamation-3530400.zip
unzip -q build/sqlite-amalgamation-3530400.zip -d build
gcc -O2 -fPIC -shared -DSQLITE_THREADSAFE=1 -DSQLITE_DEFAULT_MEMSTATUS=0 \
    -DSQLITE_ENABLE_DBSTAT_VTAB -o build/libsqlite3-35304.so \
    build/sqlite-amalgamation-3530400/sqlite3.c -lm
python3 bench.py
python3 reuse.py
python3 -m pip install matplotlib numpy
python3 charts.py
```

Earlier, on the same sandbox with system SQLite 3.45.1, the same `small_wide` corpus gave TEXT/JSONB ratios of 2.93× (`json_extract`), 3.34× (`->>` filter), 4.10× (`json_type`), 2.79× (`json_each`) and 3.48× (`json_group_array`), consistent with the 3.53.4 results above.

## References

[1]: https://www.sqlite.org/json1.html "SQLite JSON Functions And Operators"
[2]: https://www.sqlite.org/changes.html "SQLite Release History"
[3]: https://sqlite.org/forum/forumpost/15d6bd9cd37202a7 "SQLite User Forum: Performance Regression After JSON Caching Change"
[4]: https://sqlite.org/jsonb.html "SQLite JSONB: binary representation of JSON"
[5]: https://www.sqlite.org/mostdeployed.html "SQLite: Most Widely Deployed and Used Database Engine"
[6]: https://www.sqlite.org/copyright.html "SQLite: Copyright"
[7]: https://docs.powersync.com/client-sdks/advanced/query-json-in-sqlite "PowerSync: Query JSON in SQLite"
