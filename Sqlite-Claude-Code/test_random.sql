PRAGMA threads = 16; -- TO AKTYWUJE MULTI-THREADING W SORTERZE
PRAGMA cache_size = 200000;
CREATE TABLE t1(a, b, c, d, e, f);
WITH RECURSIVE c(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM c WHERE x < 10000000)
INSERT INTO t1 SELECT random(), random(), random(), random(), random(), random() FROM c;
.timer on
SELECT count(*) FROM (SELECT * FROM t1 ORDER BY f, e, d, c, b, a);