# Plan rozwoju

## Zrobione

- [x] Otwarty świat: streaming chunków w wątkach, LOD z „spódniczkami”, floating origin (double), teren proceduralny
- [x] Renderer Vulkan 1.3 (dynamic rendering, sync2, volk, VMA), reverse-Z, uniformy klatki, mgła i oświetlenie
- [x] Scena: encje EnTT, hierarchia, UUID, Party (blok, kula, walec, klin, płyta), raycast
- [x] Zapis/odczyt scen `.kscene` (JSON)
- [x] Dear ImGui (docking) na Vulkanie
- [x] Edytor Kaput Studio: Eksplorator, Właściwości, Wstaw, Konsola, gizmo, przyciąganie, cofanie/ponawianie
- [x] Skrypty Lua 5.4, tryb Graj/Stop, edytor kodu
- [x] Własne Kaput Lua API: `vec3`/`quat`/`color`, `obj:on("touch")` z punktem i siłą uderzenia, `touchEnd`,
      `destroy`, `delay`/`every` z `:off()`, `scene.find("a/b")`, `scene.raycast`, atrybuty obiektów, `player`, `input`;
      definicje typów dla VS Code (`docs/api/kaput.lua`)
- [x] Edytor kodu: zakładki Scena/skrypty/Dokumentacja, kolorowanie, podpowiedzi API, sygnatury, sprawdzanie składni,
      Ctrl+klik → dokumentacja, automatyczne `end` i wcięcia
- [x] Własne shadery i materiały: GLSL kompilowany w locie (glslang), shadery „surface” + `vertex`, parametry
      `uniform` we Właściwościach i z Lua (`mat:setParam`), hot reload, przezroczystość, edytor kodu GLSL
      z podpowiedziami i błędami w liniach (zob. SHADERS.md)
- [x] Shadery, ciąg dalszy: tekstury (`sampler2D`, hot reload obrazów) i UV prymitywów (`s.uv`, `s.tiledUv`,
      `triplanar`), pełny `fragment()`, parametry per Part (Właściwości i `part:setParam`), strażnik pętli,
      przetrwanie TDR (odtworzenie renderera, blokada podejrzanych materiałów), biblioteka `.kmat` (import/eksport)
- [x] Grafika: przebiegi klatki (cienie → scena → UI), MSAA 1–8x przełączane w locie, cienie kaskadowe słońca (CSM,
      stabilne, PCF), niebo z tarczą słońca i barwami wieczoru, mgła w kolorze nieba, woda morska (fale, odbicie,
      odblask, cienie), tekstury terenu (splatting wg wysokości i nachylenia, triplanar na skałach), oświetlenie PBR
      (`s.roughness`, `s.metallic`, odbicie nieba) także w materiałach użytkownika
- [x] Grafika, ciąg dalszy: obraz sceny w HDR, bloom, automatyczna ekspozycja, tonemapping ACES i korekcja barw
      (ustawienia w scenie: Lighting → Ekspozycja i efekty), światła punktowe i reflektory (klasa Light, clustered
      forward – setki lamp), skalowalność grafiki (presety Niska–Epicka, rozdzielczość renderowania, cienie, limit
      świateł; Widok → Grafika)
- [x] Woda i teren: kopia sceny dla przezroczystych (refrakcja, głębia), woda z falami Gerstnera, pochłanianiem
      światła wg głębokości, pianą przy brzegu, odbiciami SSR i odblaskami lamp; teren z mieszaniem warstw wg
      wysokości tekstur, bez powtarzania tekstur, z reliefem, mokrym piaskiem i kaustykami; normal mapy
      w materiałach (`normalMap`, `bumpNormal`) i `sceneColor`/`sceneDepth` dla szkła
- [x] Ocean: siatka LOD przypięta do świata (bez przeskoków przy ruchu kamery), 32 fale liczone w pikselu,
      białe grzywy z jakobianu, prześwit turkusu w grzbietach, stan morza (gładko–sztorm) w scenie i w edytorze
- [x] Chmury wolumetryczne (raymarching, światło słońca przez chmurę, perspektywa powietrzna), cienie chmur na
      terenie i wodzie, chmury w odbiciach wody; zachmurzenie i wiatr w Lighting, jakość chmur w Widok → Grafika
- [x] TAA (jitter Haltona, przerzutowanie historii, przycinanie wariancją) i SSAO (z głębi, rozmycie z zachowaniem
      krawędzi); presety: TAA od Średniej, SSAO od Wysokiej, MSAA tylko na Epickiej
- [x] Trawa GPU-driven: compute wybiera źdźbła (maska łąki, zasięg wg rangi, kadr), rysowanie pośrednie w 3 LOD,
      wiatr, kolor z tekstury terenu; wysokość/wiatr w Terrain, zasięg/gęstość w Widok → Grafika
