# Wydajność – pomiary

Każdy krok grafiki z `ROADMAP.md` (pkt 1) dopisuje tu pomiar na tych samych ujęciach, żeby było widać, co dał.

## Jak mierzyć

- **Czasy GPU per etap** (`render/GpuTimer`): timestampy Vulkan (`vkCmdWriteTimestamp2`) przy zmianie etapu klatki;
  czas etapu = od jego znacznika do następnego. Znaczniki przebiegów stawia `Renderer` (przygotowanie, cienie,
  scena, kopia + Hi-Z + SSAO, przezroczyste, TAA, postprocess, kompozycja + UI), `SceneRenderer` dzieli je dalej
  (`Renderer::gpuPhase`: wybór trawy i drzew, teren, trawa, drzewa, Party, niebo). Wyniki czytane bez czekania,
  gdy plot klatki w locie jest już zasygnalizowany (opóźnienie 2 klatki). `Renderer::gpuTimings()` – średnia
  wygładzona (statystyki widoku w edytorze i openworld), `gpuTimingsLast()` – ostatnia klatka. Nowy kosztowny
  przebieg = nowy `GpuPhase` (nazwa w `gpuPhaseName`).
- **Tryb pomiaru openworld** (`--bench <s>`): bez VSync, kamera stoi (wejście ignorowane), czeka na wczytanie
  terenu (wszystkie chunki, brak zadań), 3 s rozgrzewki, potem `<s>` sekund pomiaru; wynik w logu (wszystkie etapy)
  i jako wiersz tabeli Markdown dopisany do `--bench-out <plik>` (`--label <tekst>` = pierwsza kolumna). Przełączniki
  sceny i jakości jak zwykle: `--quality`, `--density`, `--trees`, `--occlusion`, `--taa`, `--ssao`, `--grass`…
- **Ujęcia** (`--camera x y z yaw pitch`):
  - las z bliska: `-3560 30 -3250 90 -2` (kamera przy ziemi, las zasłania resztę),
  - z góry: `-3560 140 -3960 90 -12` (las po horyzont),
  - horyzont: `-3560 400 -3960 90 -3` (wysoko, wzrok na horyzont).
  - nad lasem: `-3470 70 -3250 90 -3` (tuż nad koronami, las od bliska po horyzont),
  - skraj: `-3380 40 -3250 90 2` (wewnątrz lasu, liście tuż przed kamerą),
  - korony: `-3470 85 -2928 90 -3` (między wierzchołkami gęstego lasu – najcięższe znalezione ujęcie, z `--fly`).
- **Pomiar w locie** (`--fly <m/s>`): po wczytaniu kamera leci prosto przed siebie na stałej wysokości nad terenem;
  log podaje też miejsce końca lotu. Dwie ostatnie kolumny tabeli: najdłuższa klatka (ms) i % klatek ponad 16,7 ms.

Przykład:

```powershell
build\mingw-release\samples\openworld\openworld.exe --quality epic --camera -3560 140 -3960 90 -12 --bench 8 --bench-out bench.md --label "Epic, z gory"
```

Kolumny tabel: FPS i czas klatki CPU (średnia, 99. percentyl), GPU razem i etapy (ms), drzewa: miejsca w zasięgu
(tys.), drzewa obecne w wybranych komórkach (tys.), drzewa w kadrze po odrzucaniu (tys.).

## Baseline – las z siatek i impostorów (po 1.6, grudzień 2026)

NVIDIA GeForce RTX 4060, 1600 × 900, VSync wyłączony, 8 s pomiaru. Drzewa: komórki lasu i rozmieszczenie na GPU
(1.6), pełne / uproszczone siatki + impostory, odrzucanie Hi-Z. Zasięg terenu 12 chunków (~3 km) – drzewa dalej
nie istnieją, więc `--trees 5000` daje tylko ~1,9 mln miejsc zamiast ~4 mln.

| Ujęcie | FPS | CPU ms | p99 ms | GPU ms | Wybór drzew | Cienie | Drzewa | Trawa | Teren | Niebo | Kopia+Hi-Z+przezr. | Miejsca | Obecne | W kadrze |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Epic, las z bliska | 99 | 10.10 | 11.47 | 10.06 | 0.22 | 0.98 | 0.58 | 1.31 | 1.02 | 3.81 | 1.34 | 1437 | 70 | 5 |
| Epic, las z bliska, bez Hi-Z | 100 | 9.97 | 11.09 | 9.93 | 0.22 | 1.02 | 0.63 | 1.33 | 0.97 | 3.75 | 1.20 | 1437 | 70 | 43 |
| Epic, z góry | 90 | 11.14 | 12.47 | 11.11 | 0.19 | 0.69 | 0.85 | 0.00 | 1.52 | 5.86 | 1.64 | 1437 | 82 | 54 |
| Epic, z góry, gęstość 2 | 86 | 11.59 | 13.10 | 11.57 | 0.20 | 0.69 | 1.24 | 0.00 | 1.52 | 5.91 | 1.64 | 1437 | 132 | 79 |
| Epic, z góry, bez drzew | 97 | 10.30 | 11.62 | 10.27 | 0.13 | 0.72 | 0.00 | 0.00 | 1.78 | 5.66 | 1.63 | 0 | 0 | 0 |
| Epic, horyzont | 86 | 11.66 | 12.91 | 11.63 | 0.19 | 0.50 | 0.85 | 0.00 | 1.18 | 6.88 | 1.68 | 1437 | 81 | 53 |
| Epic, horyzont, gęstość 2 | 82 | 12.17 | 14.06 | 12.14 | 0.19 | 0.55 | 1.19 | 0.00 | 1.20 | 6.97 | 1.68 | 1437 | 129 | 77 |
| Epic, horyzont, zasięg 5 km | 81 | 12.30 | 13.51 | 11.93 | 0.22 | 0.53 | 1.02 | 0.00 | 1.22 | 6.93 | 1.66 | 1859 | 100 | 73 |
| Epic, horyzont, 5 km, gęstość 2 | 82 | 12.22 | 13.71 | 12.20 | 0.21 | 0.49 | 1.35 | 0.00 | 1.17 | 6.97 | 1.64 | 1859 | 163 | 110 |
| High, las z bliska | 174 | 5.76 | 6.89 | 5.73 | 0.15 | 0.33 | 0.29 | 0.73 | 0.77 | 1.86 | 0.95 | 561 | 31 | 5 |
| High, z góry | 152 | 6.56 | 7.87 | 6.53 | 0.16 | 0.23 | 0.48 | 0.00 | 1.03 | 2.87 | 1.26 | 565 | 38 | 25 |

Wnioski:

- **Klatka jest ograniczona przez GPU** (czas GPU ≈ czas klatki), a największy koszt to **niebo z chmurami
  wolumetrycznymi** (3,8–7 ms na Epickiej, rośnie z widocznym niebem) – nie drzewa. Kandydat do tańszej techniki
  (1.18: chmury w niższej rozdzielczości + rekonstrukcja czasowa).
- **Drzewa dziś są tanie, bo jest ich mało w kadrze**: wybór 0,2 ms, rysowanie 0,6–1,35 ms przy 5–110 tys. drzew
  w kadrze, cienie < 1 ms. Gęstość 2 kosztuje +0,4–0,5 ms. Impostory trzymają koszt, ale wyglądają płasko i znikają
  za 1,5 km – to zastępują klastry (1.7, 1.9) i woksele (1.10).
