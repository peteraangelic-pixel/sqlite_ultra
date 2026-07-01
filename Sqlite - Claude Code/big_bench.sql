 .timer on
.headers on

-- Czyścimy poprzednią tabelę, jeśli istnieje
DROP TABLE IF EXISTS big_t;

-- Generujemy 10 MILIONÓW rekordów (to już jest konkret)
SELECT 'Generowanie 10 milionów rekordów...';
CREATE TABLE big_t AS 
WITH RECURSIVE cnt(x) AS (
  SELECT 1 UNION ALL SELECT x+1 FROM cnt LIMIT 10000000
)
SELECT 
  x as id, 
  (random() % 1000) as category, 
  'Tekst_testowy_' || x as payload 
FROM cnt;

SELECT 'Start sortowania 10M rekordów...';

-- GŁÓWNY TEST: Grupowanie i sortowanie po kategorii
-- To wymusi na SQLite użycie Twojego ultra_sort_pointers
SELECT category, count(*) 
FROM big_t 
GROUP BY category 
ORDER BY category 
LIMIT 20;