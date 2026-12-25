# Przegląd gałęzi repozytorium CPython-json

Stan na 25 grudnia 2026 r. Repozytorium jest laboratorium eksperymentów wydajności skanera JSON w CPythonie, a nie gotową poprawką produkcyjną. Sterownik Rust generuje przypadki, kontroluje zgodność i mierzy warianty; zmiany CPythona przechowywane są głównie jako łatki. Najbardziej uzasadnionym kierunkiem dalszej walidacji pozostaje split-scalar. Wyniki wskazują jednak różne zwycięskie warianty zależnie od danych, a wymagane testy na drugiej architekturze i pełnym przepływie nie są zakończone. [origin/main: `docs/PLAN.md:7–9,23–38`; `docs/STATUS.md:8–13`]

## Gałęzie i ich stan

| Ref | HEAD | Rola | Co wnosi | Ocena |
|---|---|---|---|---|
| `origin/main` | `e59339e` | Główna linia laboratorium | Sterownik, testy różnicowe, łatki SWAR i split-scalar, CI oraz archiwum wyników GCC 14/15. HEAD jest zgodny z lokalnym `main`; czyste drzewo. | Aktualny punkt odniesienia. Split-scalar jest kandydatem do dalszych pomiarów, nie zatwierdzoną poprawką upstream. |
| `origin/arena/52a636e5-cpython-json` | `443a1a5` | Eksperyment split-chunk32-pre16 | Prototyp blokowego skanowania 32 znaków z pre-scanem 16 znaków, raport odkrycia i szkic zgłoszenia upstream. 13 commitów własnych, 29 commitów main nieobecnych; gałęzie rozbieżne. | Ciekawy eksperyment, ale dane wynikowe opisano w dokumentacji bez odpowiadających surowych artefaktów. Main przejął split-scalar, nie chunk32. |
| `origin/arena/6c353dcb-cpython-json` | `aead20e` | SIMD/SWAR v2 i NEON v3 | Łatki SSE2/SWAR dla x86 oraz NEON dla AArch64, diagnostyka CI i raporty. W porównaniu drzew z main: 62 ścieżki, w tym usunięcie starszych artefaktów. | Wyniki x86 obiecujące, lecz testy w dwóch runach pominięto; NEON nie uruchomiono na ARM. Rozbieżność callcost i strata `json_numbers` wymagają wyjaśnienia. |
| `origin/codex/compiler-isolation` | `7a4eaad` | Izolacja wpływu kompilatora i wektoryzacji | Harness porównujący bazowy i łatany moduł `_json` oraz wariant z wyłączoną wektoryzacją; sześć commitów własnych. | Mocny dowód warunkowej zależności od GCC/ustawień wektoryzacji w kontrolowanym module, nie pełny test CPythona ani diagnoza pojedynczej pętli. |
| `origin/codex/pgo-lto-matrix` | `e08f7d0` | Archiwum macierzy PGO/LTO | Raport, surowe pomiary 12 rund i logi czterech konfiguracji; ref jest przodkiem main, bez commitów własnych względem main. | Użyteczny zapis historyczny. Pierwotna macierz splata PGO z `-fno-semantic-interposition`, więc nie izoluje samego PGO. |
| `origin/codex/scanner-patch-pgo` | `b20c182` | Wczesny pomiar łatki SWAR przy PGO | Łatka skanowania słowami, testy i archiwum benchmarków; ref jest przodkiem main. | Dobry sygnał dla długich ciągów 1-bajtowych na jednym środowisku; ograniczona przenośność i brak LTO/pełnego przepływu. |
| `origin/codex/scanner-portability` | `0d5d034` | Archiwum walidacji split-scalar/SWAR | Wyniki GCC 15.2 PGO+LTO i GCC 14.x; ref jest przodkiem main, jego drzewo jest identyczne z drzewem `origin/main`. | Raportowane kompromisy są istotne, ale nie ma ARM64, drugiej maszyny ani sparowanego testu wpływu LTO. |
| `origin/codex/scanner-profile` | `c6bd6df` | Izolacja wpływu PGO na moduł `_json` | Cztery warianty modułu i diagnostyka GCC; ref jest przodkiem main. | Silny, lokalny dowód utraty wektoryzacji w GCC 15.2 z PGO; przyczyna transformacji kompilatora i zakres uogólnienia pozostają otwarte. |
| `origin/codex/scanner-three-way` | `8992c3f` | Porównanie baza/SWAR/split-scalar | Sparowane benchmarki oraz zgodność; ref jest przodkiem main. | Pokazuje komplementarne profile wydajności. Main zawiera późniejsze wyniki i pełniejsze kontrole. |