- [x] Odrzucanie: frustum culling (teren, trawa, Party, światła, kaskady cieni) i distance culling Partów
      (`drawDistance` per Part, próg wielkości na ekranie w presetach)
- [x] Fizyka Jolt (double precision): `Anchored`/`CanCollide`, kolizje terenu per chunk, kontakty, prędkość,
      impulsy, raycast; postać gracza (WASD, skok, kamera z trzeciej osoby) w trybie Graj, tryb Uruchom bez postaci

## Następne kroki (w kolejności)

1. **Grafika** (priorytet; realizujemy po kolei, każda technika z przełącznikiem/presetem w `GraphicsSettings`):
   - [x] 1.1 **Oświetlenie z otoczenia (IBL)** – niebo z chmurami w cubemapie (jedna ściana na klatkę),
     światło rozproszone i przefiltrowane odbicia GGX w `shade()`, woda odbija chmury wolumetryczne (gdy SSR nic nie
     trafi); `environment` / `environmentDiffuse` dla shaderów użytkownika. Dalej: lokalne sondy odbić (wnętrza).
   - [x] 1.2 **Wektory ruchu i TAA dalej** – przebieg ruchu (ruchome Party, trawa na wietrze; reszta z głębi i ruchu
     kamery), ruch bez jittera, upscaling TAA przy `renderScale` < 1 (wynik i postprocess w rozdzielczości okna,
     wyostrzanie), Średnia = 75% z upscalingiem. Dalej: ujemny LOD bias tekstur przy upscalingu, wektory ruchu
     dla wierzchołków przesuwanych w shaderach materiałów.
   - [x] 1.3 **Trawa dalej** (wg „Procedural Grass in Ghost of Tsushima”) – źdźbła jako krzywe Béziera, kępy
     (Voronoi: wysokość, kierunek, odcień), wiatr z powiewami i kołysaniem, cieniowanie wzdłuż źdźbła (prześwit,
     żyłka, AO, mniej połysku w oddali), cienie trawy w bliskich kaskadach (od Wysokiej), uginanie i wycinanie
     trawy przez Party i postać gracza, teren pod trawą przyciemniony bez granicy zasięgu; spokojny wiatr dla
     wysokiej trawy, płynne LOD (geomorfing, stopniowe przerzedzanie), łąka w oddali na terenie (łaty, fale
     powiewów). Dalej: kwiaty/odmiany źdźbeł, kępy na plaży, składanie krótkich źdźbeł, trwałe ślady zgniecenia.
   - [x] 1.4 **Drzewa i krzewy** – proceduralne drzewa (3 gatunki × 3 odmiany: liściaste, iglaste, krzewy; pień
     i gałęzie z rurek, liście/igły na kartach rysowane shaderem), rozmieszczenie per chunk (lasy i polany,
     wyżej iglaste, gęstość lasu w scenie), wybór na GPU (odległość, kadr, kaskady cieni), 2 poziomy siatek
     i impostory (atlas 8 kierunków, kolor + normalne) z przejściami ditherem, wiatr w koronach (te same powiewy
     co trawa), cienie, wektory ruchu, kolizje pni. Dalej: więcej gatunków i opadłe liście, impostory oktaedryczne
     (widok z góry), cienie impostorów w dalekiej kaskadzie, edycja/sadzenie drzew w edytorze.
   - [x] 1.5 **Hi-Z i odrzucanie zasłoniętych** – piramida głębi (compute, najdalsza głębia w mipach) z głębi
     nieprzezroczystych, dostępna shaderom (set 0 / binding 9, `kaputHiZOccluded`); dwa przebiegi: najpierw
     z piramidą poprzedniej klatki, potem kandydaci sprawdzani z piramidą bieżącej klatki (bez znikania przy
     odsłanianiu); drzewa (za wzgórzem ~13 tys. mniej), przełącznik w Widok → Grafika, licznik w statystykach.
     Dalej: Party (instancje na GPU), klastry (1.6), SSGI (1.9); test odrzucania także dla cieni.
   **Kierunek: wirtualna geometria zamiast impostorów** (jak „pseudo-Nanite” z przykładowego zrzutu: cluster LOD,
   woksele dla daleka, proxy bez danych instancji, hybrydowe GI bez raytracingu). Cel: gęsty las do horyzontu
   (miliony drzew w zasięgu), stałe 60 FPS na Epickiej. Zasady dla wszystkich kroków niżej:
   - koszt ma zależeć od **pikseli na ekranie**, nie od liczby obiektów – nic nie jest rysowane ani sprawdzane
     pojedynczo, jeśli na ekranie jest mniejsze od piksela; hierarchia: komórki → instancje → klastry → woksele;
   - **bez impostorów i ditheru LOD** – przejścia przez błąd geometryczny < 1 px (presety zmieniają tylko próg błędu
     i zasięgi, Niska też bez impostorów); obecne impostory drzew znikają w 1.9;
   - wszystko GPU-driven: CPU nie zna widocznych obiektów, jedno polecenie pośrednie na rodzaj przebiegu
     (`multiDrawIndirect` + `drawIndirectCount`, mesh shadery – gdy GPU je ma), odrzucanie przez Hi-Z (1.5) w dwóch
     przebiegach;
   - te same dane służą cieniom (wirtualne mapy cieni) i GI (woksele) – jedna reprezentacja sceny;
   - własne shadery użytkownika zostają (CLAUDE.md): materiał rozwiązywany z visibility buffera wywołuje `surface()`,
     a materiały z `vertex()` (przesuwanie wierzchołków) idą osobną ścieżką z powiększonymi granicami klastrów.
   - [x] 1.6 **Komórki lasu i rozmieszczenie na GPU** – drzewa w komórkach (np. 64 × 64 m) z obrysem, odrzucanie
     najpierw całych komórek (kadr, Hi-Z, odległość), drzewa tylko w komórkach bliskich i widocznych; rozmieszczenie
     liczone na GPU z ziarna komórki (hash + gęstość lasu + wysokość terenu z mapy wysokości na GPU) – bez buforów
     instancji z CPU; to samo rozmieszczenie (ten sam kod, wspólny nagłówek) w `kaput_core` dla kolizji pni przy
     graczu. Kompaktowanie list sumą prefiksową zamiast atomików na kubełek, `drawIndirectCount`. Gęstość
     prawdziwego lasu (300–1000 drzew/ha), statystyki: komórki / drzewa w zasięgu / rysowane.
     Zrobione: kandydaci co 4 m (do ~625/ha, najgęstsze chunki ~360/ha ze skrajami i polanami), komórki 32 m
     z odrzucaniem (odległość, kadr, Hi-Z, kaskady), drzewa liczone na GPU z siatki lasu (co 32 m, niezależna
     od LOD) i siatki terenu, kompaktowanie w grupie (jeden `atomicAdd` na kubełek), `multiDrawIndirect`
     z `firstInstance`; ~1,4 mln miejsc w zasięgu na Epickiej przy ~90 FPS. Dalej: `drawIndirectCount`
     i listy bez stałych pojemności (sumy prefiksowe), gdy rysowanie przejdzie na klastry (1.7).
   - [x] 1.6b **Pomiar wydajności (baseline)** – timery GPU per przebieg (timestampy Vulkan; czas GPU zamiast
     samego FPS, który ogranicza VSync) w statystykach edytora i openworld; tryb pomiaru w openworld (`--bench`:
     stała kamera bez wejścia, rozgrzewka, średnie z kilku sekund, wynik do pliku, gęstość i zasięg lasu z linii
     poleceń); zestaw ujęć (las z bliska, z góry, horyzont) i wyniki obecnego lasu (siatki + impostory)
     w `docs/PERFORMANCE.md` – punkt odniesienia dla kolejnych kroków (każdy krok grafiki dopisuje tam pomiar).
     Wynik (RTX 4060, 1600 × 900, Epicka): 82–100 FPS, klatka ograniczona przez GPU; drzewa 0,2 ms wyboru
     + 0,6–1,35 ms rysowania, najdroższe niebo z chmurami (3,8–7 ms); zasięg lasu ogranicza zasięg terenu.
   - [ ] 1.7 **Wirtualna geometria: klastry i visibility buffer** – rdzeń jak Nanite, w krokach:
     - [x] 1.7a **Zasoby klastrowe (CPU)** – siatki dzielone na klastry (≤ 128 trójkątów) z hierarchią uproszczeń
       (DAG, meshoptimizer `clusterlod`), sfery i błąd geometryczny klastra oraz jego rodzica, BVH grup na każdy
       poziom; wybór cięcia hierarchii na CPU (referencja dla GPU i testów: błąd < 1 px, cięcie bez dziur
       i podwójnych klastrów); zapis/odczyt binarny (cache na dysku); budowa w wątkach `JobSystem`. W `kaput_core`,
       z testami. Wynik: `geometry/ClusterMesh` (meshoptimizer 1.3); kula 65 tys. trójkątów → 7+ poziomów, przy
       progu 1 px od ~10 tys. trójkątów z bliska do 1 klastra (126) z daleka, pole powierzchni ciągłe.
     - [x] 1.7b **Przejście i odrzucanie na GPU** – zasoby klastrowe w buforach GPU (jedna pula, adresy), instancje
       w buforze; compute: przejście BVH instancji → grup → klastrów (trwałe wątki, kolejka w buforze), cięcie
       błąd < 1 px, odrzucanie klastrów (kadr, stożek normalnych, Hi-Z w dwóch przebiegach jak drzewa); rysowanie
       sprzętowe klastrów (indirect) jeszcze w obecnym przebiegu forward – pierwsze obiekty: drzewa testowe
       w openworld/edytorze; pomiar w `PERFORMANCE.md`.
       Wynik: `render/ClusterRenderer` – przejście BVH dispatchem na poziom (zamiast trwałych wątków), Hi-Z
       w dwóch przebiegach, listy cieni na kaskadę, `GraphicsSettings::clusterError`; openworld
       `--cluster-trees N` (drzewa z `TreeGenerator` jako zasoby klastrowe) i `--cluster-debug`. 100 tys. drzew:
       wybór 0,2 ms, 28–38 tys. klastrów / 1,4–2 mln trójkątów w kadrze, rysowanie 1,9–3 ms + cienie ~3,5 ms.
       Wąskie gardła do kolejnych kroków: drobne trójkąty i karty z alfą w rasteryzacji sprzętowej (1.7c/d),
       cienie z cięciem kamery dla każdej kaskady (osobny, grubszy próg dla cieni albo VSM 1.12), stały koszt
       384 wierzchołków na klaster. Edytor dostanie klastry z Partami (1.8).
     - [x] 1.7c **Visibility buffer** – rasteryzacja klastrów do bufora 64-bit (głębia + ID instancji/klastra/
       trójkąta), rozwiązanie materiałów: klasyfikacja kafli wg materiału, odtworzenie atrybutów (barycentryczne
       + pochodne analityczne), `shade()` raz na piksel z obecnym oświetleniem (cienie, światła, IBL, mgła); wektory
       ruchu z visibility buffera; przezroczyste i woda – dalej forward.
       Wynik: bufor `uint64` na piksel w zwykłym buforze (`atomicMax` głębia | wpis listy + trójkąt, przebieg bez
       załączników – ta sama ścieżka przyjmie raster programowy 1.7d), kafle 16 × 16 z klastrami (compute) →
       jedno rysowanie pośrednie cieniujące piksel raz (atrybuty z promienia kamery i trójkąta, `gl_FragDepth`
       z bufora – zwykły test głębi z resztą sceny). `GraphicsSettings::visibilityBuffer`, bez atomików 64-bit
       rysowanie bezpośrednie. Rysowanie klastrów 2–2,4× szybciej (100 tys. drzew z góry: 3,04 → 1,68 ms).
       Odłożone: klasyfikacja wg materiału i pochodne analityczne – gdy klastry dostaną materiały użytkownika
       i tekstury (1.8; dziś jeden materiał proceduralny), wektory ruchu – klastry są statyczne (TAA z głębi),
       klastry odsłonięte w przebiegu 2 Hi-Z rysowane bezpośrednio (mało). Następne wąskie gardło: **cienie**
       (gęsty las z bliska: 13,6 ms).
     - [x] 1.7c2 **Cienie klastrów** – osobne cięcie hierarchii dla każdej kaskady (błąd w tekselach mapy cieni
       kaskady, `GraphicsSettings::clusterShadowError`; nigdy drobniej niż kamera, cięcie bez dziur), tańszy alpha
       test liści (hasz całkowity zamiast `sin`, `treeLeafCovered` kończy na pierwszej elipsie – także stare
       drzewa), w kaskadzie najpierw klastry od strony słońca (wczesny test głębi odrzuca zasłonięte karty).
       Cienie −14…−24% (100 tys. drzew z góry: 3,62 → 2,93 ms; gęsty las 13,6 → 10,4 ms). Pomiar pokazał, że
       reszta to **wypełnianie** bliskich kaskad 4096² kartami liści (kaskada 0: 4,4 ms, 1: 3,3 ms, 2: 1,6 ms,
       3: 0,5 ms), nie liczba trójkątów – rozwiąże to dopiero cache stron cieni dla statycznej geometrii (VSM, 1.12).
     - [x] 1.7d **Rasteryzator programowy** – drobne trójkąty compute'em (atomiki 64-bit
       `shaderBufferInt64Atomics`/`shaderImageInt64Atomics`; bez nich wszystko sprzętowo), podział wg rozmiaru
       klastra na ekranie; cienie z tej samej ścieżki (przed VSM – kaskady).
       Wynik: `cluster_raster.comp` – grupa = klaster (wierzchołki w pamięci wspólnej, wątek = trójkąt, funkcje
       krawędzi w środkach pikseli, alpha test liści z UV z korekcją perspektywy), zapis `atomicMax` do tego samego
       bufora widoczności. Klaster idzie do compute, gdy promień jego sfery na ekranie < 8 px i leży cały przed
       bliską płaszczyzną (druga połowa listy kadru, dispatch pośredni). `GraphicsSettings::softwareRaster`,
       podgląd `--cluster-debug 3`. Rasteryzacja dalekich lasów 2,8–3,1× szybciej (100 tys. drzew z góry:
       1,75 → 0,62 ms; razem z wyborem i cieniowaniem klastry kosztują tu 0,88 ms wobec 3,25 ms w 1.7b).
       Cienie zostają sprzętowe: ich koszt to wypełnianie bliskich kaskad dużymi klastrami (1.7c2), raster
       programowy cieni wejdzie razem ze stronami VSM (1.12).
     - [x] 1.7e **Narzędzia** – wizualizacje w edytorze (klastry, trójkąty, poziomy hierarchii, overdraw, raster
       sprzętowy / programowy), statystyki (klastry, trójkąty po odrzuceniu), przełączniki w `GraphicsSettings`
       (próg błędu w px w presetach, raster programowy).
       Wynik: Widok → Wirtualna geometria (6 podglądów, las testowy 1 000 / 20 000 drzew – `ClusterTestForest`,
       wspólny z openworld), statystyki klastrów w widoku, `kaputstudio --cluster-forest/--cluster-debug`.
       Przełączniki z 1.7b–d w menu Grafika (próg w px i w tekselach w presetach). Podglądy nic nie kosztują, gdy są
       wyłączone (overdraw: +0,09 ms tylko w swoim trybie).
   - [ ] 1.8 **Party i modele w klastrach** – prymitywy Partów i (po imporcie glTF, pkt 3) modele jako zasoby
     klastrowe; instancje Partów w buforze GPU aktualizowanym tylko przy zmianach (ruchome – osobna lista z
     wektorami ruchu); `MeshRenderer` rysuje przez ten sam potok; distance culling (`drawDistance`,
     `minObjectSize`) przechodzi na GPU.
     - [x] 1.8a **Party** – prymitywy jako zasoby klastrowe (`MeshRenderer::setClusterRenderer`), instancje
       w slotach `ClusterRenderer` (bufor GPU dostaje tylko zmienione sloty), skala niejednorodna (błąd LOD × anizotropia,
       bez stożka normalnych), kolor Partu w `clusterShade`, distance culling na GPU (`drawDistance`,
       `minObjectSize` – sfera zamiast AABB). Nieruchome Party bez materiału idą klastrami; ruchome (wektory
       ruchu), z materiałem, w trybie siatki – klasycznie. Pamięć Partów między klatkami (indeks encji) zamiast
       map budowanych co klatkę. `GraphicsSettings::partClusters`, openworld `--parts/--part-clusters`.
       Wynik: 100 tys. Partów 47 → 138 FPS (CPU `prepare` 9,8 → 2,8 ms, GPU 8,6 → 7,2 ms), 20 tys. – cienie
       1,94 → 1,24 ms.
     - [x] 1.8b **Materiały użytkownika z bufora widoczności** – numer przebiegu materiału w instancji (bity
       24–29), maski materiałów kafli w `cluster_classify`, wariant klastrowy shadera (`generateClusterSurfaceShader`:
       wejścia `Surface` odtworzone z trójkąta klastra, wspólne `common/cluster_pixel.glsl`), przebieg na materiał
       tylko po jego kaflach (`ClusterRenderer::drawMaterialPass`). Klasycznie zostają: `vertex()`, przezroczyste,
       wartości parametrów per Part, ponad 63 materiały. Wynik: 100 tys. Partów (połowa z materiałami) 61 → 158 FPS.
     - [x] 1.8c **Ruch i śledzenie zmian** – ruchome Party w klastrach: poprzednia transformacja instancji
       (bufor za instancjami), bit ruchu w instancji i w masce kafla, wektory ruchu z bufora widoczności
       (`cluster_velocity.frag`, `ClusterRenderer::renderVelocity`); dziennik zmian sceny (`Scene::takeChanges`,
       zapis przez `get<T>()`/`transform()` i sygnały EnTT) – `MeshRenderer::prepare` przelicza tylko zmienione
       Party (z poddrzewami), klasyczne trzyma na osobnej liście, a sprawdzanie kroczące wyłapuje pominięte zapisy.
       Wynik: 100 tys. nieruchomych Partów – `prepare` 2,2 → 0,03 ms; 17 tys. ruchomych – 1,5 ms CPU, 95 FPS
       (klasycznie 87). openworld `--moving-parts`.
     - [x] 1.8d **Wartości per Part w klastrach** – blok parametrów na instancję (256 B, bufor klatki w
       `MeshRenderer`, przepisywane tylko zmienione), numer bloku w dodatkowych danych instancji, wariant
       klastrowy ładuje parametry w `main()` z bloku albo z bloku materiału (ta sama struktura std140); poprzednia
       skala w wektorach ruchu. Wynik: 100 tys. Partów (część z wartościami per Part) – wszystkie klastrami,
       151 FPS wobec 56 klasycznie, `prepare` 0,04 ms.
     - [ ] 1.8e **Modele glTF** (po pkt 3).
   - [ ] 1.9 **Drzewa geometryczne** – nowy generator: tysiące prawdziwych liści/igieł z trójkątów (bez kart
     z alfą), korony z wielu brył, gałęzie do najmniejszych, więcej gatunków (dąb, brzoza, sosna, świerk, buk,
     krzewy, młode drzewa, martwe pnie) i odmian; wszystko jako zasoby klastrowe (1.7), cienie z tej samej hierarchii.
     Wiatr w przebiegu rasteryzacji (deformacja wierzchołków klastra, obrys powiększony o maksymalne wychylenie,
     słabnie z odległością). **Usunięcie impostorów** i dwóch siatek LOD z `TreeRenderer`.
     - [x] 1.9a **Generator i hierarchia liści** – `geometry/TreeGeometry`: 8 gatunków × 4 odmiany (dąb, buk,
       brzoza, sosna, świerk, krzew, młode drzewo, martwy pień), gałęzie rekurencyjnie do galązek, liście (romb
       z nerwem, 2 trójkąty) i igły (1 trójkąt; sosna w kępkach), 1–80 tys. trójkątów na drzewo. Liście
       w hierarchii klastrów nie są zwijane krawędziami (rozłączne elementy znikały z daleka – korony łysiały):
       `ClusterBuildOptions::foliage` – każdy poziom zostawia co drugi liść powiększony √2× (ta sama powierzchnia),
       przez hak w `clusterlod.h` (kopia z łatką `cmake/PatchClusterLod.cmake`). Las testowy na nowych drzewach.
     - [x] 1.9a2 **Tańsze cienie liści** – mnożnik progu cieni dla zasobów z liśćmi (`foliageShadowError`,
       presety 6/4/3/2, menu Widok) i pomijanie dalszych kaskad, do których cień drzewa nie sięga. Epicka:
       cienie lasu testowego 10,1 → 6,3 ms (3000 drzew), 7,4 → 4,2 ms (600 drzew), bez widocznej różnicy.
     - [x] 1.9b **Las świata w klastrach** – `tree_cull.comp` (etap 3) wypisuje instancje klastrowe na GPU (bez
       danych z CPU) za instancjami CPU w buforze klastrów (teraz w pamięci GPU), siatki 32 gatunków/odmian
       budowane w `JobSystem`, cienie z tej samej hierarchii, pnie w fizyce z drzew geometrycznych
       (`GraphicsSettings::clusterForest`, menu Widok). Korzenie poziomów DAG odrzucane już w etapie instancji.
       Z daleka koszt jak impostory (+0,3–1 ms), las z bliska na Epickiej +4,7 ms (głównie cienie).
     - [x] 1.9c **Wiatr w klastrach, koniec impostorów** – deformacja w `cluster.vert`, rastrze programowym
       i odtworzeniu piksela (`common/cluster_wind.glsl`, bit `kClusterInstanceWind`, siła w
       `FrameUniforms::windParams`), obrysy powiększone o wychylenie (instancje, węzły, klastry, Hi-Z), wektory
       ruchu (poprzednia chwila na wierzchołkach trójkąta). Usunięte: stary las (siatki LOD, karty liści z alpha
       testem, impostory, atlas, `tree*.vert/frag`, `TreeGenerator`), `treeDetail`, `clusterForest`,
       `GpuPhase::Trees`; cienie klastrów bez shadera fragmentów. Koszt wiatru +0,1–0,8 ms (wektory ruchu lasu).
   - [ ] 1.10 **Woksele dla daleka** – każdy zasób (rodzaj drzewa, model) wypiekany do rzadkich wokseli (pokrycie,
     kolor, normalna, szorstkość) w kilku rozdzielczościach; najwyższe poziomy hierarchii to woksele zamiast
     trójkątów (przejście, gdy trójkąty klastra są mniejsze od piksela), rysowane do tego samego visibility buffera
     (raymarching cegiełek w compute). Korona z daleka ma objętość i dobre światło z każdego kąta, także z góry.
     - [x] 1.10a **Woksele drzew** – `geometry/VoxelMesh` (wypiekanie z geometrii oryginalnej w `JobSystem`: 5 poziomów
       64→4 wokseli, cegiełki 4³ z maską, woksel 32 bity – normalna z liści + elipsoidy korony + gradientu
       gęstości, AO, rodzaj powierzchni; woksel zostaje z prawdopodobieństwem = krycie jako pełna komórka), pula
       wokseli w `ClusterRenderer`, etap 0 `cluster_cull.comp` wybiera daleką instancję (poziom ≥ 2 z wokselem
       ≤ `voxelPixels` px) → wpisy po 64 piksele prostokąta; `cluster_voxel.comp` – promień na piksel przez rzadką
       siatkę cegiełek do bufora widoczności, odtworzenie piksela powtarza marsz; cienie nadal z trójkątów.
       `GraphicsSettings::farVoxels`/`voxelPixels` (Średnia–Epicka), `GpuPhase::ClusterVoxels`. Pełniejsze korony
       z daleka przy koszcie jak trójkąty (−0,4…+0,3 ms; Wysoka, horyzont: 23 tys. drzew wokselami).
     - [x] 1.10b **Pomiary i dostrojenie wokseli** – licznik promieni (27% poza pudełkiem drzewa, 62% reszty kończy
       test głębi, marsz tylko 1,3 mln z 5 mln, z czego 2/3 to prześwity korony); wpisy po 32 piksele (osnowa, dwa
       na grupę: −10% wątków); podgląd klastrów w openworld także dla lasu świata. Sprawdzone i odrzucone (pomiary
       w `docs/PERFORMANCE.md`): kolejność bliskie → dalekie (bez zmian), woksele od poziomu 1 (nad lasem −0,7…−1,1 ms,
       w środku lasu drożej – zostaje poziom 2, dokładniej w 1.10c), woksele w cieniach (dalekie drzewa to +0,05 ms cieni), kolor
       (średnia lasu zgodna z trójkątami w 1–3 jednostkach).
     - [x] 1.10c **Przejście świadome zasłonięcia** – woksele bliżej (poziom 1, drzewa do ~32 px) tylko dla drzew,
       których co najmniej 4 z 8 oktantów nie są zasłonięte wg Hi-Z poprzedniej klatki, a wiatr rusza je o mniej niż
       próg; `GraphicsSettings::nearVoxels` (Wysoka, Epicka). Etapy klastrów nad lasem −0,4 ms, w lesie bez zmian,
       z wysoka +0,1…+0,2 ms (do przejęcia przez proxy 1.11). Listy klastrów kadru i wokseli powiększone pod 4K.
       Nadal per instancja: drzewo ≤ 32 px ma we wszystkich węzłach prawie ten sam błąd na ekranie, przejście
       per węzeł ma sens dopiero dla dużych modeli.
     - [ ] 1.10d **Woksele modeli** (po imporcie modeli) – zasoby bez danych drzew, kolor instancji, przejście per węzeł
       hierarchii dla dużych modeli; cienie z wokseli razem ze stronami VSM (1.12).
   - [x] 1.11 **Proxy bez danych instancji** – najdalszy las to kolumny koron (2 / 4 / 8 m, węzły 16 × 16 kolumn),
     wypiekane na GPU na chunk z tych samych reguł rozmieszczenia (1.6) i map koron gatunków, bez ani jednej
     instancji; rysuje je ten sam marsz promienia do bufora widoczności co woksele. Przejście, gdy kolumna 2 m ma
     ≤ `forestProxyPixels` px (1 px: ~1,3 km przy 900p, ~1,5 km od 1080p w górę), grubsze poziomy 2× i 4× dalej; las sięga końca
     terenu we wszystkich presetach (dotąd 500 m na Niskiej, 900 m na Średniej). Epicka, horyzont: 51 → 24 tys.
     instancji, −0,2 ms; Niska i Średnia +0,2…+0,3 ms za cały daleki las. Przy zasięgu 24 chunków i gęstości 2 same
     drzewa nie mieszczą się w buforze instancji, proxy tak. Precyzja promieni daleko od początku układu poprawiona
     także dla wokseli (1.10). Bez cieni i wiatru (daleki cień: 1.12); Party i modele: po 1.10d.
   - [x] 1.11b **Test lasu docelowego** – gęstość 1–2, zasięg do 8 km, kamera nieruchoma i w locie (`--fly`): Epicka
     mieści się w 60 FPS (1600×900) na wszystkich ujęciach; najcięższe (między koronami, gęstość 2) 43,6 → 15,8 ms,
     bez zapasu. Dały to: odrzucanie obiektów, których cień nie trafia w kadr (wspólna reguła CPU/GPU), raster
     programowy bez limitu klastrów z progiem 32 px, przeskakiwanie pustego nieba w chmurach oraz Epicka: liście
     w cieniach 3×, chmury 48 kroków. Progi klastrów, wokseli i proxy bez zmian (grubsze widać). Wyniki w
     `PERFORMANCE.md`. Dalszy zapas: 1.12 (cienie) i 1.18 (chmury).
   - [ ] 1.12 **Wirtualne mapy cieni (VSM)** – zamiast 4 kaskad: wirtualna mapa 16k × 16k w stronach (np. 128 px)
     alokowanych tylko tam, gdzie piksele ekranu ich potrzebują; strony z cache – przerysowywane tylko po zmianie
     (ruch słońca, ruchome obiekty, wiatr blisko kamery); rasteryzacja tym samym potokiem klastrów (1.7), daleko
     cień z wokseli i proxy. Ostre cienie liści blisko i cień lasu do horyzontu.
     - [x] 1.12a **Strony, cache i próbkowanie** w dzisiejszym zasięgu cieni – clipmapa 10 poziomów (teksel od 0,8 cm),
       strony 128 px z puli 128 MB (Epicka; kaskady: 256 MB), żądania z głębi sceny, odświeżanie tylko zmienionych stron,
       wiatr okresowo, klastry/teren/Party/trawa w jednym przebiegu, przełącznik w edytorze, kaskady jako zapas. Epicka
       w gęstym lesie: cienie 2,5 → 1,4 ms (sprostowane w 1.12b), nad lasem 1,9 → 0,3. Szybki ruch słońca droższy niż
       w kaskadach (nad lasem 1,6 → 2,5–3,9 ms) – do 1.12b.
     - [x] 1.12b **Cień po horyzont** – daleki las w grubych stronach (teksel od 1 m) z kolumn koron (1.11) zamiast tysięcy
       drzew, zasięg do końca terenu albo gęstej mgły (do 8 km), przełącznik w edytorze. Koszt dalekich cieni w ujęciu na
       horyzont: +0,2 ms całej klatki; słońce 5°/s nad lasem 2,5–3,9 → 1,2 ms, w koronach 6,3 → 4,7 ms.
     - [ ] 1.12c **Raster programowy cieni** – drobne klastry stron w compute (jak 1.7d), jeśli pomiar pokaże zysk. Najdroższe
       są teraz bliskie strony (poziomy do 6) w gęstym lesie: niskie słońce (8°) 4,7 ms, z ruchem 5°/s ok. 23 ms.
   - [ ] 1.13 **Hybrydowe GI (ekran + woksele, bez raytracingu)** – clipmapa wokseli wokół kamery wypełniana
     z tych samych danych co 1.10–1.11 (teren, drzewa, Party), oświetlona słońcem z VSM; SSGI po Hi-Z, promienie
     wychodzące poza ekran lub zasłonięte dokańczane w wokselach; akumulacja w czasie (sondy / radiance cache)
     i odszumianie. Ciemne wnętrze lasu, światło odbite pod koronami, pochmurny dzień bez płaskości. Zastępuje
     SSAO (zostaje dla Niskiej) i część IBL.
   - [ ] 1.14 **Teren w potoku klastrów** – teren jako geometria wirtualna (kafle z mapy wysokości, drobna rzeźba
     blisko kamery przez tesselację/dyspersję w klastrach), kamienie i skały rozrzucane jak drzewa (z kolizją).
   - [ ] 1.15 **Łąka i las dalej** – kwiaty i odmiany trawy (kępy, kłosy, plamy), podszyt na skraju lasu, opadłe
     liście i gałęzie, zachmurzenie całkowite (stratus); trawa pisze do visibility buffera (ten sam `shade()`).
   - [ ] 1.16 **Cienie lamp** – strony VSM także dla reflektorów i lamp punktowych (budżet wg odległości).
   - [ ] 1.17 **Mgła wolumetryczna** – mgła i promienie słońca (god rays) przez froxele, cień z VSM, lampy w mgle.
   - [ ] 1.18 **Chmury taniej i ostrzej** – raymarching w niższej rozdzielczości z akumulacją w czasie.
   - [ ] 1.19 **Woda dalej** – widok spod wody, fale słabnące na płyciźnie, ocean FFT (widmo fal na GPU,
     łamiące się fale), bryzgi i piana z cząsteczek.
2. **Edytor: wygoda** – zaznaczanie wielu obiektów (Ctrl/ramka), kopiuj/wklej, natywne okna plików, ikony;
   Widok → Wizualizacja (klastry, trójkąty, poziomy LOD, overdraw, strony cieni, woksele GI) jak w Roblox/Unreal.
3. **Assety** – import modeli glTF prosto do zasobów klastrowych (budowa hierarchii i wokseli w tle, cache),
   menedżer zasobów, miniatury w panelu Wstaw, sadzenie i malowanie roślinności (własne gatunki z modeli).
4. **Rozgrywka** – zdrowie i odrodzenie gracza, UI gry z Lua (napisy, przyciski), dźwięki; fizyka: spawy/zawiasy,
   materiały fizyczne, czujniki (strefy), łączenie Partów w jedno ciało.
5. **Świat** – edycja terenu (pędzle) zapisywana per chunk, streaming obiektów razem z chunkami, strumieniowanie
   stron geometrii klastrowej z dysku (tylko poziomy potrzebne na ekranie).
6. Audio, sieć (multiplayer) – później.
