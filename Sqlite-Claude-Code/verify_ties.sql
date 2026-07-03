PRAGMA temp_store = MEMORY;
PRAGMA journal_mode = OFF;
PRAGMA synchronous = OFF;

CREATE TABLE t(a INTEGER, b INTEGER, c INTEGER);

WITH RECURSIVE cnt(x) AS (
  SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x<=200000
)
INSERT INTO t
SELECT
  x,
  x % 100,
  (x / 100) % 100
FROM cnt;

.mode csv
SELECT a,b,c FROM t ORDER BY b,c,a;