- **Hi-Z** w lesie z bliska odrzuca ~90% drzew w kadrze (43 → 5 tys.), ale zysk czasu jest mały, bo zasłonięte
  impostory i tak są tanie. Przy pełnej geometrii (1.9) to odrzucanie zacznie mieć znaczenie.
- **Zasięg drzew jest ograniczony zasięgiem terenu** (12 chunków): 5 km daje 1,9 mln miejsc. Las po horyzont
  wymaga taniego dalekiego terenu (1.14) i proxy komórek lasu (1.11).
- Cel 1.11b: stałe 60 FPS (16,7 ms) na Epickiej z gęstym lasem po horyzont – wynik na końcu pliku.

## 1.7b – klastry na GPU (drzewa testowe)

Te same warunki. Drzewa z `TreeGenerator` (LOD 0, 9 rodzajów, ~770 trójkątów na drzewo) jako zasoby klastrowe,
rozrzucone losowo wokół kamery (`--trees 0 --cluster-trees N --cluster-radius R`); stary las wyłączony. Ostatnie
kolumny: wybór klastrów (ms), rysowanie klastrów (ms), klastry w kadrze, trójkąty w kadrze (tys.). Kolumny „Drzewa”
dotyczą starego lasu (tu 0); cienie obejmują klastry.

| Ujęcie | FPS | CPU ms | p99 ms | GPU ms | Cienie | Trawa | Teren | Niebo | Kopia+Hi-Z+przezr. | Wybór klastrów | Klastry | Klastrów | Trójkątów tys. |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 20 tys. drzew (1,2 km), las z bliska | 85 | 11.79 | 12.53 | 11.76 | 3.24 | 1.27 | 0.97 | 3.40 | 1.18 | 0.18 | 0.89 | 6725 | 474 |
| to samo, bez Hi-Z | 85 | 11.82 | 12.57 | 11.80 | 3.26 | 1.25 | 0.97 | 3.41 | 1.05 | 0.17 | 1.04 | 16068 | 1015 |
| 20 tys. drzew, z góry | 76 | 13.12 | 14.06 | 13.09 | 2.74 | 0.00 | 1.52 | 5.44 | 1.17 | 0.17 | 1.71 | 14776 | 910 |
| 100 tys. drzew (2,5 km), z góry | 64 | 15.58 | 16.42 | 15.55 | 3.72 | 0.00 | 1.52 | 5.33 | 1.38 | 0.23 | 3.02 | 37532 | 2063 |
| 100 tys. drzew, z góry, próg 2 px | 69 | 14.41 | 16.34 | 14.39 | 3.41 | 0.00 | 1.57 | 5.59 | 1.32 | 0.22 | 1.92 | 27864 | 1418 |
| 100 tys. drzew, horyzont (okno 1920 × 1009) | 58 | 17.38 | 19.37 | 16.87 | 3.08 | 0.00 | 1.38 | 7.97 | 1.67 | 0.22 | 2.15 | 35230 | 1854 |

Wnioski:

- **Wybór na GPU jest tani i stały**: 0,17–0,23 ms dla 20–100 tys. instancji (przejście BVH, cięcie, kadr,
  stożki, Hi-Z). Hi-Z w lesie z bliska odrzuca ~58% klastrów (16 → 6,7 tys.).
- **Hierarchia LOD działa**: przy progu 2 px o 31% mniej trójkątów (2,06 → 1,42 mln) i −1,1 ms rysowania.
- **Na razie drożej niż impostory** (baseline: drzewa 0,6–1,35 ms + cienie < 1 ms): rasteryzacja sprzętowa drobnych
  trójkątów i kart z alfą oraz **cienie** (~3–3,7 ms – każda kaskada dostaje klastry z cięciem kamery, a dalekie
  kaskady widzą dużo drzew). Następne kroki: visibility buffer i raster programowy (1.7c/d), osobny grubszy próg
  dla cieni / VSM (1.12), prawdziwe liście zamiast kart (1.9), woksele dla daleka (1.10).

## 1.7c – bufor widoczności klastrów

Te same ujęcia co w 1.7b, ta sama wersja programu, `--cluster-vis 1` (bufor widoczności) i `--cluster-vis 0`
(rysowanie bezpośrednie z 1.7b). Klastry = rasteryzacja do bufora + klasyfikacja kafli + cieniowanie kafli; „Wybór”
nie obejmuje już aktualizacji IBL (liczona w „Przygotowaniu”). 1600 × 900, Epicka.

| Ujęcie | FPS | GPU ms | Cienie | Wybór | Widoczność (raster + kafle) | Cieniowanie | Klastry razem | Bezpośrednio (1.7b) | Klastrów | Trójkątów tys. |
|---|---|---|---|---|---|---|---|---|---|---|
| 20 tys. drzew, las z bliska | 88 (84) | 11.33 (11.92) | 3.26 | 0.05 | 0.34 | 0.06 | **0.40** | 0.95 | 6389 | 453 |
| 20 tys. drzew, z góry | 80 (75) | 12.43 (13.37) | 2.66 | 0.05 | 0.66 | 0.12 | **0.78** | 1.81 | 14776 | 910 |
| 100 tys. drzew, z góry | 71 (64) | 14.14 (15.59) | 3.62 | 0.10 | 1.53 | 0.15 | **1.68** | 3.04 | 37424 | 2057 |
| 100 tys. drzew, horyzont | 74 (70) | 13.45 (14.18) | 2.96 | 0.09 | 1.33 | 0.11 | **1.44** | 1.70 | 30971 | 1595 |
| 3 tys. drzew w promieniu 150 m, gęsty las | 49 (47) | 20.24 (21.41) | 13.58 | 0.04 | 1.14 | 0.27 | **1.41** | 2.61 | 4425 | 442 |

W nawiasach: to samo ujęcie z rysowaniem bezpośrednim.

Wnioski:

- **Rysowanie klastrów 1,2–2,4× szybciej**, najwięcej tam, gdzie liście nakładają się wielokrotnie: cieniowanie
  kosztuje 0,06–0,27 ms (raz na piksel), resztę zajmuje rasteryzacja do bufora (atomiki, alpha test liści).
- Rasteryzacja (0,3–1,5 ms) rośnie z liczbą trójkątów – to wejście dla rastra programowego drobnych trójkątów (1.7d).
- **Cienie są teraz największym kosztem klastrów**: 2,7–3,6 ms, a w gęstym lesie z bliska 13,6 ms (kaskady dostają
  klastry z cięciem kamery i bez odrzucania zasłoniętych). Kolejny krok: osobny, grubszy próg i odrzucanie dla
  cieni, potem VSM (1.12).

## 1.7c2 – cienie klastrów

Te same ujęcia, 1600 × 900, Epicka (mapy 4096², 4 kaskady), bufor widoczności włączony. „Cienie” obejmują też teren
i trawę (bez klastrów w gęstym lesie: 0,97 ms). Próg cieni 1,5 teksela (Epicka).

| Ujęcie | FPS | GPU ms | Cienie (1.7c → teraz) | Trójkąty w cieniach tys. |
|---|---|---|---|---|
| 20 tys. drzew, las z bliska | 92 | 10.87 | 3.26 → **2.81** | 1753 |
| 20 tys. drzew, z góry | 84 | 11.81 | 2.66 → **2.20** | 1365 |
| 100 tys. drzew, z góry | 74 | 13.58 | 3.62 → **2.93** | 1675 |
| 100 tys. drzew, horyzont | 75 | 13.29 | 2.96 → **2.40** | 978 |
| gęsty las z bliska (3 tys. drzew / 150 m) | 59 | 16.80 | 13.58 → **10.36** | 4642 |
| to samo, Wysoka (mapy 2048²) | 124 | 8.01 | **3.43** | 2753 |