HEAD-y, relacje przodków i statystyki diff pochodzą z odczytowych kontroli Git opisanych w wynikach przeglądu. Refy `codex/*` poza compiler-isolation są historycznymi przodkami aktualnej linii; ich wyniki należy czytać w kontekście późniejszych zapisów na main. Refy `arena/*` są rozbieżne z main i nie stanowią prostych gałęzi do scalenia.

## Ustalenia i dowody

### Kod projektu to laboratorium; poprawki CPythona są łatkami

Kod Rust porównuje dekodowanie i prowadzi pomiary, a skrypt worker mierzy `json.loads()` (`src/main.rs:92–218`; `scripts/worker.py:17–32,50–58,84–95`). Łatki CPythona są osobnymi artefaktami: SWAR w `deliverables/cpython-json.patch:49–70,89–100`, split-scalar w `experiments/cpython-json-split-scalar/split-scalar.patch:7–41,62–80`. Repozytorium nie zawiera produkcyjnej integracji tych zmian z zewnętrznym CPythonem. Plan nadal nazywa split-scalar kandydatem do walidacji (`docs/PLAN.md:29–38`).

Domyślny wariant `candidate` w `scripts/build-cpython.sh:64–68` nadal aplikuje starą łatkę SWAR oraz łatkę importlib. Split-scalar buduje się osobno przez `BUILD_VARIANTS="main split-scalar"` (`scripts/build-cpython.sh:79–83`). README eksponuje wyniki starszej łatki SWAR (`README.md:13–16`), więc zwykłe odtworzenie domyślnego kandydata nie weryfikuje rekomendowanego obecnie split-scalar.

### Warianty wygrywają na różnych obciążeniach

W zapisanym przebiegu GCC 15.2 PGO+LTO split-scalar skracał medianę czasu `json.loads()` o 9,08% dla Twittera i 29,54% dla szerokiego Unicode, ale wydłużał ją o 1,79% dla krótkich pól. SWAR skracał czas długiego ASCII o 70,90% i Latin-1 o 71,70%, wobec odpowiednio 18,05% i 17,96% dla split-scalar. Są to wyniki konkretnych korpusów i konfiguracji, nie jedna uniwersalna przewaga (`results/actions/51695802573/gcc15-release/bench.json`; podsumowanie konfiguracji: `README.md:3,18–22`).

Wcześniejsze porównanie trzech wariantów przy GCC 15.2 bez LTO również pokazuje ten podział: SWAR uzyskał 76,31% oszczędności dla długiego ASCII, split-scalar 15,08% dla Twittera i 57,77% dla szerokiego Unicode. Krótkie pola dawały odpowiednio 0,53% i 2,80% oszczędności (`results/actions/51683346085/bench.json`; konfiguracja i walidacja: `environment.txt:46–62`, `validation.txt:1–20`).

### Wyniki wiążą się z zachowaniem kompilatora

W izolacji modułu GCC 15.2 przy celu `x86-64-v3` patch wypadał gorzej od bazy na ASCII o 0,62% i Latin-1 o 5,27%; po wyłączeniu wektoryzacji całego `Modules/_json.c` patch uzyskał odpowiednio 61,38% i 62,78% oszczędności. GCC 14.3 w tym samym typie testu uzyskał z łatką 62,31% i 62,60%. Diagnostyka GCC 15 wskazywała wektoryzację pętli bazowej, a GCC 14 nie raportował wektoryzacji tej samej lokalizacji (`results/actions/51525552800/gcc/default-base-vectorization.txt:4–6`; porównania surowe w katalogach `gcc/` i `gcc-14/`). Flaga obejmowała cały plik, więc wynik nie izoluje wyłącznie pętli skanera.

Osobny eksperyment PGO zapisał dla GCC 15.2 przejście od 119 linii z rejestrami YMM/ZMM bez PGO do zera z PGO oraz diagnostykę „unsupported control flow in loop” (`results/actions/51612845344/vector-widths.txt:1–4`; `diagnostics.txt:1–21`). To dowód dla jednej konfiguracji modułu, bez LTO. Późniejszy main zawiera dokładniejsze pełne buildy, lecz także one nie rozstrzygają przyczyny transformacji GCC.

### Status split-chunk32 i SIMD

Dokumentacja gałęzi Arena opisuje pre-scan 16 znaków i skan blokami po 32 oraz wyniki runu 51699606952: m.in. +11,43% dla Twittera przy GCC 15.2 PGO. Raport jawnie wymienia brak pełnego PGO+LTO, ARM64, Windows/MSVC i bytes (`docs/SPLIT_CHUNK32_DISCOVERY.md:21–60,64–95,110–116`). Nowszy main nie zawiera patcha chunk32. Liczb nie da się tu niezależnie przeliczyć z surowych plików tej gałęzi.

