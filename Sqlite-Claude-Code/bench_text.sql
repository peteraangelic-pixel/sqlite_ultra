PRAGMA journal_mode = OFF;
PRAGMA synchronous = OFF;
PRAGMA temp_store = MEMORY;
PRAGMA cache_size = -1000000;

CREATE TABLE t(
  id INTEGER PRIMARY KEY,
  name TEXT,
  category TEXT
);

WITH RECURSIVE cnt(x) AS (
  SELECT 1
  UNION ALL
  SELECT x+1 FROM cnt WHERE x<=1000000
)
INSERT INTO t(id, name, category)
SELECT
  x,
  lower(hex(randomblob(12))) || '_' || printf('%08d', ((x*1103515245+12345)&0x7fffffff)),
  'cat_' || printf('%04d', x%1000)
FROM cnt;

.timer on

SELECT count(*) FROM (
  SELECT id, name, category FROM t ORDER BY name
);

SELECT count(*) FROM (
  SELECT id, name, category FROM t ORDER BY name DESC
);

SELECT count(*) FROM (
  SELECT id, name, category FROM t ORDER BY category, name, id
);

SELECT count(*) FROM (
  SELECT id, name, category FROM t ORDER BY name COLLATE NOCASE
);