Skąd koszt cieni w gęstym lesie (eksperymenty na tym ujęciu):

- Próg cieni 0,25 → 4 teksele: trójkąty 5,9 → 2,8 mln, czas tylko 13,6 → 12,9 ms – **geometria nie jest wąskim
  gardłem** (próg zostaje, bo nic nie kosztuje, a zmniejsza pracę w dalekich kaskadach).
- Bez alpha testu liści: 6,9 ms – sama maska kosztowała ~6,4 ms; po zmianie na hasz całkowity i wczesne wyjście
  ~4 ms mniej (13,4 → 11,0 ms). Kolejność od strony słońca: kolejne −0,7 ms.
- Koszt kaskad (dodany przez klastry): 0 – 4,4 ms, 1 – 3,3 ms, 2 – 1,6 ms, 3 – 0,5 ms. Bliskie kaskady 4096²
  pokryte dziesiątkami warstw kart liści – to **wypełnianie**. Rzadsze odświeżanie dalekich kaskad dałoby mało;
  prawdziwe rozwiązanie to cache stron cieni statycznej geometrii (VSM, 1.12) – las nie zmienia się między klatkami.

## 1.7d – raster programowy klastrów

1600 × 900, Epicka. „Widoczność” = czyszczenie bufora + raster sprzętowy + raster programowy + klasyfikacja kafli.

Dobór progu (promień sfery klastra na ekranie, px; `--cluster-sw-px`), czas „Widoczność” w ms:

| Ujęcie | wyłączony | 6 px | 8 px | 12 px | 24 px | 48 px |
|---|---|---|---|---|---|---|
| 100 tys. drzew, z góry | 1.74 | 0.64 | 0.63 | 0.70 | 0.88 | 0.92 |
| 100 tys. drzew, horyzont | 1.29 | 0.40 | – | 0.38 | 0.38 | 0.39 |
| 20 tys. drzew, las z bliska | 0.33 | 0.30 | 0.31 | 0.36 | 0.61 | 1.04 |

Duże klastry (wiele pikseli na trójkąt) rasteryzuje lepiej sprzęt – próg 8 px (od 1.11b 32 px: liście bez alpha testu, zob. niżej).

Końcowo (próg 8 px):

| Ujęcie | FPS | GPU ms | Widoczność (1.7c2 → teraz) | Klastrów | w tym programowo |
|---|---|---|---|---|---|
| 20 tys. drzew, las z bliska | 92 | 10.84 | 0.33 → **0.31** | 6029 | 2684 |
| 20 tys. drzew, z góry | 86 | 11.61 | 0.66 → **0.41** | 14776 | 12136 |
| 100 tys. drzew, z góry | 78 | 12.83 | 1.75 → **0.62** | 37376 | 34172 |
| 100 tys. drzew, horyzont | 79 | 12.69 | 1.18 → **0.38** | 30968 | 30390 |
| gęsty las z bliska | 59 | 16.90 | 0.86 → 0.88 | 4318 | 1 |

- Klastry razem (wybór + widoczność + cieniowanie) dla 100 tys. drzew z góry: **0,88 ms** (1.7b: 3,25 ms).
- Gęsty las z bliska nie korzysta (klastry duże na ekranie) – tam liczą się cienie (10,4 ms).
- Po 1.7d największe koszty klatki z lasem: niebo i chmury (5–6,5 ms), cienie (2,2–3,2 ms; gęsty las 10,4 ms).

## 1.7e – narzędzia wirtualnej geometrii

100 tys. drzew z góry, Epicka, 1600 × 900 – koszt podglądów (Widoczność / cieniowanie klastrów, ms):

| Podgląd | Widoczność | Cieniowanie |
|---|---|---|
| Materiał (normalnie) | 0.64 | 0.14 |
| Trójkąty | 0.64 | 0.08 |
| Overdraw | 0.73 | 0.09 |

Bez regresji względem 1.7d; liczniki overdraw zerowane i zapisywane tylko w trybie 5.

## 1.8a – Party w klastrach

1600 × 900, Epicka, `openworld --parts N` (losowe prymitywy na terenie), `--part-clusters 0|1`.
„prepare” = czas CPU `MeshRenderer::prepare` (pętla po Partach).

| Ujęcie | Ścieżka | FPS | Klatka ms | GPU ms | Cienie | Party (klasyczne) | Klastry (wybór + widoczność + cieniowanie) | prepare ms |
|---|---|---|---|---|---|---|---|---|
| 20 tys. Partów, z bliska | klasyczna | 91 | 10.99 | 10.96 | 1.94 | 0.53 | – | 1.39 |
| 20 tys. Partów, z bliska | klastry | 95 | 10.53 | 10.50 | 1.24 | – | 0.32 | 0.64 |
| 100 tys. Partów, z góry | klasyczna | 47 | 21.16 | 8.61 | 1.86 | 1.09 | – | 9.76 |
| 100 tys. Partów, z góry | klastry | **138** | **7.27** | 7.22 | 0.88 | – | 0.52 | **2.80** |

- Przed przebudową pamięci Partów (mapy `unordered_map` budowane co klatkę) `prepare` przy 100 tys. trwało
  ~21 ms w obu ścieżkach – klatka była ograniczona przez CPU.
- Nieruchome Party nie wysyłają nic na GPU (0 przepisanych instancji na klatkę).
- Zostaje O(N) na CPU: porównanie Transform każdego Partu (2,8 ms / 66 tys.) – następny krok to śledzenie
  zmian w scenie (1.8c).

## 1.8b – materiały użytkownika z bufora widoczności

1600 × 900, Epicka, `openworld --parts N --part-materials 1` (połowa Partów z materiałami Lawa/Metal/Deski/Cegla),
`--part-clusters 0|1`. „Party” = faza klasycznych Partów, w niej przebiegi materiałów w klastrach.

| Ujęcie | Ścieżka | FPS | Klatka ms | GPU ms | Cienie | Party | Klastry (rysowanie) | Party klastrami / klasycznie | prepare ms |
|---|---|---|---|---|---|---|---|---|---|
| 20 tys. Partów, z bliska | klasyczna | 90 | 11.10 | 11.05 | 1.93 | 0.49 | – | 0 / 5770 | 2.60 |
| 20 tys. Partów, z bliska | klastry | 94 | 10.62 | 10.59 | 1.27 | 0.05 | 0.09 | 17424 / 1 | 0.97 |
| 100 tys. Partów, z góry | klasyczna | 61 | 16.42 | 8.08 | 2.13 | 0.37 | – | 0 / 8487 | 10.17 |
| 100 tys. Partów, z góry | klastry | **158** | **6.34** | 6.31 | 0.99 | 0.16 | 0.12 | 71985 / 0 | **2.20** |

- Przebiegi materiałów kosztują ułamek ms: każdy rysuje tylko kafle z bitem swojego materiału (maska z
  `cluster_classify`), a piksel cieniuje się raz.
- Wcześniej (1.8a) Party z materiałem zawsze szły klasycznie – pipeline na materiał, rysowanie na Part.

## 1.8c – ruchome Party w klastrach, dziennik zmian sceny

1600 × 900, Epicka, `openworld --parts N --part-materials 1 --moving-parts M` (M pierwszych Partów krąży,
zapis przez `transform()` co klatkę). „przeliczone” = Party z dziennika zmian w klatce.

