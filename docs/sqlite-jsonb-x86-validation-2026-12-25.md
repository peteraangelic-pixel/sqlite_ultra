# Walidacja SQLite JSONB na x86-64 / AMD EPYC — 25 grudnia 2026

## Podsumowanie

Tak — udało się potwierdzić benchmark na AMD EPYC w GitHub Actions. W nowym uruchomieniu macierzowym cztery niezależne przydziały `ubuntu-24.04` dały trzy maszyny AMD EPYC i jedną Intel Xeon. Każda udostępniała procesowi benchmarkowemu x86-64 i 4 logiczne CPU. Wszystkie cztery próby zakończyły się poprawnie, a kontrole zgodności wartości JSON TEXT/JSONB przeszły.

Trzy wyniki EPYC pochodzą z jednego runnera z CPU EPYC 9V45 96-Core oraz dwóch z EPYC 9V74 80-Core. To potwierdza działanie na AMD x86-64, ale nie jest testem wykorzystującym 80 lub 96 rdzeni — środowisko Actions udostępniło tylko 4 logiczne CPU. Czwarty runner był Intel Xeon Platinum 8573C. Workflow korzysta ze standardowej etykiety `ubuntu-24.04`; marka CPU nie jest gwarantowana, więc przyszłe uruchomienia nie muszą trafić na AMD [1].

## Porównanie z ARM64

Użyto tego samego harnessu, oficjalnej amalgamacji SQLite 3.53.4, flag kompilacji, korpusów i zapytań. W tabeli podano medianę trzech prób EPYC oraz zakres min–max między nimi. ARM64 to wcześniejszy pomiar na Neoverse-N1 z 6 vCPU. Iloraz większy od 1 oznacza krótszy czas JSONB niż JSON TEXT; `json_error_position=0` w korpusie Unicode to wyjątek i potencjalna regresja.

| Korpus i zapytanie | AMD EPYC: mediana (zakres), n=3 | ARM64 Neoverse-N1 |
|---|---:|---:|
| `small_wide` — `extract_first_key` | 3,43× (3,22–3,69×) | 3,63× |
| `medium_nested` — `meta.ver` | 5,96× (5,16–13,45×) | 9,72× |
| `large_array` — `json_array_length` | 9,13× (8,90–9,38×) | 12,19× |
| `medium_nested` — `jsonb_each ->> price` | 2,05× (1,98–2,09×) | 2,04× |
| `escaped_unicode` — `json_error_position=0` | 0,84× (0,73–0,98×) | 0,84× |

Parytet sprawdzono w każdej próbie: 25 zapytań skanowych, 5 testów tablic, 3 kontrole indeksów i test współdzielenia parsowania. Harness mierzy najlepszy z trzech czasów po rozgrzewce; tabela agreguje osobne alokacje runnera medianą. Największą zmienność widać dla `medium_nested/meta.ver` (5,16–13,45×), dlatego tej liczby nie należy traktować jako stabilnej przewagi sprzętowej. Różnice między współdzielonymi runnerami mogą wynikać z obciążenia maszyny i harmonogramowania CPU.

Na 200 tys. wierszy mediana czasu zapytania `count status=active` na tekście wyniosła 80,657 ms bez indeksu i 0,081 ms z indeksem wyrażeniowym (około 996× krócej; w każdym wariancie wynik to 2 010 wierszy). Jest to przede wszystkim demonstracja wartości indeksu, a nie samego JSONB. ARM64 również pokazywał bardzo duży zysk z indeksu (180,637 ms do 0,154 ms w wcześniejszym pojedynczym pomiarze).

Surowe JSON-y, logi i raporty systemowe wszystkich czterech prób są w [`results/x86-github-actions-51756281543/`](../benchmarks/sqlite-jsonb/results/x86-github-actions-51756281543/). Wcześniejszy, pojedynczy run Intel znajduje się w [`results/x86-github-actions-2026-12-25/`](../benchmarks/sqlite-jsonb/results/x86-github-actions-2026-12-25/).

## Co wyniki mówią o kierunku SQLite

Wyniki potwierdzają, że wybrane operacje JSONB warto rozwijać i testować na x86-64 oraz ARM64. Nie dowodzą jednak, że obecny projekt przyspiesza SQLite względem upstreamu: te pomiary porównują JSONB z tekstowym JSON-em w niezmodyfikowanym SQLite 3.53.4. Następny test rozwojowy powinien zestawić konkretną zmianę z niezmienionym upstreamem, przy tym samym kompilatorze, ustawieniach, danych i pełnych wynikach poprawności.

Moja ostrożna rekomendacja: dać SQLite pierwszeństwo jako najbliższemu eksperymentalnemu torowi, bo ma już mierzalne obciążenia i walidację między architekturami; nie porzucać CPythona. Po pierwszym patchu porównanym z upstreamem i przetestowanym na realistycznych workloadach można zdecydować, czy zwiększyć zaangażowanie. Same benchmarki ani szeroka adopcja SQLite nie gwarantują przychodów — potrzebny byłby osobny, potwierdzony model wartości, np. płatne wdrożenia, wsparcie, optymalizacja dla konkretnych klientów lub utrzymywane rozszerzenie.

## Źródła i uruchomienia

[1]: https://docs.github.com/en/actions/reference/runners/github-hosted-runners "GitHub-hosted runners reference"

- Macierz czterech prób (3× AMD EPYC, 1× Intel): [GitHub Actions run 51756281543](https://github.com/peteraangelic-pixel/sqlite_ultra/actions/runs/51756281543).
- Pierwsza, niezależna walidacja x86-64 na Intel: [GitHub Actions run 51755804321](https://github.com/peteraangelic-pixel/sqlite_ultra/actions/runs/51755804321).
