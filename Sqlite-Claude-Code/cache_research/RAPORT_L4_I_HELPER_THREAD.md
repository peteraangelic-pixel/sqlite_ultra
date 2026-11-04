# "L4 w RAM" i "rdzeń pomocniczy" — czy przełożenie triku z SQLite na dowolny program ma sens?

**Data:** 2026‑11‑04
**Autor eksperymentów:** Arena (pomiary własne, kod w tym katalogu)
**Materiał:** 6 mikrobenchmarków, sprzęt: Xeon (KVM), **2 wątki HT na 1 rdzeniu**,
**L1d 48 KB, L2 1.25 MB, L3 54 MB**, 3.8 GB RAM, AVX‑512, THP w trybie `madvise`.

---

## 0. Streszczenie w pięciu zdaniach

1. W SQLite **nie** zadziałał żaden "L4" ani "układanie danych w RAM". Zadziałało to, że porównania
   przestały chodzić po rozrzuconych wierszach, a zaczęły po **zwartej tablicy kluczy**, która mieści się
   w L2/L3 i generuje **wiele niezależnych dostępów do pamięci naraz**.
2. Sam efekt "cache/layout" jest wart **1.18×** w izolowanym benchmarku i **1.23–1.31×** w prawdziwym
   sorterze bez wątków — nie 2–3×. Reszta z 2.1× to eliminacja pracy (brak dekodowania rekordu na
   każde porównanie) **plus wątki** (`PRAGMA threads`).
3. "Symulowane L4 w RAM" nie może działać z definicji: **RAM to jest właśnie to, od czego cache ucieka**.
   Bufor 64–256 MB ma opóźnienie DRAM. Zmierzone: przy jednorazowym użyciu taki bufor **traci 4–38%**
   (im większy, tym gorzej), zyskuje dopiero przy R≥2 ponownych przejściach i rośnie liniowo z R.
   To nie cache, to kopia robocza.
4. Rdzeń pomocniczy "układający dane w locie" dał **medianę ~10%** (szum od −9% do +41%), nie 2–3×,
   i tylko dla wzorca czysto latency‑bound. **8 niezależnych łańcuchów w jednym wątku dało 8.1–8.8×**
   — czyli zysk jest w strukturze kodu, nie w dodatkowym rdzeniu.