| Ujęcie | Ścieżka | FPS | Klatka ms | GPU ms | Cienie | Party | przeliczone | prepare ms |
|---|---|---|---|---|---|---|---|---|
| 100 tys. nieruchomych, z góry | klasyczna | 59 | 17.02 | 7.97 | 2.09 | 0.37 | – | 8.19 |
| 100 tys. nieruchomych, z góry | klastry | 157 | 6.39 | 6.36 | 0.98 | 0.15 | 1 | **0.03** (1.8b: 2.20) |
| 20 tys., 2 tys. ruchomych, z bliska | klasyczna | 90 | 11.13 | 11.10 | 1.93 | 0.49 | 2001 | 1.89 |
| 20 tys., 2 tys. ruchomych, z bliska | klastry | 96 | 10.45 | 10.42 | 1.28 | 0.05 | 2001 | 0.22 |
| 20 tys., wszystkie ruchome, z bliska | klasyczna | 87 | 11.51 | 11.48 | 1.94 | 0.48 | 17419 | 2.22 |
| 20 tys., wszystkie ruchome, z bliska | klastry | 95 | 10.49 | 10.46 | 1.27 | 0.05 | 17419 | 1.52 |

- Nieruchome Party nie kosztują nic na CPU (wcześniej porównanie Transform każdego Partu co klatkę).
- Ruchomy Part w klastrach: instancja wprost z Transform (bez rozkładu macierzy, gdy bez rodzica), poprzednia
  transformacja z pamięci, AABB z osi – ~85 ns na Part. Przy wielu zmianach `ClusterRenderer` przepisuje cały
  bufor instancji.
- Wektory ruchu klastrów: jeden przebieg po kaflach z ruchomymi instancjami (bit maski) – w fazie „Ruch, TAA”.

## 1.8d – wartości parametrów per Part w klastrach

Jak 1.8c, ale `--part-materials 1` daje części Partów z materiałem własny kolor (pierwszy parametr koloru).

| Ujęcie | Ścieżka | FPS | Klatka ms | GPU ms | Cienie | Party | Klastrami / klasycznie | prepare ms |
|---|---|---|---|---|---|---|---|---|
| 20 tys., z bliska | klasyczna | 86 | 11.56 | 11.51 | 2.00 | 0.51 | 0 / 5770 | 2.74 |
| 20 tys., z bliska | klastry | 93 | 10.73 | 10.70 | 1.30 | 0.05 | 17425 / 0 | 0.03 |
| 100 tys., z góry | klasyczna | 56 | 17.85 | 8.25 | 2.13 | 0.39 | 0 / 8476 | 8.91 |
| 100 tys., z góry | klastry | **151** | **6.60** | 6.57 | 1.02 | 0.15 | 71986 / 0 | **0.04** |
| 20 tys., 2 tys. ruchomych | klastry | 91 | 10.95 | 10.93 | 1.30 | 0.05 | 17425 / 0 | 0.57 |

- Pierwsza wersja pakowała wszystkie bloki parametrów co klatkę – `prepare` 0,91 ms przy ~4 tys. bloków;
  teraz tylko bloki przeliczonych Partów.
- Ruchome z wartościami per Part przepakowują blok co klatkę (0,22 → 0,57 ms przy 2 tys. ruchomych).

## 1.9a – drzewa geometryczne (las testowy)

`openworld --quality epic --density 0 --cluster-trees N --cluster-radius R` (las świata wyłączony; drzewa
geometryczne: 8 gatunków × 4 odmiany, 0,93 mln trójkątów siatek źródłowych, budowa 343 ms w wątkach).

| Ujęcie | Drzewa | FPS | Klatka ms | GPU ms | Cienie ms | Trójkąty kadru / cieni |
|---|---|---|---|---|---|---|
| w lesie, `-3640 12 -3330 90 2` | 600 w promieniu 120 m | 62 | 16.02 | 16.00 | 7.24 | 2,2 mln / 11 mln |
| z góry, `-3560 70 -3330 90 -15` | 3000 w promieniu 250 m | 48 | 20.85 | 20.83 | 9.95 | 3,2 mln / 16 mln |

- Bez własnego upraszczania liści korony łysiały z odległością (meshoptimizer zwija rozłączne liście
  w nic): 4,9 mln trójkątów kadru i gołe gałęzie. Z decymacją liści √2: korony pełne.
- `foliageErrorScale` 1,0 → 0,3: 11,7 → 3,2 mln trójkątów kadru (błąd = rozmiar liścia × skala; mniejsza skala =
  wcześniej grubsze poziomy, liście z daleka ok. 3 px).
- Cienie to teraz główny koszt (las testowy w każdej kaskadzie z pełną hierarchią) – zob. 1.9a2.

## 1.9a2 – tańsze cienie liści

Te same ujęcia co 1.9a, `--foliage-shadow-error x` (mnożnik progu cieni dla zasobów z liśćmi). Wiersze „×1” już
z pomijaniem dalszych kaskad (samo pomijanie: 10,08 → 9,89 ms i 7,36 → 6,59 ms).

| Ujęcie | Mnożnik | FPS | GPU ms | Cienie ms |
|---|---|---|---|---|
| z góry, 3000 drzew | ×1 | 48 | 20.86 | 9.89 |
| z góry, 3000 drzew | ×2 (Epicka) | 58 | 17.31 | 6.31 |
| z góry, 3000 drzew | ×3 (Wysoka) | 66 | 15.17 | 4.20 |
| z góry, 3000 drzew | ×8 | 77 | 13.01 | 1.97 |
| w lesie, 600 drzew | ×1 | 64 | 15.50 | 6.59 |
| w lesie, 600 drzew | ×2 (Epicka) | 64–76 | 13.2–15.6 | 4.2 |
| w lesie, 600 drzew | ×3 (Wysoka) | 80 | 12.50 | 3.00 |

- Wygląd (z góry, cienie koron na ziemi): ×2–3 nie do odróżnienia od ×1; ×8 – kanciaste plamy dużych liści
  (dlatego najwyżej 6 na Niskiej).
- GPU w lesie skacze o ±2 ms między uruchomieniami (fazy nieba/chmur) – porównywać kolumnę „Cienie”.

## 1.9b – las świata w klastrach

Standardowe ujęcia (las z bliska `-3560 30 -3250 90 -2`, z góry `-3560 140 -3960 90 -12`, horyzont
`-3560 400 -3960 90 -3`), 6 s pomiaru, `--cluster-forest 0` = stare drzewa (siatki LOD + impostory, Hi-Z na
drzewach), `1` = drzewa geometryczne jako instancje klastrowe generowane na GPU. „Klastry” = wybór + bufor
widoczności (raster sprzętowy i programowy); trójkąty kadru w tys.

