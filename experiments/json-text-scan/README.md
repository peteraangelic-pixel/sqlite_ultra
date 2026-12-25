# Eksperyment skanowania tekstowego JSON w SQLite Ultra

Manus zmierzył nawet około 8× i więcej na wybranych zapytaniach po zmianie reprezentacji danych na JSONB. Ten eksperyment mierzy osobną zmianę kodu parsera. Bazowa i zmodyfikowana biblioteka dostają identyczny tekst, ten sam SQL i te same flagi. Porównania wykonano w ramach każdej maszyny.

## Zmiana i wynik

Eksperymentalna łatka pomija zwyczajne bajty napisu w blokach po osiem przed konwersją TEXT do JSONB. Najpierw stary skaner sprawdza pierwsze 24 bajty tekstu. Odczyty słowa są ograniczone znaną długością danych. Obsługa znaków specjalnych zostaje po stronie oryginalnego parsera. Wcześniejszy wariant rozpoznawczy używał 12 bajtów. Wersja z 24 bajtami kompiluje się z oficjalnym SQLite 3.53.4 i z SQLite Ultra 3.51.1 z zachowaniem oryginalnego sortera Rust/Rayon.

Oszczędność mediany czasu względem niezmienionej biblioteki, w 12 przeplatanych parach. Dla Twittera i CITM mierzona operacja to konwersja całego wejścia TEXT do JSONB i odczyt długości wyniku.

| Obciążenie | Ultra na Intel 6975P-C | SQLite 3.53.4 na AMD EPYC | SQLite 3.53.4 na Intel 8573C |
| --- | ---: | ---: | ---: |
| Duże tablice TEXT | **+12,53%** | −2,09% | +9,74% |
| Bardzo duże dokumenty, tablice i długie napisy | **+15,92%** | −2,06% | +15,55% |
| Małe dokumenty TEXT | −2,85% | −5,98% | +0,71% |
| Kontrola małych dokumentów JSONB | +0,16% | +1,02% | +1,30% |
| Walidacja tekstu z sekwencjami ucieczki | **−11,71%** | −5,52% | −4,22% |
| Konwersja Twittera | −3,41% | −3,77% | +2,08% |
| Konwersja katalogu CITM | −1,57% | −0,97% | +1,15% |

W każdej serii 23 240 dokumentów dało identyczne bajty JSONB, wyniki walidacji i pozycje błędu. Porównania agregatów sprawdzano podczas benchmarku. Lokalna kontrola oficjalnego SQLite z ASan i UBSan przeszła ten sam zbiór bez zgłoszeń. Test wykorzystuje niepełny zestaw kontroli SQLite i nie obejmuje pełnego zestawu TCL.

**Decyzja.** Zostawić kod jako eksperyment. Straty dla sekwencji ucieczki powtórzyły się na każdej maszynie. Na rzeczywistych dokumentach rezultat zmienia znak między runnerami, a w pomiarze samego SQLite Ultra oba dokumenty zwolniły. Próby lokalne z progami 12 i 24 też wykazały straty dla walidacji. Przyspieszenie dużych syntetycznych tablic uzasadnia osobną analizę kosztu pierwszej konwersji w tym scenariuszu, bez wdrażania ogólnej zmiany skanera. Zalecany kolejny test to konkretne zapytanie z rzeczywistej aplikacji, z porównaniem TEXT, stock JSONB i najlepszego dostępnego planu indeksowego przed wyborem następnej zmiany kodu.

[Przebieg Ultra i SQLite na AMD](https://github.com/peteraangelic-pixel/sqlite_ultra/actions/runs/51760426666) · [Wcześniejsza próba SQLite na Intel](https://github.com/peteraangelic-pixel/sqlite_ultra/actions/runs/51760280831) · [Próbki, kompilatory i środowisko](results/)

## Odtworzenie

Ustaw zmienne `TWITTER` i `CITM` na dokumenty z przypiętej rewizji simdjson `980f2ad3`. Skrypt pobiera i weryfikuje oficjalne źródła lub używa wersji `Best` z repozytorium. Obie biblioteki kompiluje identycznym zestawem flag dla wybranego źródła.

```bash
bash experiments/json-text-scan/run.sh "$TWITTER" "$CITM" work/scanner stock
bash experiments/json-text-scan/run.sh "$TWITTER" "$CITM" work/scanner ultra
```

[Raport standardowego JSONB od Manusa](../../docs/sqlite-jsonb-x86-validation-2026-12-25.md) · [Równoległa walidacja CPythona na ARM64](https://github.com/peteraangelic-pixel/CPython-json/tree/df9da06/results/actions/51759945567)