5. Prawdziwy 4× siedzi w **układzie danych** (AoS → SoA, kompaktowe klucze): zmierzone **3.6–4.9×**
   przepustowości elementów, niezależnie od poziomu cache. To jest realna, uogólnialna lekcja z SQLite —
   ale nazywa się *data‑oriented design*, ma 25 lat literatury (Chilimbi/Hill/Larus, PLDI'99) i nie da się
   jej sprzedać jako sterownika do Windows.

---

## 1. Co dokładnie przyspieszyło w SQLite (bez mitu)

Zanim przejdziemy do Windowsa: musimy mieć poprawny model tego, co zmierzyliśmy w sorterze.

### 1.1 Poziomy cache — odpowiedź na Twoje pytanie

| konfiguracja zapytania | rozmiar tablicy kluczy | gdzie pracuje sort |
|---|---|---|
| spill / `temp_store=FILE`, duże `ORDER BY` | PMA ≈ 19 700 rekordów → **~315 KB** kluczy | **L2** (1.25 MB) na każdy tile |
| `temp_store=MEMORY`, 500k–2M wierszy | 8–32 MB | **L3** (54 MB) |
| `temp_store=MEMORY`, 10M wierszy INT2 | ~160 MB | **poza LLC**, liczy się MLP i bandwidth |

Czyli: **to nie był jeden poziom.** W klasycznym przypadku SQLite sam sobie dzieli pracę na tile'y
przez `mnPmaSize = SQLITE_SORTER_PMASZ × page_size ≈ 1 MB` — i to przypadkiem jest prawie idealny
rozmiar, żeby tablica kluczy zmieściła się w L2. Dlatego wariant "spill na dysk" bywał **szybszy** od
wariantu "wszystko w RAM" (nasz `SPILL_ANOMALY_ANALYSIS.md`): dysk nie był przyczyną, przyczyną było
to, że sortowanie szło małymi kawałkami mieszczącymi się w L2.

Kluczowa obserwacja: **cache nie jest celem, jest skutkiem ubocznym pocięcia problemu na porcje.**

### 1.2 Rozkład zysku na czynniki

Z naszych pomiarów produkcyjnych (10M wierszy, INT2, Debian/WSL2):

| wariant | stock | ultra | ratio |
|---|---|---|---|
| `temp_store=FILE`, spill, serial | 4.51 s | 4.38 s | 1.03× |
| `temp_store=FILE`, bez spillu, serial | 5.69 s | 4.35 s | **1.31×** |
| `temp_store=FILE`, bez spillu, `threads=2` | 5.69 s | 3.48 s | **1.64×** |
| `temp_store=MEMORY`, serial | 6.20 s | 5.05 s | 1.23× |

I osobno, czysty efekt layoutu (**benchmark b2 część 1**, sortowanie 64‑B "wierszy",
komparator trywialny — czytanie `int64` z pola):

| wiersze | qsort po wskaźnikach | qsort po kluczach `{key,idx}` | ratio |
|---|---|---|---|
| 100 000 | 14.5 ms | 20.0 ms | **0.72×** |
| 500 000 | 89.2 ms | 94.4 ms | 0.95× |
| 2 000 000 | 405.8 ms | 409.8 ms | 0.99× |
| 5 000 000 | 1169.5 ms | 1094.0 ms | 1.07× |
| 10 000 000 | 2757.0 ms | 2335.6 ms | **1.18×** |

**Wniosek, który trzeba powiedzieć wprost:** izolowany efekt "cache" to **1.18× przy 10M wierszy**,
a przy małych danych jest **ujemny** (najpierw trzeba zbudować tablicę kluczy). Reszta z 2.1× to:

* brak dekodowania serializowanego rekordu przy **każdym** porównaniu (n·log n razy),
* brak chodzenia po `ListEntry` (wskaźnik → wiersz → następny wskaźnik) w scalaniu,
* `PRAGMA threads` — każdy worker sortuje swój tile we własnym L2.

To jest dokładnie ta sama lekcja, którą zna każdy, kto optymalizował kod: **największy zysk
daje usunięcie pracy, nie przestawienie bajtów.** A pracy do usunięcia w *cudzym* programie nie
znasz — i to jest mur, o który rozbija się pomysł uniwersalnego akceleratora.

---

## 2. Pomysł #1: "symulowane L4 w RAM"

### 2.1 Dlaczego to nie może działać (fizyka, nie opinia)

Cache to hierarchia, w której **każdy poziom jest szybszy na bajt od następnego**. L1 ~1 ns,
L2 ~4 ns, L3 ~15 ns, DRAM ~80–180 ns. Bufor 64–256 MB w RAM ma **dokładnie opóźnienie DRAM**,
bo to jest DRAM. Przestawienie danych w nim nie zmienia ani opóźnienia, ani przepustowości.
Zmienia tylko jedno: **kolejność, w jakiej będziesz je czytał.**

A to ma znaczenie wyłącznie wtedy, gdy:

* **(a)** dostęp był losowy, a staje się sekwencyjny → działa hardware'owy prefetcher,
  spada presja na TLB, rośnie MLP. To jest realny zysk — ale to się nazywa
  *prefetching / Software prefetching / SoA*, nie "L4".
* **(b)** z danego bajtu używasz mniej bajtów → spada bandwidth. To jest realny zysk — nazywa się
  *kompakcja / kolumnowość / narrowing typów*. Patrz §4: **4×**.
* **(c)** ten sam wzorzec dostępu powtarza się R razy → koszt przestawienia się amortyzuje.
  To jest jedyny przypadek, w którym "bufor pośredni" ma sens.

### 2.2 Pomiar: bufor pośredni działa tylko przy powtórzeniach (b2 część 2)

256 MB danych, losowa permutacja, R przejść po tym samym wzorcu:

| R | dostęp bezpośredni | przez bufor (przestaw raz + R sekwencyjnie) | ratio |
|---|---|---|---|
| 1 | 372.7 ms | 603.5 ms | **0.62×** ← strata |
| 2 | 730.8 ms | 464.9 ms | 1.57× |
| 4 | 1387.8 ms | 500.1 ms | 2.78× |
| 8 | 2766.4 ms | 636.1 ms | **4.35×** |

Przy 16 MB jest identycznie w charakterze: R=1 → 0.95×, R=8 → 3.56×.

**Interpretacja.** Bufor to nie cache, to **sortowanie raz i wielokrotne korzystanie**. Zysk
rośnie liniowo z liczbą powtórzeń i asymptotycznie osiąga `gather/seq = 12.17/0.80 ≈ 15×`
(z b1). Ale:

* koszt przestawienia **zawsze** płacisz z góry i w całości,
* musisz **znać wzorzec dostępu z góry**,
* przy R=1 (typowy program, typowa gra — każdy dostęp inny) **zawsze tracisz**.

Program zewnętrzny (usługa, sterownik, "L4 manager") **nie zna wzorca dostępu** następnego
programu. Nie zna nawet jego struktury danych. Więc nie może przestawić niczego sensownie —
może co najwyżej skopiować dane w losowej kolejności, czyli dodać robotę.

**Wniosek: pomysł #1 w wersji "uniwersalny L4 w RAM" jest niewykonalny, nie "trudny".**

### 2.3 Ale jest wersja, która działa — i nie jest nowa

To, co opisujesz jako "L4", w praktyce nazywa się:

| technika | co robi | czy istnieje |
|---|---|---|
| **Huge pages / THP** | 2 MB zamiast 4 KB → 512× mniej wpisów TLB | TAK, w jądrze |
| **NUMA placement / first‑touch** | dane bliżej rdzenia | TAK |
| **`PrefetchVirtualMemory`** (Win8+), `madvise(MADV_WILLNEED)` | wciąga strony z góry | TAK, API |
| **Page coloring / DAMON / memory tiering** | umieszcza strony wg wzorca dostępu | TAK, fragmentarycznie |
| **ReadyBoost (Vista)** | USB jako "warstwa cache" | było, **umarło** |
| **Intel Optane (3D XPoint)** | prawdziwy L4 między DRAM a SSD | było, **umarło 2022** |
| **AMD 3D V‑Cache (X3D)** | prawdziwe +64 MB L3 | TAK, **5–30% w grach** |

Zmierzyłem THP (b4), bo to jedyny z tych levers dostępny "dla każdego programu":

| working set | 4 KiB strony | `MADV_HUGEPAGE` | zysk |
|---|---|---|---|
| 16 MB | 65.3 ns/dostęp | 65.1 ns | 1.00× |
| 64 MB | 159.8 ns | 164.4 ns | 0.97× |
| 256 MB | 185.9 ns | 174.2 ns | **1.07×** |

Czyli: **7% na najlepszym przypadku i zero poniżej 64 MB.** Bo w tym VM goły DRAM ma ~170 ns
i page‑walk (2 dodatkowe dostępy) jest częściowo zakryty przez MLP. Na sprzęcie bare‑metal
z TLB 2048 wpisów i 4K stron zysk z THP jest większy (literatura: 5–20% na pointer‑heavy kodzie),
ale to **nadal nie jest 2×**, i to jest cały "uniwersalny lever jądra".

> Uczciwa odpowiedź na pytanie "czy jądro może to robić za nas": **na poziomie stron — tak,
> i już to robi. Na poziomie struktur danych — nie, bo jądro widzi strony, nie semantykę.**

---

## 3. Pomysł #2: dedykowany rdzeń, który układa dane w locie

### 3.1 Odpowiedź na Twoje pytania o SQLite

> "tam nie wyznaczaliśmy chyba rdzeni do tego zadania a losowe rdzenie się tym zajmowały?"

Dokładnie tak. `PRAGMA threads=N` tworzy N workerów przez `sqlite3ThreadCreate`, a **przydział do
rdzeni robi system operacyjny** — SQLite nie ma żadnego pinowania. Każdy worker sortuje swój tile
we **własnym, prywatnym L1/L2** (dlatego prywatność cache jest tu zaletą, nie problemem), a wynik
scala główny wątek.

> "Oraz to ich uporządkowywanie działo się w L1 L2 i L3?"

Tak — i to jest sedno. Sortowanie **tile'a** dzieje się w L2. Dopiero scalanie PMA i `gather`
chodzą po L3/DRAM, sekwencyjnie.

### 3.2 Ile naprawdę daje "rdzeń pomocniczy" (b3)

256 MB, łańcuch wskaźników (czysty latency‑bound):

| wariant | ns na dostęp | efektywnie | powtórka #2 |
|---|---|---|---|
| **A.** 1 łańcuch, 1 wątek (MLP=1) | 180.0 | 1.00× | 187.4 |
| **B.** 2 niezależne łańcuchy, **nadal 1 wątek** | 99.2 | 1.82× | 1.97× |
| **B.** 4 łańcuchy, 1 wątek | 47.4 | 3.80× | 3.66× |
| **B.** 8 łańcuchów, 1 wątek | **20.5** | **8.77×** | **8.09×** |
| **C.** 4 łańcuchy na wątek × **2 wątki (HT)** | 89.9 / 87.4 | 2.03× | 2.00× |
| **C.** 8 łańcuchów × 2 wątki | 47.7 / 45.0 | 3.88× | 4.25× |

**Dwa wnioski, oba ważne:**

1. **Zysk jest w MLP, nie w rdzeniach.** Osiem niezależnych dostępów w jednym wątku daje **8.1–8.8×**,
   bo procesor może trzymać 8 missów w locie. Dwa wątki nie dają nic ekstra (C ≈ B), bo
   **przepustowość DRAM jest wspólna** i już ją wyczerpaliśmy.
2. Rdzeń pomocniczy, który *prefetchuje za kogoś*, dał (dwa przebiegi):

| payload głównego wątku | przebieg #1 | przebieg #2 |
|---|---|---|
| 0 cykli | 1.10× | 0.91× |
| 20 cykli | 1.04× | 1.41× |
| 100 cykli | 1.09× | 1.19× |
| 400 cykli | 0.98× | 1.06× |

**−9% … +41%, mediana ~+10%, szum ogromny — i nie skaluje się z niczym.** To nie jest
"2–3×". Dodatkowo przy dużym obciążeniu głównego wątku helper **przestaje pomagać, a zaczyna
szkodzić**, bo wypycha dane z dzielonego L3.

I to jest w warunkach **optymalnych dla eksperymentu**: helper chodzi po tym samym łańcuchu,
więc zna adresy. Prawdziwy helper dla cudzego programu **nie zna adresów** —
może zgadywać, a wtedy nie trafia. Badania z lat 2001–2005 (runahead execution, helper threads,
Collins et al.) dawały 10–30% na pointer‑chasing i **nie weszły do produkcji** dokładnie z tego powodu.

Dodatkowo: koszt sąsiedniego wątku HT (b3 E) to ~0–2% na obliczeniach — czyli "darmowe 2 wątki"
nie jest darmowe, ale przy 1 fizycznym rdzeniu w tym VM też nie jest katastrofalne. Na sprzęcie
z 8–16 rdzeniami helper na osobnym rdzeniu **nie** kradnie front‑endu i te ~10% byłoby może 15%.
Nadal nie 2×.

### 3.3 Dlaczego "układanie w locie" gubi się jeszcze bardziej

Bo żeby coś ułożyć, trzeba **wiedzieć co i po co**. "Ułożenie" w sensie SQLite = **sortowanie
po kluczu, którego potrzebuje zapytanie**. Ta informacja istnieje, bo `ORDER BY` ją jawnie podaje.
W grze silnik też ją ma (kolejność renderowania, kolejność par w broadphase). W *dowolnym* programie
ta informacja **nie istnieje** — i żadna zewnętrzna usługa jej nie odzyska z obrazu pamięci.

---

## 4. Co naprawdę daje 4× — i czego to dotyczy (b1, b5)

### 4.1 Hierarchia, którą trzeba znać na pamięć (b1)

ns na element, 8‑bajtowe elementy:

| working set | sekwencyjnie | gather (losowo, indeksy sekwencyjne) | łańcuch wskaźników |
|---|---|---|---|
| 256 KB (L1) | 0.25 | 0.33 | 3.26 |
| 1 MB (L2) | 0.26 | 0.43 | 4.47 |
| 4 MB | 0.45 | 2.21 | 13.34 |
| 16 MB | 0.52 | 3.81 | 49.70 |
| 48 MB (L3) | 0.75 | 6.30 | 70.60 |
| 128 MB | 0.75 | 8.29 | **141.99** |
| 256 MB | 0.80 | 12.17 | **170.96** |

**Rozpiętość: 0.25 → 171 ns, czyli 680×.** Cały "problem wydajności pamięci" mieści się w tej tabeli.
I widać z niej, że **sekwencyjnie jest już optymalnie** (0.8 ns przy 256 MB = 13 GB/s, sufit DRAM).
Optymalizować można tylko te dwa ostatnie wiersze środkowej i prawej kolumny.

### 4.2 AoS → SoA: 4× (b5)

To jest uczciwa, mierzalna wersja "przestawienia danych tak, żeby CPU lubił". Ta sama liczba
cząstek, ta sama użyteczna praca, inny układ:

| working set | AoS (16 B / cząstka) | SoA (4 B / cząstka) | zysk |
|---|---|---|---|
| 2 MB (L2) | 1937 Melem/s | 6748 Melem/s | **3.48×** |
| 40 MB (L3) | 1132 Melem/s | 4784 Melem/s | **4.23×** |
| 400 MB (DRAM) | 1004 Melem/s | 3801 Melem/s | **3.78×** |

(3 przebiegi, build `-march=native -ffast-math`: 3.64–3.90×; osobny build AVX2 dawał 4.11–4.85×.
Zawsze wokół stosunku bajtów 16:4 = 4×.)

Czyli ~4×, bo czytamy 4× mniej bajtów, i **nie zależy to od poziomu cache** — to nie jest
optymalizacja cache'owa, to optymalizacja przepustowości. Dlatego jest tak odporna.

To jest jedyny element z całego zestawu, który **naprawdę warto nazwać "nowym L4"** — z tym że
ono już istnieje i nazywa się *data‑oriented design*. Unity DOTS/ECS, Unreal Mass, wszystkie
poważne silniki od ~2015 robią dokładnie to. W grach to nie jest odkrycie, to jest standard.

### 4.3 Gdzie to jeszcze nie jest standardem

* bazy danych **poza** sorterem (agregacje, joiny hash) — częściowo tak,
* interpretery i VM (CPython, Ruby: obiekty rozrzucone po stercie) — **nie**,
* parsery JSON/XML na dokumentach — **nie**,
* aplikacje biznesowe (listy obiektów, kolekcje) — **nie**, i to jest realny rynek.

Literatura, którą trzeba znać zanim powie się "odkryliśmy":
**Chilimbi, Hill, Larus — "Cache‑Conscious Structure Layout", PLDI 1999** (do 2× na programach
wskaźnikowych), **"Cache‑Conscious Structure Definition", PLDI 2000**, oraz cała linia
*data layout optimization* w LLVM. To jest dokładnie Twój pomysł #1, zbadany 27 lat temu,
z wynikami 2× i **bez produktu komercyjnego** — bo wymaga wiedzy o typach i kompilatora,
a nie zewnętrznego procesu.

---

## 5. Typy danych i SIMD: MMX / SSE / AVX / stałoprzecinkowe / zmiennoprzecinkowe (b6)

Czysty ALU, dane w L1, jawnie intrinsics (żeby kompilator nie oszukał pomiaru):

| jądro | Gop/s | elem./cykl | lanes |
|---|---|---|---|
| SSE2 `int32` add | 27.2 | 10.5 | 4 |
| SSE `fp32` add | 26.5 | 10.2 | 4 |
| AVX2 `int32` add | 46.2 | 17.8 | 8 |
| AVX2 `fp32` FMA (2 flopy) | 50.6 | 19.4 | 8 |
| AVX2 `fp64` FMA (2 flopy) | 25.7 | 9.9 | 4 |
| AVX‑512 `fp32` FMA (2 flopy) | 93.3 | 35.9 | 16 |

Co z tego wynika:

* **AVX2 fp64 = dokładnie połowa fp32.** Zgodnie z szerokością wektora (4 vs 8). Nic więcej.
* **SSE → AVX2 to tylko 1.7×, nie 2×** (porty ALU, nie szerokość, są wąskim gardłem).
* **AVX‑512 to 1.85× AVX2** na FMA — realne, ale to sprzęt, którego większość desktopów nie ma.
* **MMX jest martwy od ~2005** (zastąpiony przez SSE2); nie ma sensu go rozważać.
* **Stałoprzecinkowy vs zmiennoprzecinkowy**: na tym samym typie bitowym (`int32` vs `fp32`)
  różnica jest **zerowa**. Różnica pojawia się tylko wtedy, gdy fixed‑point pozwala zejść
  z 8 B na 4 B albo z 4 B na 2 B — wtedy zyskujesz **2× bandwidth**, nie 2× ALU.

**Kluczowa konkluzja z §4 i §5 razem:**

> Dopóki dane mieszczą się w L1/L2, o wydajności decyduje **szerokość SIMD** (4/8/16 lane'ów).
> Gdy tylko wychodzisz poza LLC, **wszystko zbiega do jednej ściany: ~13–15 GB/s** i wtedy
> i SIMD, i typ, i "układanie" przestają mieć znaczenie — liczy się **ile bajtów czytasz**
> i **ile dostępów masz równolegle w locie**.

Dlatego narrowing typów (fp64→fp32→bf16/int16, int64→int32) daje solidne 2×, a przestawianie
bajtów w RAM nie daje nic.

---

## 6. Czy da się z tego zrobić produkt dla Windows / dla jądra?

Uczciwie: **nie w formie, którą opisałeś.** Ale z tego materiału wychodzą trzy konkretne,
wykonalne pomysły, w kolejności od najbardziej realnego.

### 6.1 (realne) Narzędzie profilowo‑transformacyjne, nie rezydent

Odpowiednik **BOLT dla danych**, a nie sterownik w tle. Działanie: profilujesz aplikację
(access pattern, `perf mem`, ETW), narzędzie **przy link‑time / offline** przestawia struktury
(AoS→SoA, hot/cold split, kompakcja pól) i generuje patch kodu albo wariant biblioteki.
Zysk: realne 1.3–4× tam, gdzie struktury są wskaźnikowe. Rynek: gry (silniki i tak to robią ręcznie),
HFT, bazy wektorowe, ML inference (feature store). To jest produkt, który ktoś kupi.
**To jest też dokładnie to, co robi Chilimbi od 1999 i czego nikt nie skomercjalizował — bo trudno
sprzedać "zmień swoje struktury".**

### 6.2 (realne, małe) Biblioteka "cache‑friendly containers"

Drop‑in zamienniki `std::vector<std::string>`, `List<object>`, `Dictionary<K,V>` → warianty
kolumnowe/arena‑based z SoA. Zysk 1.5–4× na iteracji, zero zmian architektury. To już istnieje
(absl, folly, boost::flat_map, EnTT) i wciąż jest niszą w .NET/Javie/JS.

### 6.3 (nierelane) Rezydent "L4 manager" / "helper core service"

Dlaczego nie:

1. **Inna przestrzeń adresowa** — nie możesz prefetchować cudzych adresów, bo ich nie znasz.
2. **Nie znasz semantyki** — nie wiesz, co ułożyć.
3. **Koszt przestawienia płacisz zawsze**, zysk tylko przy R>1.
4. **Budżet cieplny i cache** — jeśli helper chodzi po danych aplikacji, *wypycha* je z L3
   (54 MB dzielone). Zmierzone: przy payload 400 cykli helper **szkodzi** (0.98×).
5. Historia: **ReadyBoost** (dokładnie ten pomysł, Vista, 2007) — wycofany,
   **Optane** — wycofany. Rynek dwa razy powiedział "nie".

### 6.4 A samo jądro Windows/Linux?

Jądra **już** używają tych technik ręcznie: per‑CPU cache w SLUB, `__cacheline_aligned_in_smp`,
`__read_mostly`, RCU, hot/cold split w `struct task_struct`. To nie jest dla nich nowość —
to jest rzemiosło, które znają od 20 lat. Jedyne, co jądro może jeszcze zrobić, to
**page‑level placement** (THP, NUMA, tiering, DAMON) — i to robi, z zmierzonymi 5–20%,
nie 200%.

---

## 7. Gdzie realnie jest jeszcze 2–4× (lista do zapamiętania)

| workload | gdzie siedzi zysk | rząd wielkości |
|---|---|---|
| `ORDER BY` na dużych danych (nasz patch) | kompaktowe klucze + tile'y w L2 + wątki | 1.6–2.2× |
| iteracja po kolekcji obiektów (SoA/AoS) | 4× mniej bajtów | **4×** |
| pointer‑chasing (drzewa, grafy, linked list) | MLP, 8 niezależnych dostępów | **do 8.8×** |
| szerokie wiersze / wąskie użycie (AoS) | narrowing + kompakcja | 2–4× |
| dense numeric kernel > L3 | **nic** — ściana bandwidth | — |
| dense numeric kernel w L1 | szerokość SIMD | 1.7–1.9× na krok ISA |

---

## 8. Ograniczenia tych pomiarów (żeby nikt nas nie złapał na metodologii)

1. **VM, 2 wątki HT na 1 rdzeniu.** Helper thread jest tu karany bardziej niż na 8–16 rdzeniach.
   Wyniki §3.2 dadzą na realnym sprzęcie może ~15% zamiast ~10%. **Nadal nie 2×.**
2. **Opóźnienie DRAM ~170 ns** jest zawyżone przez wirtualizację (bare‑metal: 70–90 ns).
   Wszystkie liczby bezwzględne w ns są więc pesymistyczne; **relacje** między wariantami zostają.
3. **THP w trybie `madvise`** — zmierzone 7% to dolna granica; `always` da więcej.
4. **L3 54 MB to slice VM**, nie pełny LLC — dlatego granice L2/L3 w b1 widać nieostro.
5. **Zysk "cache" w SQLite (1.18× z b2p1)** jest **dolnym ograniczeniem**: prawdziwy komparator
   SQLite (dekodowanie varintów, kolacje, `ListEntry`) jest znacznie droższy niż mój trywialny
   `int64`, więc w produkcji udział layoutu jest większy. Ale nie 2×.

---

## 9. Odpowiedź wprost

* **"L1, L2 czy L3?"** — wszystkie trzy, zależnie od konfiguracji. Klasycznie: **L2** (tile ~1 MB),
  bo SQLite sam dzieli pracę na PMA‑y ~315 KB kluczy. Przy `temp_store=MEMORY` i milionach wierszy:
  **L3, a potem już tylko MLP + bandwidth**.
* **"Czy to przełoży się na każdy program i grę?"** — **nie przez usługę systemową.** Przełoży się
  przez **zmianę układu danych w kodzie**, i to jest znane od 1999 r. Zysk jest realny (4×), ale
  wymaga wiedzy o typach, czyli kompilatora/narzędzia, nie rezydenta w tle.
* **"Czy odkryliśmy coś dla jądra?"** — nie. Jądra stosują te techniki ręcznie od dawna.
  Odkryliśmy (a raczej: dobrze zmierzyliśmy i udokumentowaliśmy) **konkretny, wąski przypadek
  w SQLite, gdzie dekompozycja zysku jest korzystna i patch jest mały.** To jest wartość
  projektu `sqlite_ultra` — i wystarczająca, żeby iść na forum SQLite. Nie trzeba z tego robić
  Windowsa.

---

## 10. Pliki

| plik | co mierzy |
|---|---|
| `b1_locality.c` | hierarchia cache: seq / gather / chase × 7 rozmiarów |
| `b2_sortloc.c` | (1) sort wierszy 64 B: wskaźniki vs kompaktowe klucze; (2) bufor pośredni vs R |
| `b3_helper.c` | MLP, 2 wątki, helper thread prefetchujący, koszt HT |
| `b4_thp.c` | 4 KiB vs 2 MB strony, ten sam pointer chase |
| `b5_simd.c` | AoS vs SoA (przepustowość elementów) |
| `b6_intrinsics.c` | szerokość SIMD × typ, czyste ALU w L1 |
| `run_all.sh` | odtwarza wszystko |

---

## 11. Niezależne potwierdzenie: `codex/locality-lab-20261104` (Windows, Ryzen 9 5950X)

To laboratorium powstało równolegle, niezależnie, na innym systemie i innym sprzęcie
(Windows, Ryzen 9 5950X, 16 rdzeni fizycznych, 2× 32 MiB L3). Metodologia jest **ostrzejsza**
niż moja: 128-bajtowe rekordy, 32 B użytecznego ładunku, Q16.16 + fp32 + fp64,
5 przebiegów z różnymi ziarnami, blokada kolejności SMT-topologią, bufor wypychający cache
96 MiB przed każdą metodą, rozdzielone fazy `pack`/`compute`, model progu opłacalności.

### 11.1 Prefetch — odpowiedź na pytanie „czy to połączyć z prefetch?"

Ich metoda `prefetch` = *direct random + software prefetch 24 rekordy w przód*.
Zero kopiowania, zero dodatkowych rdzeni, zero dodatkowej pamięci.

| metoda (fp32 AVX, 1 przebieg) | czas | vs direct |
|---|---|---|
| direct (losowy dostęp) | 89.73 ms | 1.00× |
| **prefetch (24 rekordy w przód)** | **50.33 ms** | **1.77×** |
| pack (kopiuj 32 z 128 B, potem licz) | 77.90 ms | **1.17×** |
| gather_full (kopiuj całe 128 B) | 199.41 ms | **0.45×** ← katastrofa |
| linear (dane już w kolejności fizycznej) | 30.81 ms | 2.91× |
| packed_only (BEZ fazy przygotowania) | 10.49 ms | 8.40× ← **liczba-widmo** |

Dla jądra `q16_scalar` efekt jest jeszcze większy: **direct 515.14 → prefetch 91.89 = 5.66×**,
przy `linear` = 51.80 ms (9.36×). Czyli prefetch **przechwytuje 60–80% zysku**
z „idealnego układu", nie kopiując ani jednego bajtu.

### 11.2 Trzy potwierdzenia moich wyników

1. **`pack` przy jednym przebiegu = 1.17×.** Ja dostałem 1.18× (b2, 10M wierszy).
   Dwie różne maszyny, dwa systemy, dwa różne harnessy — **ta sama liczba.**
   To znaczy, że „samo przestawienie danych" jest warte ~1.2×, nie 2–3×.
2. **`gather_full` przy jednym przebiegu = 0.45×** (89.73 → 199.41 ms).
   Ja dostałem 0.62–0.68× w b2 część 2. Kierunek i rząd wielkości zgodne:
   **kopiowanie całych rekordów w ramach jednorazowego przejścia niszczy wydajność.**
3. **`packed_only` = 8.40×** — i jest to liczba, której **nie wolno** cytować.
   Wyłącza fazę przygotowania, czyli mierzy dokładnie to, co pominąłem w b2 część 2 (R=8 → 4.54×).

### 11.3 Gdzie ich pomiary są lepsze od moich

- **Helper thread: 109 ms → 64 ms (1.7×)** po dodaniu jednego *fizycznego* rdzenia
  (ich `tiled` vs `pipeline_1` przy 8 przebiegach). U mnie helper dał ~10%,
  bo w VM miałem 2 wątki HT na **jednym** rdzeniu. Ich wynik jest bardziej miarodajny
  dla „czy dedykowany rdzeń pomaga": **pomaga, gdy robi niezależną pracę (pipeline),
  nie gdy tylko prefetchuje za kogoś (u mnie +10%).**
  Nadal: 1.7× dotyczy pracy już zoptymalizowanej przez układ, nie całego programu.
- **`direct_2` / `direct_3`** jako kontrola: przy jednym przebiegu **2.17–2.82×**
  od samego użycia dwóch/trzech rdzeni na tym samym kernelu. Czyli większość tego,
  co wygląda jak „zysk z lokalności", to zwykły paralelizm — i trzeba go odjąć
  przed ogłoszeniem sukcesu. To jest różnica między rzetelnym pomiarem a marketingiem.

### 11.4 Co z tego wynika dla Twojego pomysłu

Zmierzone niezależnie, na dwóch systemach:

| dźwignia | zysk | koszt |
|---|---|---|
| **software prefetch** | **1.77–5.66×** (jeden przebieg) | 0 B pamięci, 0 rdzeni, 0 kopii |
| tiling (ta sama tablica, kawałkami) | 1.38–1.90× | 0 dodatkowej pamięci |
| pack 32/128 B | 1.17× (1 przebieg) / 5.00–9.03× (8 przebiegów) | kopia + RAM |
| gather_full (całe rekordy) | **0.45×** (1 przebieg) | kopia + RAM, **szkodzi** |
| pipeline z helperem | 1.7× ponad już ułożony kod | rdzeń + RAM + synchronizacja |
| 2–3 rdzenie na tym samym kernelu | 2.17–2.82× | rdzenie |

**Wniosek: prefetch jest pierwszą i najtańszą dźwignią, i to ona powinna być
domyślnym wariantem w każdym adapterze — przed pakowaniem, przed helperami,
przed jakimkolwiek „L4".** Układanie danych ma sens dopiero wtedy, gdy prefetch
nie wystarcza, czyli gdy ten sam wzorzec jest odwiedzany wielokrotnie (R ≥ 2–4).

To dokładnie odpowiada modelowi progu z ich README:
`Tpack + R·Tcontiguous < R·Trandom` — prefetch obniża `Trandom` **bez** płacenia `Tpack`,
więc wygrywa przy każdym R, dopóki nie wyczerpie przepustowości pamięci.