| Ujęcie | Las | FPS | GPU ms | Cienie ms | Drzewa (stare) ms | Klastry ms | Trójkąty kadru |
|---|---|---|---|---|---|---|---|
| Epic, las z bliska | stary | 107 | 9.27 | 0.90 | 0.48 | – | – |
| Epic, las z bliska | klastry | 71 | 13.97 | 4.46 | – | 2.18 | 3071 |
| Epic, las z bliska, liście w cieniach ×3 | klastry | 74 | 13.49 | 3.67 | – | 2.23 | 3185 |
| Epic, z góry | stary | 99 | 10.07 | 0.63 | 0.68 | – | – |
| Epic, z góry | klastry | 92 | 10.89 | 0.98 | – | 1.11 | 3141 |
| Epic, horyzont | stary | 91 | 10.92 | 0.45 | 0.78 | – | – |
| Epic, horyzont | klastry | 84 | 11.92 | 1.50 | – | 1.05 | 3057 |
| High, las z bliska | stary | 188 | 5.29 | 0.32 | 0.23 | – | – |
| High, las z bliska | klastry | 138 | 7.22 | 0.64 | – | 2.10 | 3161 |
| High, z góry | stary | 170 | 5.85 | 0.23 | 0.38 | – | – |
| High, z góry | klastry | 162 | 6.13 | 0.29 | – | 0.86 | 1885 |
| High, horyzont | stary | 161 | 6.17 | 0.20 | 0.35 | – | – |
| High, horyzont | klastry | 154 | 6.47 | 0.20 | – | 0.80 | 1776 |
| Medium, las z bliska | stary | 403 | 2.43 | 0.10 | 0.18 | – | – |
| Medium, las z bliska | klastry | 326 | 3.03 | 0.14 | – | 0.89 | 989 |
| Medium, z góry | stary | 388 | 2.55 | 0.09 | 0.05 | – | – |
| Medium, z góry | klastry | 367 | 2.69 | 0.10 | – | 0.18 | 141 |
| Low, las z bliska | stary | 894 | 1.06 | 0.09 | 0.13 | – | – |
| Low, las z bliska | klastry | 699 | 1.40 | 0.08 | – | 0.54 | 471 |

- **Z daleka las klastrowy kosztuje tyle co impostory** (+0,3–1 ms), choć to prawdziwa geometria z liśćmi:
  hierarchia schodzi do kilku klastrów na drzewo, korzenie zbyt szczegółowych poziomów DAG odpadają już przy
  instancji (bez tego kolejka węzłów rosła o `levelCount` wpisów na drzewo).
- **Las z bliska na Epickiej: +4,7 ms, z czego +3,6 ms to cienie** (mapy 4096², ~95 tys. klastrów i 5,5 mln
  trójkątów w kaskadach). Stary las rzucał cienie uproszczoną siatką kart. Mnożnik liści w cieniach ×3 zamiast ×2:
  −0,8 ms. Dalsze oszczędności – wirtualne mapy cieni (cache stron statycznego lasu) w późniejszym kroku.
- Generowanie instancji (etap 3 `tree_cull.comp`) i etap 0 klastrów: < 0,1 ms przy 50–70 tys. instancji.
- Siatki 32 rodzajów: 0,93 mln trójkątów, ~0,4–0,7 s w `JobSystem` przy starcie (do tego czasu stare drzewa).

## 1.9c – wiatr w klastrach, bez starego lasu

Te same ujęcia, 6 s pomiaru, wiatr ze sceny openworld. Stary las usunięty (od tej wersji w wierszu benchu nie ma
kolumny „Drzewa”: kolumny po „Cienie” przesunięte o jedną w lewo). „Klastry” = wybór + bufor widoczności.

| Ujęcie | FPS | GPU ms | Cienie ms | Klastry ms | Trójkąty kadru | 1.9b FPS |
|---|---|---|---|---|---|---|
| Epic, las z bliska | 72 | 13.92 | 4.39 | 2.00 | 3254 | 71 |
| Epic, z góry | 84 | 11.87 | 1.07 | 1.26 | 3151 | 92 |
| Epic, horyzont | 76 | 13.18 | 1.92 | 1.18 | 3058 | 84 |
| High, las z bliska | 130 | 7.65 | 0.66 | 2.06 | 3310 | 138 |
| High, z góry | 145 | 6.84 | 0.35 | 0.95 | 1886 | 162 |
| Medium, las z bliska | 305 | 3.23 | 0.16 | 0.87 | 1025 | 326 |
| Low, las z bliska | 661 | 1.47 | 0.10 | 0.57 | 482 | 699 |

- **Wiatr kosztuje +0,1–0,8 ms**: wektory ruchu obejmują teraz każdy piksel drzewa (`cluster_velocity.frag` liczy
  trzy wierzchołki trójkąta dwa razy), a wierzchołki są przesuwane w `cluster.vert`, rastrze programowym
  i odtworzeniu piksela. Obrysy powiększone o wychylenie (≤ ~0,5 m) prawie nie zmieniają liczby klastrów.
- Cienie bez shadera fragmentów (sama głębia) – na Epickiej z bliska −0,1 ms mimo wiatru w kaskadach.
- Różnice „z góry”/„horyzont” na Epickiej są częściowo szumem faz nieba (±2 ms między uruchomieniami).

## 1.9c – miganie lasu przy dużej gęstości

Las przy gęstości 2 (Epicka, kamera w lesie `-3380 50 -3250 90 -3`) migał: znikały całe liście i kawałki gałęzi,
także w cieniach. Przyczyna: lista klastrów kadru (połowa sprzętowa: 131 tys.) przepełniona – 166 tys. klastrów;
nadmiar odpadał w kolejności wątków GPU, więc co klatkę inny. Poprawki: większe listy (kadr 2¹⁹, kaskady 2¹⁸,
zasłonięte 2¹⁸; ~22 MB zamiast ~11 MB), w cieniach przelewanie do drugiej połowy listy kaskady, licznik
przepełnień w statystykach i w logu `--bench`. Drugie źródło – TAA na gałązkach cieńszych niż piksel (bez TAA obraz
stoi): dla nieruchomych pikseli szersze przycinanie historii (do ±3σ) i połowa wagi bieżącej klatki.

Pomiar: 40 klatek co ~30 ms (z wiatrem), „błysk” = piksel zmienia jasność o > 40 (cienie: > 30) i wraca w następnej
klatce (płynny ruch go nie daje).

| Ujęcie | Błyski przed | Błyski po |
|---|---|---|
| Drzewo z bliska (gęstość 2) | 32 175 | 3 954 |
| Dół kadru: liście, cienie na ziemi | 72 889 | 1 594 |

Koszt bez zmian (Epicka z bliska 70 FPS, Wysoka 136 FPS; gęstość 2 w lesie: 39 FPS, cienie 10,9 ms).

## 1.9c – oświetlenie drzew

Pnie i korony były stale ciemne: siatki drzew miały odwróconą kolejność wierzchołków, a shadery klastrów odwracają
normalną trójkąta widzianego od tyłu – każda widoczna powierzchnia drzewa dostawała normalną od kamery (podgląd
widoczności słońca: przy słońcu za kamerą wszystkie pnie „odwrócone od słońca”). Poprawka: kolejność zgodna
z normalnymi (test), liście bez odwracania (normalna korony), cień drzew próbkowany bliżej słońca o błąd ich
uproszczenia w mapie cieni. Średnia jasność koron (skraj lasu, słońce z boku): 50,9 → 50,3–53,7 przy jaśniejszych
pniach i wierzchołkach koron (dolna, odwrócona od słońca część korony słusznie ciemniejsza); bez cieni drzew: 72.
Koszt bez zmian (Epicka z bliska 71 FPS, Wysoka 141 FPS).

## 1.10a – woksele dla daleka

Te same ujęcia, 6 s pomiaru, 1600×900. Wiersz benchu ma na końcu trzy nowe kolumny: czas `GpuPhase::ClusterVoxels`
(„Klastry - woksele”), liczba instancji rysowanych wokselami i tysiące promieni (piksele wpisów wokseli).

