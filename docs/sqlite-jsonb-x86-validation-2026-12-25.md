# Walidacja SQLite JSONB na x86-64 — 25 grudnia 2026

Pierwszy test x86-64 potwierdził wyniki SQLite JSONB na Intel Xeon, ale nie był testem AMD EPYC. GitHub Actions przydzielił publiczny runner `ubuntu-24.04` z architekturą x86-64 i czterema logicznymi CPU. System zgłosił procesor Intel Xeon Platinum 8573C, dwa rdzenie z SMT, GCC 13.3.0, Python 3.12.16 oraz SQLite 3.53.4. Pełny zapis sprzętu znajduje się w [`runner-system.txt`](../benchmarks/sqlite-jsonb/results/x86-github-actions-2026-12-25/runner-system.txt) [2].

Dokumentacja GitHub opisuje publiczny runner `ubuntu-24.04` jako maszynę Linux x64 z czterema CPU. Nie pozwala wybrać marki procesora przez etykietę runnera. Użycie standardowych runnerów w publicznych repozytoriach jest bezpłatne i nielimitowane [1].

## Wyniki x86-64 i ARM64

Workflow uruchomił ten sam harness na stock SQLite 3.53.4, z tymi samymi korpusami i flagami kompilacji. Wszystkie porównywane wyniki TEXT/JSONB były zgodne: 25 zapytań skanowych, pięć testów tablic, trzy kontrole indeksów oraz test współdzielenia parsowania. W głównym harnessie czas to najlepszy z trzech pomiarów po rozgrzewce. Osobny skrypt `reuse.py` wykonał cztery powtórzenia.

| Test | JSONB/TEXT — x86-64 Intel | JSONB/TEXT — ARM64 Neoverse-N1 |
|---|---:|---:|
| `small_wide`, `sum(json_extract(doc,'$.id'))` | 4,03× | 3,63× |
| `medium_nested`, `sum(json_extract(doc,'$.meta.ver'))` | 13,21× | 9,72× |
| `large_array`, `json_array_length(doc,'$.events')` | 15,12× | 12,19× |
| `jsonb_each` i ekstrakcja ceny z elementów tablicy | 2,06× | 2,04× |
| `json_error_position` na tekście z ucieczkami i Unicode | 0,79× | 0,84× |

W obu architekturach widać te same wzorce: JSONB przyspiesza większość badanych zapytań, `jsonb_each` jest około dwa razy szybsze od `json_each` przy ekstrakcji elementów, a walidacja `json_error_position` na korpusie z ucieczkami jest wolniejsza na JSONB. Ostatni wiersz to regresja, a nie przyspieszenie.

Na x86-64 filtrowanie 200 tys. wierszy po `status` skróciło się ze 101,626 ms do 0,080 ms po dodaniu indeksu wyrażeniowego. Obie wersje zwróciły 2 010 wierszy. Na ARM64 ten sam pomiar zmienił się ze 180,637 ms na 0,154 ms. Wyniki pokazują podobny efekt indeksu na obu maszynach.

Surowe wyniki i logi x86-64 są w [`results/x86-github-actions-2026-12-25/`](../benchmarks/sqlite-jsonb/results/x86-github-actions-2026-12-25/). Uruchomienie GitHub Actions zakończyło się sukcesem po 57 sekundach [2].

## Źródła

[1]: https://docs.github.com/en/actions/reference/runners/github-hosted-runners "GitHub-hosted runners reference"
[2]: https://github.com/peteraangelic-pixel/sqlite_ultra/actions/runs/51755804321 "GitHub Actions run 51755804321"