Gałąź SIMD raportuje mocne przyspieszenia v2 na długich tekstach x86, ale dwa runy CI miały `run_tests=0`, a raport PGO pokazuje też paired −3,51% dla `json_numbers`. Workflow ARM64 jest przygotowany, lecz pomiary są oznaczone jako selekcyjne i `continue-on-error`; wyników wykonania NEON nie ma (`results/actions/51704480481/README.md:3–6,14–29`; `51704492249/README.md:3–6,14–29,31–58`; `.github/workflows/arm64.yml:3–13,33–37,59–121`). Dodatkowo `docs/SCANSTRING_SIMD.md:65–71` podaje inny koszt wywołania niż `results/local/2026-12-25/callcost.txt:1–7`, a etykiety v2/v3 są niejednoznaczne (`environment.txt:1–9`).

### Kontrole poprawności są szerokie, ale nie zastępują pełnej walidacji

Sterownik generuje 30 160 przypadków różnicowych i sprawdza zgodność kolejności wyników przy jednym i trzech wątkach (`src/data.rs:47–140,204–220`). Test bezpośredniej zgodności split-scalar obejmuje 7 696 przypadków (`experiments/cpython-json-split-scalar/parity.py:8–22,25–73`). Zapisane runy main zaliczają `test_json`, zwykle 252 testy z 3 pominiętymi (`results/actions/51695802573/gcc15-release/test-split-scalar.txt:1–13`). Nie są to pełne testy wydaniowe CPythona ani pomiar aplikacji od wejściowych bajtów do wyjściowych.

W tej sesji lokalne `cargo test --release --locked` przeszło 6/6 testów. Zalecana komenda `cargo run --release --locked -- report results/rust/{cpython,paired}.json results/actions/51490867986/*.csv` poprawnie odczytała i podsumowała zapisane próbki. Drzewo Git pozostało czyste.

## Ryzyka metodologiczne i kodowe

- Główne wyniki pochodzą z x86-64, niewielu maszyn i pojedynczych buildów wariantu. Brakuje końcowej replikacji na drugiej maszynie lub ARM64 oraz pomiaru pełnego przepływu, które wskazują `docs/STATUS.md:11–13`.
- Warunki między seriami różnią się: modułowe buildy i pełne buildy CPythona, PGO bez LTO i PGO+LTO, kompilatory i procesory. Nie wolno przypisywać różnicy samemu LTO na podstawie porównania odmiennych runów.
- Pierwotna macierz PGO/LTO sprzęgała PGO z `-fno-semantic-interposition` (`results/actions/51605568976/environment.txt:14–89`). Późniejsza izolacja ogranicza tę niepewność, ale nie wyjaśnia mechanizmu kompilatora.
- W gałęzi chunk32 wyniki są deklaracjami raportu bez przechowanych surowych próbek do niezależnego przeliczenia. W gałęzi SIMD brakuje surowych rund benchmarków w repo, są niespójne wartości callcost, a `git diff --check` zgłosił końcowe spacje w patchach i adnotacjach.
- Profile w pełnym przebiegu GCC 15.2 miały różne liczby testów treningowych: baza i split-scalar 10 623, SWAR 10 625 (`results/actions/51695802573/gcc15-release/README.md:3`; `profile-split-scalar.txt:3–4`).
- CI pomiarów kosztownych jest w części manual-only (`.github/workflows/scanner-portability.yml:1–4`; `.github/workflows/scanner-pgo.yml:1–8`). Nie zapewnia to automatycznego odtworzenia pełnych benchmarków przy każdej zmianie.

## Priorytetowe następne kroki

1. Zgodnie z `docs/PLAN.md:23–38`, wykonać pełną walidację split-scalar na drugiej maszynie, w tym ARM64, oraz pomiar end-to-end bajty-wejściowe do bajty-wyjściowe. Zachować identyczne korpusy, profile i warunki builda dla porównywanych wariantów.
2. Uruchomić wymagane testy CPythona i testy łatki w końcowym buildzie każdego kandydata. Ujednolicić zbiór treningowy PGO i jawnie potwierdzić obecność/użycie profilu oraz brak ostrzeżeń profilu.
3. Rozstrzygnąć straty i rozbieżności przed wyborem implementacji: krótkie pola i escape dla split-scalar, `json_numbers` dla SIMD, sprzeczne wartości callcost, a także brakujące surowe artefakty chunk32. Archiwizować próbki rund, środowisko i wygenerowany kod maszynowy.
4. Porównać SWAR, split-scalar i chunk32 według tych samych kryteriów akceptacji, obejmujących częste obciążenia i dopuszczalną regresję (`docs/PLAN.md:23–26`). Dopiero potem przygotować pojedynczy, minimalny patch do upstream wraz z testami i kompletnym raportem.
5. Przed ewentualną integracją rozstrzygnąć, czy usunięcia historycznych artefaktów z gałęzi SIMD są zamierzone; zachować archiwalne dowody pomiarów i włączyć przynajmniej lekkie kontrole zgodności do automatycznego CI.