| Ujęcie | Woksele: FPS | GPU ms | Woksele ms | Instancje | Promienie (tys.) | Trójkąty: FPS | GPU ms |
|---|---|---|---|---|---|---|---|
| Epic, las z bliska | 73 | 13.72 | 0.03 | 972 | 146 | 72 | 13.85 |
| Epic, z góry | 90 | 11.06 | 0.61 | 48 276 | 6 608 | 91 | 10.99 |
| Epic, horyzont | 77 | 12.99 | 1.05 | 49 291 | 7 193 | 75 | 13.36 |
| High, las z bliska | 136 | 7.34 | 0.03 | 852 | 124 | 137 | 7.28 |
| High, z góry | 164 | 6.10 | 0.47 | 21 935 | 4 415 | 163 | 6.14 |
| High, horyzont | 139 | 7.19 | 0.87 | 22 546 | 5 013 | 146 | 6.86 |

- **Koszt jak trójkąty** (−0,4…+0,3 ms): to, co zabierają woksele, oddaje raster i wybór klastrów (w horyzoncie
  na Wysokiej 46 → 5 tys. klastrów kadru). Z daleka korony są pełniejsze i mają bryłę (światło z góry i z boku).
- **Marsz tylko po maskach**: pierwsza wersja (woksel = pudełko o boku √krycie przesunięte w komórce, odczyt
  danych w każdej komórce) kosztowała 1,74 ms na Wysokiej w horyzoncie; wypiekanie z losowaniem wokseli wg krycia
  (pełne komórki) → 0,83 ms. Sam setup wpisów (prostokąty, test głębi) = 0,25 ms.
- **Próg przejścia**: poziom ≥ 2 (`ClusterParams::voxelMinLevel`). Z poziomem 0 woksele obejmowały drzewa bliżej
  (24 tys. instancji, 7,2 mln promieni) i kosztowały 2,4 ms; z poziomem 3 tylko 3 tys. drzew na samym horyzoncie.
  Promieni jest 4–10× więcej niż pikseli lasu (prostokąty drzew zachodzą na siebie) – do zrobienia w 1.10b
  (Hi-Z wpisów, przejście per węzeł).
- Presety: Średnia (`voxelPixels` 1,5 px; z góry 366 → 388 FPS, 2,7 tys. drzew wokselami), Wysoka i Epicka (1 px).
  Niska bez – las kończy się (500 m) zanim drzewa przejdą na woksele (7 instancji, +0,05 ms).

## 1.10b – pomiary wokseli

Licznik promieni (Wysoka, horyzont, ~5 mln wątków na klatkę przy wpisach 64 px): 27% wątków poza pudełkiem
drzewa (prostokąt obejmuje rzut pudełka), 62% pozostałych kończy test głębi (bliższa geometria już w buforze
widoczności – woksele zasłaniają się nawzajem bez sortowania), marszów 1,33 mln: 0,43 mln trafień, 0,9 mln przelotów
przez prześwity korony. Koszt to przede wszystkim marsz i opóźnienia pamięci, nie liczba wątków.

| Zmiana / próba | Wynik |
|---|---|
| Wpisy 32 px zamiast 64 (osnowa na wpis) | wątki −8…−12% (Epic horyzont 7,19 → 6,34 mln), czas wokseli bez zmian – zostaje |
| Bliskie wpisy przed dalekimi (dwa dispatche) | 0,86 vs 0,87 ms – bez zmian (test głębi już odcina 62%), wycofane |
| Woksele od poziomu 1 (drzewa ≤ ~32 px) | High nad lasem 8,97 → 8,55 ms, Epic 17,69 → 16,57 ms; Epic w lesie 14,3 → 15,8 ms (głównie szum całej klatki – dokładniej w 1.10c: +0,1…+0,2 ms) – zostaje poziom 2 |
| Cienie dalekich drzew (Epic horyzont, `--trees` 2500 / 600 / 0) | cienie 1,73 / 1,68 / 0,48 ms – dalekie drzewa +0,05 ms, woksele w cieniach zbędne |
| Kolor (średnie RGB lasu, trójkąty → woksele) | horyzont 44,6/70,4/47,7 → 44,8/67,8/47,7; z góry 50,9/78,7/49,7 → 51,1/77,4/49,7 |

Ujęcie „nad lasem”: `--camera -3470 70 -3250 90 -3`. Daleki las (drzewa za 600 m) na Epickiej w horyzoncie
kosztuje razem 1,9 ms, z tego woksele 1,04 ms (49 tys. drzew) – to zastąpi proxy bez instancji (1.11).

## 1.10c – bliższe woksele dla drzew niezasłoniętych

Różnice są mniejsze niż szum całej klatki (±1 ms), więc mierzona jest **suma etapów klastrów** (wybór + raster +
woksele + cieniowanie), warianty na przemian, mediana z 3 powtórzeń (szum ±0,05–0,1 ms), 1600×900:

| Ujęcie | Poziom 2 (1.10b) | Poziom 1 dla wszystkich | Poziom 1, ≥ 4 z 8 oktantów widocznych |
|---|---|---|---|
| Epic, nad lasem | 3.63 | 3.14 | **3.23** |
| Epic, skraj lasu | 3.84 | 3.77 | **3.69** |
| Epic, las z bliska | 2.17 | 2.29 | **2.12** |
| Epic, z góry | 1.12 | 1.27 | **1.25** |
| Epic, horyzont | 1.53 | 1.72 | **1.74** |
| High, nad lasem | 3.34 | 2.83 | **2.95** |
| High, skraj lasu (duży szum) | 3.43 | 3.44 | **3.58** |
| High, las z bliska | 2.00 | 2.18 | **1.98** |

- **Zysk tam, gdzie najdrożej**: nad lasem −0,4 ms (raster 2,9 → 2,2 ms, woksele +0,3 ms); w lesie warunek zasłonięcia
  usuwa stratę (+0,1…+0,2 ms bez warunku). Koszt: +0,1…+0,2 ms w tanich ujęciach z wysoka (promienie idą przez całe
  korony, nic ich nie zasłania) – ten las przejmie proxy (1.11).
- **Próg oktantów** 2 / 3 / 4: nad lasem 3,26 / 3,26 / 3,28 ms, w lesie (2 / 4) 2,24 / 2,25 ms – bez różnicy, zostaje 4
  (najmniej drzew bliższymi wokselami). Poziom 0 odrzucony (w lesie +0,3 ms). Średnia (próg 1,5 px): +0,3…+0,4 ms nad
  lasem i w lesie – wyłączone.
- **Bez migania**: zmiany kierunku jasności pikseli w 16 klatkach, nieruchoma kamera, gęstość 2, bez wiatru: 529–922
  bez bliższych wokseli, 499–986 z nimi (skraj lasu 25,5 → 22,9 tys.) – wybór nie skacze widocznie, histereza zbędna.
- **4K** (`--scale 2.4`, Epicka): nad lasem przepełniała się lista klastrów kadru (błąd sprzed 1.10c: 372 tys. klastrów,
  rysowanych 306 tys., reszta wypadała losowo) – `kDrawCapacity` 2^20 (+8 MB); wystarcza też przy gęstości 2 (495 tys.).
  Lista wokseli 2^20 (+8 MB): wystarcza przy gęstości 1 (horyzont ~805 tys. wpisów); przy gęstości 2 w horyzoncie
  pełna – nadmiar drzew rysują trójkąty, nic nie znika.

## 1.11 – daleki las bez instancji

