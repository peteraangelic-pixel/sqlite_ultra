# Po CPython JSON: lepszym celem jest JSON w SQLite

Autor: Manus AI · 25 grudnia 2026 r.

Przejrzałem wszystkie 13 publicznych repozytoriów konta [peteraangelic-pixel](https://github.com/peteraangelic-pixel) wraz ze 105 gałęziami. Najcenniejsze unikalne aktywa to trzy rzeczy: przenośny skaner napisów `split-chunk32-pre16` dla parsera JSON w CPythonie, poprawa lokalności pamięci w sorterze SQLite (predecode i gather-compact) oraz metodyka hotport, czyli „nie promuj optymalizacji, dopóki testy różnicowe nie dowiodą zgodności”. Żadne repozytorium nie daje gotowego przyspieszenia V8.

Lepszy kierunek niż CPython JSON to **funkcje JSON w SQLite (json1)**. SQLite działa w ponad bilionie baz danych [3], a funkcje JSON są wbudowane od wersji 3.38.0, czyli obecne w każdym SQLite bez żadnych flag kompilacji [2]. Działa to na telefonach, w przeglądarkach, w systemach operacyjnych i aplikacjach desktopowych. Dokumentacja SQLite opisuje trzy usuwalne wąskie gardła [1]. Po pierwsze, każda funkcja JSON wywołana na kolumnie tekstowej najpierw konwertuje tekst na format JSONB. Po drugie, JSONB ma wyszukiwanie O(N), a autorzy piszą wprost, że zostawili w formacie miejsce na O(1). Po trzecie, nie ma indeksu po ścieżce JSON dla zapytań ad hoc. W moim pomiarze samo trzymanie tych samych dokumentów jako JSONB, zamiast TEXT, przyspieszyło funkcje JSON od 2,8 do 8,7 raza. Twoje repozytorium sqlite_ultra ma już zestaw walidacji (fuzzcheck, threadtest3, ASan/UBSan/TSan, porównanie digestów wyników), którego SQLite wymaga przed przyjęciem zmian [6]. CPython JSON warto kontynuować równolegle jako małą, dobrze pomierzoną poprawkę upstream, ale nie jako główny kierunek.

## Co jest w Twoich repozytoriach

Konto nie jest zbiorem niezależnych produktów, tylko laboratorium eksperymentów. W quantlab wszystkie 50 gałęzi jest już scalonych w `master`. Repozytoria `riemann` i `Pokemon` zawierają po kilka różnych projektów pod jedną nazwą: `riemann/main` to wyszukiwanie przykładów do hipotezy Halla, a nie funkcja dzeta; `Pokemon` oprócz agenta do kart TCG ma harness ARC-AGI-3 i symulator ogniw w Ruście. Gałęzie `arena/*` w większości repozytoriów są rozbieżne z `main` i nie da się ich po prostu scalić.

| Repozytorium | Cel | Gałęzie | Unikalne, przenaszalne aktywo | Ocena |
|---|---|---|---|---|
| CPython-json | Laboratorium skanera JSON dla CPythona (harness Rust + łatki C) | 9 | `split-chunk32-pre16`: czysty ISO C bez intrinsics, wektoryzowany przez GCC; 7 696/7 696 wyników zgodnych; patch v3 z NEON dla ARM [18] | Wysoka dla CPythona, wymaga testów end-to-end |
| quantlab | Platforma badawcza tradingu (Rust + Python, cTrader) | 50 | Backtester ze spreadem i latencją; walk-forward z embargo i korektą DSR; `experiments.jsonl` z wynikami negatywnymi; recorder do Parquet [22] | Wzorzec metodyki, nie produkt |
| sqlite_ultra | Port C SQLite 3.53.3 z optymalizacją sortera | 5 | Predecode + gather-compact w `vdbeSorterSort`: 2,58–2,97× dla 1–3 kluczy INT na 10 mln wierszy, 3,4–3,6× na ARM64; fuzzcheck 46 391 testów [19] | Wysoka dla SQLite |
| Kaggle-breast | Konkurs Novartis (PFS) | 3 | Harrell C w O(n log n) przez drzewo Fenwicka zamiast O(n²); Rust przez ctypes z fallbackiem NumPy | Wzorzec FFI; lekcja: kernel to nie cały program |
| Gemma-konkurs | Harness agenta Gemma 4, materiały NASK | 3 | Walidator artefaktów, przedziały Wilsona, izolowane wersje | Średnia; ryzyko publicznych logów |
| NASK | Offline analiza (HAR, FFI Rust) | 3 | Allowlist zakresu, wspólny limiter, jeden koordynator, szyfrowane artefakty | Średnia dla wzorców bezpieczeństwa |
| Smak-Domu-Konkurs | Laboratorium ARC-AGI-3 i materiały NASK | 5 | Graf stanów, polityka novelty, holdouty, jądra siatkowe w Ruście | Laboratorium, nie uogólniony wynik |
| Pokemon | Agent TCG, ARC-AGI-3, symulator ogniw | 8 | Arena A/B na tych samych deckach, gauntlet, walidator submission | Wzorzec walidacji; znaleziony błąd benchmarku |
| riemann | Hipoteza Halla i Kaggriculture | 10 | Harness turniejów z bramkami holdout, port Rust silnika | Nazwa myląca, domenowe |
| WIatrowe | Symulacja 70 wariantów turbin | 2 | 272 zgodne checksumy Rust/Python, benchmark | Wzorzec parytetu; niespójne liczby speedupu |
| KonkursyMat | Aplikacja culture-bridge (FastAPI, Qloo) | 2 | Kontrakty API, mock transport, deterministyczny fallback; licencja MIT | Aplikacja, nie kernel |
| Arlity_sofas | Oferty i katalogi mebli | 2 | Brak kodu | Nie jest projektem software |

W `CPython-json` jest do naprawy prosty błąd: `scripts/build-cpython.sh` buduje domyślnie stary wariant SWAR, choć `docs/STATUS.md` zaleca split-scalar. Pełny przegląd 9 gałęzi znajduje się w [osobnym raporcie o CPython-json](cpython-json-review-report.md).

## Co z tego przenieść do CPython JSON i V8

### Najmocniejszy przenośny pomysł: split-chunk32-pre16

To najlepszy kandydat do upstreamu z całego konta. Patch dzieli skanowanie napisów według reprezentacji Unicode (1, 2 i 4 bajty na znak), robi skalarny pre-scan pierwszych 16 znaków i redukuje bloki po 32 znaki bez wczesnego wyjścia. Dzięki temu kompilator sam generuje wektory AVX2, bez intrinsics i bez `#ifdef`. Przy GCC 15 z PGO `make_scanner()` był szybszy niż w `main` o 90,19% na długim ASCII, 87,43% na Latin-1, 41,42% na BMP, 53,42% na szerokim Unicode i 11,43% na korpusie Twittera. Test `test_json` przeszedł 252 z 252 (3 pominięte), a porównania trzech par wariantów dały 7 696 z 7 696 zgodnych wyników [18]. Słabe strony są znane: przy GCC 14 i Clang 21 są regresje na sekwencjach escape i liczbach, brakuje pełnego builda wydaniowego (`--enable-optimizations --with-lto`), pomiaru `json.loads()` w aplikacji i testów na ARM64 oraz MSVC.

Kontekst dla upstreamu jest dobry. Python 3.15 wyszedł 9 października 2026 [10], a JIT w 3.15 daje od 4 do 12% przewagi, przy celu 20% na 3.17 [11]. PEP 836 został wycofany 19 października 2026 [11], a Rada Sterująca w czerwcu 2026 wstrzymała nowy rozwój JIT w gałęzi głównej [12]. JIT to więc obecnie zły cel dla nowego zespołu, a biblioteka standardowa i moduł `_json` pozostają otwarte. Pomysł na przyspieszenie stdlib `json` jest realny: Lemire zmierzył w listopadzie 2026 przepustowość standardowego `json` na poziomie około 0,28 GB/s, a `fastsimdjson` osiąga 8 GB/s na jednym rdzeniu [8] [9]. Rekomendacja: domknąć split-chunk32 (end-to-end, pyperformance, ARM64, MSVC), a potem przygotować jeden mały PR do CPythona. Nie rozszerzać równolegle zakresu na V8, parser NDJSON czy `LOAD_ATTR`; w repozytorium są dla nich eksperymenty, ale żaden nie jest gotowy.

### Metodyka hotport i walidacja sqlite_ultra

Hotport (`C_Rust`, gałąź `arena/01a047bc`) to wzorzec, który warto wykorzystać w każdym kolejnym projekcie: profiler wyznacza hot path, manifest opisuje kontrakt typów i wyjątków, testy różnicowe porównują wynik z Pythonem, a wejścia poza kontraktem (np. spoza ASCII) są kierowane do oryginalnej implementacji zamiast wyłączać całą funkcję (ADR-0005). Spike zaliczył 1 743 przypadki różnicowe bez rozbieżności i wykrył 5 z 5 celowo wstrzykniętych błędów [20]. Ma też cenną lekcję o granicy FFI: 281 ns dla łańcucha wywołań w Pythonie, 874 ns dla jednego wywołania FFI z całym blokiem pracy i 2 206 ns dla dwóch takich wywołań. Przenosić trzeba bloki pracy, nie pojedyncze helpery.

`sqlite_ultra` daje gotowy zestaw walidacji dla SQLite: porównanie digestów wyników zamiast hashowania czasu (CI miało kiedyś ten błąd, poprawiony 4 listopada 2026), fuzzcheck, threadtest3, ASan/UBSan/TSan i natywny `veryquick`. To dokładnie to, czego wymaga projekt SQLite [6]. Poprawa sortera (ORDER BY w pamięci) ma jednak wąski zasięg: nie dotyka JSON ani cache stron.

### Czego uczy reszta konta: prerejestracja, parytet i pułapka benchmarku

Quantlab jest najlepszym na koncie przykładem dyscypliny badawczej. Kryteria i hipotezy są zapisywane przed testem, a wyniki negatywne zostają w `experiments.jsonl`. Przykład: 27 wariantów strategii SMC było dodatnich w oknie doboru progów, ale tylko 1 z 27 przeszło świeży holdout, a DSR wyniósł 0,039. Dwa wcześniejsze „dobre” wyniki wycofano po wykryciu look-ahead. Wcześniejszy etap z 400 agentami dał DSR 7,7e-11 i ujemne Sharpe poza próbą [22]. Dla benchmarków wydajności oznacza to jedną zasadę: kryteria akceptacji (np. dopuszczalna regresja 2%) zapisać przed pomiarem, a wyniki nieudane zachować.

WIatrowe i Kaggle-breast pokazują wzorzec parytetu: checksumy dwóch implementacji i fallback, gdy środowisko nie ma natywnego modułu. Kaggle-breast ostrzega przy tym, że szybszy kernel metryki dał w całym przeszukaniu tylko 1,06–1,1×. W WIatrowe README podaje 32,3×/97×, a plik benchmarku 27,8×/76,6×, więc te liczby trzeba ujednolicić przed cytowaniem.

Jest też konkretny błąd do naprawy: w `Pokemon` (gałąź `arena/7911f950`, plik `arc-agi-3/baseline/scripts/benchmark_mp.py`) generator zapisuje rekordy przez `str(dict)`, czyli w reprezentacji Pythona z apostrofami, a summarizer czyta je przez `json.loads` i po błędzie parsowania cicho pomija wiersze [21]. Ten benchmark JSON nie mierzy więc niczego użytecznego. To zarazem dobra lekcja: każdy benchmark JSON trzeba walidować walidatorem JSON.

### Dlaczego nie V8, przynajmniej teraz

V8 w sierpniu 2025 przyspieszył `JSON.stringify` ponad dwukrotnie [13]. Jednocześnie w grudniu 2026 ujawniono CVE-2026-143945 (CVSS 9.8), use-after-free w parserze JSON w V8 14.6, który dotyczy Node.js 26.0–26.15.0 i 27 alpha, a `try/catch` przed nim nie chroni [15] [16]. Node.js używa simdjson w rdzeniu: wydanie 26.15.1 zawiera poprawkę Lemire'a rezerwującą padding simdjson w `parsePackageJSON` [14]. W Twoim repozytorium jest też eksperyment z flagą fast path V8: włączenie jej w tej samej binarce Node 26 skróciło serializację Twittera o 40,30%, ale sekwencje escape spowolniły o 12,64% [18]. Wnioski są dwa. Parser JSON w V8 jest aktywnym, wrażliwym obszarem, a nie zaniedbanym wąskim gardłem. Do akceptacji zmian potrzebny jest duży, szybko zmieniający się zespół Google, więc dla dwuosobowego zespołu AI z własnym harnessem Rust to gorszy cel niż SQLite.

## Lepszy pomysł: wąskie gardło JSON w SQLite

### Skala i gdzie leży koszt

SQLite jest używany w ponad bilionie baz danych [3], a kod źródłowy jest w domenie publicznej [6]. Funkcje JSON są wbudowane od 3.38.0 (22 lutego 2022) [2]. SQLite przechowuje JSON jako zwykły tekst, bez osobnego typu [1]. Od 3.45.0 (15 stycznia 2024) można zapisać wewnętrzne drzewo parsowania jako BLOB w formacie JSONB i wtedy parser nie jest potrzebny [1] [7]. Dokumentacja mówi jednak jasno:

> Most JSON functions do their internal processing using JSONB. So if the input is text, they first must translate the input text into JSONB. [1]

> SQLite's JSONB has O(N) time complexity for most operations in SQLite, just like text JSON. [...] There is space in the on-disk JSONB format to add enhancements and future versions of SQLite might include options to provide O(1) lookup of elements in JSONB, but no such capability is currently available. [1]

Funkcje agregujące (`json_group_array`, `json_group_object`) pracują na tekście [1], a warianty `jsonb_each` i `jsonb_tree` dodano dopiero w 3.51.0 (4 listopada 2025) [1] [2]. To wszystko dzieje się w aplikacjach mobilnych (np. synchronizacja JSON w PowerSync, gdzie `json_each` na dużych tablicach jest wolne [5]), w ustawieniach aplikacji, w telemetrii i na urządzeniach edge.

Temat ma historię. W 3.19.0 (22 maja 2017) SQLite dodał do `json_extract` cache parsowania tekstu [2]. Przy przebudowie na JSONB w 2023 użytkownik zgłosił na forum regresję 20% na `json_each` z tablicą 200 tys. aplikacji Steam; Richard Hipp potwierdził 16% regresji i naprawił ją w ciągu kilku godzin [4]. Wpis zmian 3.53.3 z 26 czerwca 2026 brzmi:

> Fixes for problems in 3.53.0 (and 3.53.1 and 3.53.2) mostly coming from AIs. [2]

Temat JSON w SQLite jest więc żywy, maintainerzy reagują na dobrze udokumentowane pomiary, a świeże zmiany pokazują, że jakość parsera i JSONB wciąż jest wrażliwa.

### Ile odzyskuje sam JSONB (pomiar własny)

Uruchomiłem benchmark w piaskownicy Manus: SQLite 3.45.1 z Pythona, baza w pamięci, 100 000 dokumentów po około 180 bajtów, najlepszy z trzech przebiegów. Ta sama tabela raz jako kolumna `TEXT`, raz jako `BLOB` z `jsonb(doc)`.

| Zapytanie | TEXT | JSONB | Przewaga JSONB |
|---|---:|---:|---:|
| `sum(json_extract(doc,'$.price'))` | 123,3 ms | 42,1 ms | 2,93× |
| `where doc->>'$.name' like ...` | 110,1 ms | 32,9 ms | 3,34× |
| `count(*) where json_valid(doc)` | 98,7 ms | 11,4 ms | 8,66× |
| `count(*) where json_type(doc,'$.tags')='array'` | 111,9 ms | 27,3 ms | 4,10× |
| `json_each(doc,'$.tags')` | 102,7 ms | 36,8 ms | 2,79× |
| `json_group_array(json_extract(doc,'$.id'))` | 116,4 ms | 33,4 ms | 3,48× |

Zysk 2,8–8,7× istnieje już dziś, ale wymaga zmiany schematu na JSONB i zmiany aplikacji, więc większość aplikacji go nie wykorzystuje. Dodatkowo nawet JSONB nie pomaga, gdy zapytanie filtruje po wartości zagnieżdżonego pola: bez indeksu trzeba przejść wszystkie wiersze.

### Trzy usuwalne wąskie gardła

**Wielokrotny parse tekstu.** Każda funkcja JSON na kolumnie TEXT parsuje cały dokument, nawet jeśli odczytuje jeden klucz. Pomysły: cache przekształconego JSONB w lookaside, kluczowany długością i hashem tekstu, wzorowany na cache z 3.19.0 [2]; albo ścieżka „extract during parse”, która odczytuje ścieżkę bez budowania pełnego drzewa. Guard powinien ograniczać budżet pamięci i obejmować pomiar regresji na `json_each`, jak w wątku z 2023 [4].

**O(N) wewnątrz dokumentu.** Autorzy sami zarezerwowali miejsce na O(1) [1]. Można dodać opcjonalny wariant JSONB z tablicą przesunięć dla dużych obiektów i tablic (powyżej progu), oznaczony flagą w nagłówku, tak żeby stare wersje nadal go czytały. Równoważnie: indeks wewnątrz dokumentu dla powtarzających się kluczy, budowany przy pierwszym parsowaniu i trzymany w tym samym BLOB-ie.

**Brak indeksu po ścieżce dla zapytań ad hoc.** Obecne obejście to wygenerowana kolumna z `json_extract` i indeks na niej, co wymaga znajomości ścieżek przy tworzeniu schematu. Dla zapytań ad hoc pozostaje skan. Pomysł: loadable extension z tabelą indeksową (ścieżka, wartość) → rowid, utrzymywaną triggerami; to działa bez zmian w rdzeniu i może od razu pokazać zysk. Drugim krokiem byłaby integracja z plannerem (wzorowana na FTS5/R*Tree), czyli wirtualna tabela JSON w JOIN.

Do tego warto dodać czwarty pomysł: przyspieszenie samej konwersji tekst → JSONB w `jsonbFromText`, z pominięciem ucieczek w stylu simdjson, ale w czystym ISO C z auto-wektoryzacją (Twoje `split-chunk32`) i NEON dla ARM. To ta sama technika, którą Lemire wprowadził do Node.js [14].

### Co już masz, czego brakuje innym

Typowy contributor do SQLite przyjdzie z pomysłem i pojedynczym benchmarkiem. Ty masz już: harness fuzzcheck, threadtest3, sanitizery, porównanie digestów i natywny zestaw testów TCL z `sqlite_ultra`; dyscyplinę testów różnicowych i routingu poza kontraktem z hotport; prerejestrację i rejestr wyników negatywnych z quantlab; wzorzec parytetu z WIatrowe. To przewaga, bo SQLite nie przyjmuje łat z internetu od przypadkowych osób i wymaga umowy o przekazaniu wkładu do domeny publicznej [6]:

> In order to keep SQLite in the public domain and ensure that the code does not become contaminated with proprietary or licensed content, the project does not accept patches from people who have not submitted an affidavit dedicating their contribution into the public domain. [6]

Dokumentacja dodaje też, że patch jako proof-of-concept jest mile widziany, ale zespół może go przepisać [6]. Dlatego pierwszy krok to rozszerzenie loadable, a nie patch rdzenia.

### Plan pierwszych eksperymentów

1. Zbuduj natywny stock SQLite w najnowszej wersji 3.53.4 (24 lipca 2026) [2] i powtórz tabelę TEXT vs JSONB na swoich maszynach, z porównaniem digestów wyników. Zapisz surowe artefakty rund i środowisko, jak w sqlite_ultra.
2. Dodaj realne obciążenia: oficjalne testy JSON z drzewa SQLite, scenariusz PowerSync (synchronizacja wielu dokumentów), tablica 170 tys. elementów jak w wątku z 2023 [4] i NDJSON z telemetrii.
3. Prototyp A (rozszerzenie, bez zmian rdzenia): indeks (ścieżka, wartość) → rowid. Mierz całkowity czas zapytania, nie sam kernel, oraz koszt zapisu (write amplification) i pamięć.
4. Prototyp B (rdzeń, mały patch): cache parsowania dla TEXT wzorowany na 3.19.0 [2]. Kryteria przed pomiarem: brak regresji na `json_each`, neutralność na `speedtest1` i pełnym zestawie TCL, dodatni zysk na 80% scenariuszy.
5. Walidacja: fuzzcheck/jfuzz, threadtest3, ASan/UBSan/TSan, `all.test`, porównanie digestów (nigdy hashowania czasu).
6. Publiczny krok: post na forum SQLite z proof-of-concept, liczbami z 2–3 platform (x86, ARM64, Windows), wynikami negatywnymi i oceną kompatybilności formatu JSONB. Affidavit dopiero, gdy maintainerzy wyrażą zainteresowanie.

## Porównanie kierunków

| Kierunek | Zasięg | Wąskie gardło | Możliwy zysk | Bariera dla Twojego zespołu | Werdykt |
|---|---|---|---|---|---|
| JSON w SQLite | Ponad 1 bln baz: telefony, OS, przeglądarki, aplikacje [3] | Parse TEXT przy każdym wywołaniu, O(N) w JSONB, brak indeksu ścieżek [1] | Zmierzone 2,8–8,7× z samego JSONB; indeks: z O(N) do O(log N) | Średnia; masz już walidację | Rekomendacja główna |
| CPython stdlib json | Każdy program w Pythonie | Skaner napisów (około 0,28 GB/s) [8] | Split-scalar: 9–30% na korpusach; chunk32: 11–90% na skanerze [18] | Średnia; JIT wstrzymany, stdlib otwarty [11] [12] | Kontynuować równolegle, mały PR |
| V8 JSON | Chrome, Node.js, Android WebView, Electron | Parser w C++; ostatnio 2× szybszy stringify [13] i CVE 9.8 [15] | Niejasny | Bardzo wysoka (zespół Google) | Nie teraz |
| hotport jako narzędzie | Deweloperzy Pythona | Koszt FFI, szeroka semantyka Pythona | 6,8–8,9× na mikro-funkcjach [20] | Średnia (wymaga produktu) | Równolegle jako narzędzie |
| Lekkie parsery JSON dla IoT (np. cJSON) | Firmware urządzeń wbudowanych | Brak wektoryzacji na Cortex-M/RISC-V | Nie badany w tej analizie | Niska/średnia | Rezerwa, gdyby SQLite nie zadziała |

DuckDB i Polars nie są w tej chwili dobrym celem: JSON jest tam już obsługiwany szybkimi parserami (DuckDB używa yyjson [17]) przez duże zespoły. Największa luka leży w SQLite, który działa w najwęższych urządzeniach i jest utrzymywany przez mały zespół.

## Porządki w repozytoriach

Publiczne logi NASK, a także kopie w `Gemma-konkurs` i `Smak-Domu-Konkurs`, zawierają nazwy hostów, trasy i hipotezy z sond wobec żywych serwisów, choć raporty nie potwierdzają żadnej podatności. Warto je przejrzeć i ograniczyć przed kolejnymi publikacjami. `quantlab`, `CPython-json`, `sqlite_ultra` i `Pokemon` nie mają licencji głównej, więc przed ewentualnym użyciem przez innych warto dodać licencję (dla SQLite sprawa jest prosta: domena publiczna [6]). W `CPython-json` domyślny build w `scripts/build-cpython.sh` nadal buduje stary wariant SWAR, choć `docs/STATUS.md` zaleca split-scalar; to najprostsza naprawa, żeby inne AI nie odtwarzały złej ścieżki.

## References

[1]: https://www.sqlite.org/json1.html "SQLite JSON Functions And Operators"
[2]: https://www.sqlite.org/changes.html "SQLite Release History"
[3]: https://www.sqlite.org/mostdeployed.html "SQLite: Most Widely Deployed and Used Database Engine"
[4]: https://sqlite.org/forum/forumpost/15d6bd9cd37202a7 "SQLite User Forum: Performance Regression After JSON Caching Change"
[5]: https://docs.powersync.com/client-sdks/advanced/query-json-in-sqlite "PowerSync: Query JSON in SQLite"
[6]: https://www.sqlite.org/copyright.html "SQLite: Copyright"
[7]: https://sqlite.org/jsonb.html "SQLite JSONB: binary representation of JSON"
[8]: https://lemire.me/blog/2026/11/14/reading-json-at-277-gb-s-in-python/ "Lemire: Reading JSON at 277 GB/s in Python"
[9]: https://github.com/simdjson/fastpysimdjson "fastpysimdjson"
[10]: https://docs.python.org/3/whatsnew/3.15.html "What's New In Python 3.15"
[11]: https://peps.python.org/pep-0836/ "PEP 836: JIT Go Brrr, withdrawn"
[12]: https://lwn.net/Articles/1090385/ "LWN: A pause for the Python JIT"
[13]: https://v8.dev/blog/json-stringify "V8: How we made JSON.stringify more than twice as fast"
[14]: https://nodejs.org/en/blog/release/v26.15.1 "Node.js v26.15.1 release"
[15]: https://nodejs.org/en/blog/vulnerability/december-2026-json-parse-vulnerability "Node.js: December 2026 JSON parse vulnerability"
[16]: https://www.dynatrace.com/news/security-alert/node-js-26-json-parse-remote-code-execution-vulnerability-cve-2026-143945/ "Dynatrace: Node.js 26 JSON parse remote code execution CVE-2026-143945"
[17]: https://duckdb.org/2023/03/03/json.html "DuckDB: JSON in DuckDB, built on yyjson"
[18]: https://github.com/peteraangelic-pixel/CPython-json/tree/443a1a5 "CPython-json, gałąź arena/52a636e5: split-chunk32-pre16"
[19]: https://github.com/peteraangelic-pixel/sqlite_ultra/tree/e6ba842 "sqlite_ultra, gałąź c-port-3533-port"
[20]: https://github.com/peteraangelic-pixel/C_Rust/tree/c11e16c "C_Rust, gałąź arena/01a047bc: hotport"
[21]: https://github.com/peteraangelic-pixel/Pokemon/blob/arena/7911f950-pokemon/arc-agi-3/baseline/scripts/benchmark_mp.py "Pokemon, benchmark_mp.py"
[22]: https://github.com/peteraangelic-pixel/quantlab "quantlab: platforma badawcza tradingu"
