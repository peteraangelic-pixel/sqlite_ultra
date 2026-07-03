PRAGMA temp_store = MEMORY;
CREATE TABLE t(a INTEGER, b INTEGER, c INTEGER);
INSERT INTO t VALUES (1,2,9),(2,1,3),(3,1,2),(4,2,1),(5,1,2),(6,2,1),(7,0,5),(8,0,4);
.mode csv
SELECT a,b,c FROM t ORDER BY b,c,a;
SELECT '---';
SELECT a,b,c FROM t ORDER BY b;
SELECT '---';
SELECT a,b,c FROM t ORDER BY a DESC;