Suma etapów klastrów (wybór + raster + woksele + cieniowanie), 1600×900, warianty na przemian (Epicka i Wysoka
w horyzoncie: mediana z 2 powtórzeń, reszta 1 pomiar; szum ±0,05–0,1 ms). „Bez” = `--proxy 0`, drzewa do `treeDistance`:

| Ujęcie | Bez (ms) | Proxy (ms) | Instancje wokseli bez → proxy | Zasięg lasu bez → proxy |
|---|---|---|---|---|
| Epic, horyzont | 1.78 | **1.56** | 50 605 → 23 902 | 2,5 km → koniec terenu (~3,1 km) |
| Epic, z góry (przed poprawkami z przeglądu) | 1.21 | **1.14** | 49 857 → 24 225 | jw. |
| Epic, nad lasem | 3.27 | **3.24** | 13 002 → 8 392 | jw. |
| Epic, las z bliska | 2.16 | **2.20** | 1 971 → 2 254 | jw. |
| High, horyzont | 1.36 | **1.51** | 23 843 → 22 766 | 1,5 km → koniec terenu |
| Medium, horyzont | 0.17 | **0.33** | 1 459 → 5 | 0,9 km → koniec terenu |
| Low, horyzont | 0.06 | **0.34** | 0 → 0 | 0,5 km → koniec terenu |
| Epic, 4K, horyzont (tylko woksele) | 5.17 | **4.73** | 49 318 → 24 035 | jw. |

- **Zysk to przede wszystkim zasięg**: na Epickiej taniej i dalej, na Niskiej i Średniej las po horyzont za 0,2–0,3 ms
  (cała klatka 1,03 → 1,32 i 2,46 → 2,67 ms) – zostaje włączony we wszystkich presetach.
- **Zasięg widzenia 24 chunki, gęstość 2** (`--view 24 --density 2`, Epicka, horyzont): same drzewa do 5 km nie mieszczą
  się w 131 tys. instancji (przepełnienie `0x10` – drzewa losowo znikają), 2,57 ms; proxy 2,24 ms, 33 tys. instancji,
  bez przepełnień. Cała klatka 14,9 ms, z tego cienie 3,3 ms – do 1.11b i 1.12.
- **Pamięć**: 13,8 MB (12 chunków, Epicka), 24 MB przy 24 chunkach. **Wypiekanie**: 16 chunków ≈ 0,3 ms, tylko
  w klatkach po zmianie siatki terenu, gęstości albo poziomu; w spoczynku 0.
- **Kolor** (średnie RGB lasu za przejściem, drzewa → proxy): 75,7/101,8/100,8 → 73,5/100,9/100,3. Po drodze: ściany
  kolumn 0,12/m były zbyt przejrzyste (prześwity pod koronami), 0,8/m i dół korony z sąsiednich punktów mapy – zgodne.
- **Miganie** (jak w 1.10c, 16 klatek, Epicka, horyzont, nieruchoma kamera): 6 bez proxy, 16 z proxy zmian kierunku
  jasności na cały kadr. Przejście przy ruchu kamery nie było mierzone.
- **Przebieg 2** sprawdzony przez wymuszenie dla wszystkich węzłów: średnie kolory wycinka jak przez bufor widoczności.

## 1.11b – test lasu docelowego

Epicka, 1600×900, RTX 4060, bez VSync; las po koniec terenu. Czas klatki w ms (średnia / 99. percentyl), „przed” = po 1.11.
Gęstość 2 przy zasięgu 32 chunków (8 km), gęstość 1 przy 12 chunkach (3 km):

| Ujęcie | Gęstość 2 przed | Gęstość 2 po | Gęstość 1 przed | Gęstość 1 po |
|---|---|---|---|---|
| nad lasem | 20.18 / 20.89 | **11.16 / 11.72** | 16.17 / 16.77 | **9.86 / 10.49** |
| las z bliska | 15.57 / 16.37 | **9.69 / 10.34** | 13.48 / 14.08 | **9.10 / 9.64** |
| z góry | 11.84 / 12.59 | **8.75 / 9.31** | 10.41 / 11.13 | **7.98 / 8.58** |
| horyzont | 15.07 / 16.01 | **9.70 / 10.53** | 12.67 / 13.32 | **8.76 / 9.67** |
| skraj | 21.41 / 22.69 | **11.34 / 12.11** | 17.05 / 17.72 | **10.40 / 11.03** |
| korony (najcięższe) | 43.58 / 45.20 ¹ | **15.81 / 16.70** | – | **14.20 / 14.97** |

| Lot, gęstość 2 | Przed | Po | Najdłuższa klatka po |
|---|---|---|---|
| nad lasem → korony, 40 m/s (12 chunków) | 38.05 / 45.40 | **15.11 / 16.28** | 16.4 |
| horyzont, 100 m/s (24 chunki) | 13.52 / 14.68 | **10.14 / 10.97** | 11.1 |

¹ przy 12 chunkach, z przepełnieniem listy cieni (`0x4` – część cieni wypadała losowo). Po zmianach bez przepełnień.

- **Cel osiągnięty na 1600×900**: wszystkie ujęcia mieszczą się w 16,7 ms; w koronach przy gęstości 2 i 32 chunkach bez
  zapasu (1,1% klatek ponad 16,7 ms, najdłuższa 16,7). Wysoka w tym samym miejscu: 12,0 ms. Większe rozdzielczości nie były mierzone.
- **Zasięg prawie nic nie kosztuje, gęstość tak**: 12 → 32 chunki przy gęstości 2 to +0,2 ms nad lasem przed zmianami.
  W zasięgu drzew (2,5 km) jest 1,44 mln miejsc na drzewa, dalej las rysują kolumny koron.
- **Cienie** (największy koszt, korony 24,5 → 3,5 ms bez zmiany obrazu): do kaskad trafiało wszystko, co leży w kuli
  wokół widoku – 42 mln trójkątów, po odrzuceniu obiektów, których cień nie trafia w kadr, 5,3 mln. Epicka: liście
  w cieniach 2× → 3× (jeszcze −1,5 ms; wzór cieni liści trochę inny, średnie kolory takie same).
- **Raster programowy**: dispatch bez limitu 65 535 klastrów i próg 8 → 32 px: korony 7,75 → 5,2 ms, skraj 3,1 → 2,4 ms,
  drzewa testowe `--cluster-trees 3` z bliska 1,25 → 0,81 ms. Sprzęt liczy wierzchołki (z wiatrem) osobno dla każdego
  trójkąta, compute raz na klaster. Próg / raster w koronach: 8 px 7,75, 16 px 5,94, 24 px 5,33, 32 px 5,21, 64 px 5,40.
- **Chmury**: przeskakiwanie pustego nieba i wcześniejsze wyjścia (obraz bez zmian) 5,7 → 4,4 ms w koronach; Epicka
  64 → 48 kroków: 4,45 → 3,6 ms, średnie kolory nieba takie same.
- **Sprawdzone i odrzucone**: `clusterError` 1,5 px (raster 7,7 → 4,4 ms, ale widać grubsze liście), `voxelPixels` 1,5–2
  (−0,4…−1 ms).
- **Przejście drzewa → kolumny w locie** (40 m/s, 12 klatek, zmiany kierunku jasności): 704 tys. z kolumnami i 704 tys.
  bez nich – przejście nie dodaje migania.
- **Co zostaje**: raster gęstych koron (5,2 ms), niebo (3,6 ms → 1.18), cienie (2,3 ms → 1.12).

## 1.12a – wirtualna mapa cieni (strony z cache)

Epicka, 1600×900, RTX 4060, bez VSync, gęstość 2, 32 chunki, wiatr 0,4; 3–5 s pomiaru. „Cienie” = etapy „Cienie” + „Cienie - strony”
(ms), kaskady (`--vsm 0`) → wirtualna mapa (`--vsm 1`). **Część wyników jest zaniżona** (korony, skraj, las z bliska, lot, Wysoka):
zob. sprostowanie w 1.12b – w stanie ustalonym korony ok. 1,4 ms, skraj ok. 1,9 ms, nadal taniej niż kaskady (2,48 i 2,44 ms).

| Ujęcie | Cienie | GPU razem | Klatki > 16,7 ms |
|---|---|---|---|
| nad lasem | 1.91 → **0.32** | 12.58 → **10.14** | 0 → 0% |
| las z bliska | 2.08 → **0.47** | 10.71 → **9.72** | 0 → 0,2% |
| z góry | 0.64 → **0.13** | 9.30 → **8.98** | 0 → 0% |
| horyzont (średnia z 2) | 0.49 → **0.10** | 10.68 → **10.21** | 0,2 → 0% |
| skraj | 2.44 → **0.92** | 12.59 → **12.11** | 0,3 → 0% |
| korony (najcięższe) | 2.48 → **0.46** | 16.43 → **14.25** | 28,7 → 0% |
| lot nad lasem → korony, 40 m/s | 2.46 → **0.88** | 15.88 → **14.23** | 19 → 6% |

| Słońce w ruchu | Cienie | GPU, 99. percentyl klatki |
|---|---|---|
| nad lasem, 0,3°/s | 1.70 → **0.40** | 11.53 → 10.27, p99 14,7 → 14,1 |
| korony, 0,3°/s | 2.67 → **1.04** | 17.51 → 15.95, p99 19,2 → **21,9** |
| nad lasem, 5°/s | **1.58** → 2.5–3.9 | 11.51 → 12.4–13.9 |
| korony, 5°/s | **2.47** → 6.27 | 16.72 → 21.26 |

- **Zysk z pamiętania stron**: nieruchoma scena z wiatrem rysuje średnio 1–90 stron z 77–650 używanych. Do tego cienie są
  ostrzejsze: teksel ≤ 1 px ekranu (z bliska 0,8 cm), pula 128 MB zamiast 256 MB kaskad.
- **Niższe presety** (skraj): Niska 0.12 → 0.15, Średnia 0.21 → 0.23, Wysoka 0.67 → 0.75 ms – kaskady były tam małe i tanie;
  strony dają ostrość, nie czas.
- **Słońce w ruchu to słaby punkt**: każda zmiana kierunku unieważnia wszystko, a grube strony (do 240 m) mieszczą tysiące drzew
  z najgrubszym cięciem klastrów. Pomogło: bez stron zapasowych w ruchu, teksele 2× grubsze przy szybkim (nad lasem 6,5 →
  2,5–3,9 ms). Bez drzew 0,23 ms – właściwe rozwiązanie to kolumny koron i woksele w grubych poziomach (1.12b).
- **Lot**: nagle odsłonięty widok to ponad 300 nowych stron w jednej klatce (najdłuższa klatka 25 ms). Limit 192 stron na klatkę
  (poza ruchem słońca) rozkłada to na dwie: 20 ms; kaskady 17,9 ms.
- **Wnętrze lasu**: strony z wiatrem odświeżane co 2–32 klatki wg poziomu i ciasne obrysy ugięcia: 4,8 → 1,5 ms.
- **Miganie** (12 klatek, zmiany kierunku jasności, skraj −8°, kaskady / strony): bez wiatru 10 432 / 11 942, słońce 1°/s
  1,16 / 1,26 mln, lot 8 m/s 1,25 / 1,26 mln.
- **20 000 ruchomych Partów** (z bliska, zasięg domyślny): 1,88 → 2,11 ms, wszystkie strony nieaktualne co klatkę.
- Mierzone tylko na RTX 4060 i 1600×900. Limit 192 stron doszedł po serii pomiarów; powtórzone po nim: skraj, las z bliska, lot
  (średnia i procent) i szybkie słońce nad lasem.

## 1.12b – cień po horyzont (daleki las z kolumn koron)

Warunki jak w 1.12a: Epicka, 1600×900, RTX 4060, gęstość 2, 32 chunki, 2–5 s pomiaru. „Cienie” = „Cienie” + „Cienie - strony” (ms).

**Sprostowanie do 1.12a**: wczytywanie świata było brane za ruch słońca, więc przez pierwsze ok. 1000 klatek cienie miały 2×
grubsze teksele. Część wyników w tabeli 1.12a (korony, las z bliska, lot, Wysoka na skraju) zmierzono w tym stanie. Ta sama
wersja mierzona 24 s: korony **1.39** zamiast 0.46, skraj **1.92** zamiast 0.92 (średnia razem z grubszym początkiem).
Błąd jest poprawiony.

| Ujęcie | Cienie 1.12a | Cienie 1.12b | GPU razem 1.12b |
|---|---|---|---|
| nad lasem | 0.32 | 0.38 | 9.97 |
| las z bliska | 0.47¹ | 0.38 | 8.63 |
| z góry | 0.13 | 0.11 | 8.63 |
| horyzont | 0.10 | 0.10 | 9.86 |
| skraj | 1.92² | 1.96 | 11.8 |
| korony | 1.39² | 1.52 | 15.56 |
| lot nad lasem → korony, 40 m/s (średnia z 2) | 0.86¹ | 1.19 | 14.60 (1.12a: 14.14) |
| nad lasem, słońce 0,3°/s | 0.40 | **0.24** | 9.99 |
| korony, słońce 0,3°/s | 1.04 | **0.77** | 14.51 |
| nad lasem, słońce 5°/s | 2.5–3.9 | **1.20** | 10.92 |
| korony, słońce 5°/s | 6.27 | **4.73** | 18.49 |

¹ co najmniej częściowo z grubszymi tekselami. ² pomiar 24 s.

- **Cienie na całym terenie prawie za darmo**: horyzont z `--far-shadows 1` / `0`: cała klatka 9,86 / 9,66 ms, stron w użyciu
  450 / 77. Niska i Średnia: różnica w granicach błędu (1,47 / 1,50 i 2,74 / 2,66 ms), dlatego włączone we wszystkich presetach.
- **Ruch słońca**: grube strony nie rysują już drzew. Zostają bliskie strony (poziomy do 6): w koronach przy 5°/s nadal drożej niż
  kaskady (2,47 ms). Kolumny już od poziomu 5 dałyby 3,1 ms, ale byłyby widoczne jako klocki od ok. 160 m.
- **Niskie słońce to słaby punkt** (korony, `--sun-height 8`): pas pod każdą stroną jest 7× dłuższy. Bez ruchu 4,7 ms (kaskady
  5,9 ms), przy 5°/s 23,0 ms. Rzadsze odświeżanie wiatru nie pomogło. Wejście do 1.12c. 1.12a nie była tak mierzona.
- **Pula**: `--scale 2` (jak 4K) na horyzoncie: 1190 z 2048 stron, 0,44 ms; przy puli 512 stron teksele same grubieją do 350 stron.
- **Miganie** (skraj, słońce 0,3°/s, 8 klatek, zmiany kierunku jasności): 1.12a 584 tys., 1.12b 583 tys.
- Mierzone tylko na RTX 4060. Prawdziwe 4K, ekran o innych proporcjach i mały kąt widzenia (zoom) sprawdzone tylko w kodzie.
