# Architektura kaputengin

## Warstwy

```
 samples/openworld      editor/ (Kaput Studio)        <- aplikacje (dziedziczą po kaput::Application)
          \                 /
           kaput  (platform, render, camera, ui, Engine)   <- okno, Vulkan, ImGui, pętla główna
              |
           kaput_core (core, math, geometry, world, scene, scripting, physics, shader)  <- czysta logika, bez GPU, testowana
              |
  glm · EnTT · nlohmann_json · Lua 5.4 · Jolt Physics · meshoptimizer · (GLFW · volk · VMA · Vulkan-Headers · Dear ImGui · ImGuizmo dla kaput)
```

Reguła zależności: **kaput_core nigdy nie dołącza nagłówków grafiki ani okna.** Dzięki temu scena, teren, picking
i zapis plików są testowane w `tests/` bez GPU (również w CI).

## Pętla główna (`Engine::run`)

```
pollEvents -> Input::update
ImGuiLayer::beginFrame                (jeśli enableImGui)
Application::onUpdate(dt)             logika gry
Application::onGui()                  UI (Dear ImGui)
Renderer::beginFrame                  czeka na wolną klatkę, swapchain, zaczyna dynamic rendering
Application::onRender(frame)          nagrywanie komend do frame.cmd
ImGuiLayer::render(frame.cmd)         UI na wierzchu sceny, w tym samym przebiegu
Renderer::endFrame                    submit + present
```

`dt` jest ograniczone do 0.25 s (po przeciąganiu okna nic nie „przeskakuje”). Zminimalizowane okno czeka na zdarzenia
(`waitEvents`), zamiast męczyć CPU/GPU.

## Renderer (Vulkan 1.3)

- **Bez render passów**: dynamic rendering + synchronization2. Funkcje Vulkan ładowane przez **volk**, pamięć przez **VMA**.
- **2 klatki w locie** (`kFramesInFlight`): każda ma własną pulę komend, semafory, fence i bufor uniformów.
- **Reverse-Z**: głębia D32 czyszczona do 0, test `GREATER_OR_EQUAL`, projekcja z zamienionym near/far.
  Precyzja głębi jest równa na całym zakresie widzenia (50 km).
- **Ujemna wysokość viewportu**: oś Y w górę jak w OpenGL, macierze GLM bez dodatkowego odwracania
  (`GLM_FORCE_DEPTH_ZERO_TO_ONE`).
- **Uniformy klatki** (`FrameUniforms`, set 0 / binding 0): `viewProj`, pozycja kamery, kierunek słońca + ambient,
  kolor nieba + gęstość mgły, czas, floating origin, macierze i granice kaskad cieni, rozmiar obrazu sceny, siatka
  klastrów świateł. Set 0 / binding 1: mapa cieni (`sampler2DArrayShadow`: pula stron albo kaskady), binding 10: tablica stron cieni, binding 2–4: światła (zob. niżej). Wspólny kod (oświetlenie PBR `shade`, cienie `shadowFactor`, niebo `skyColor`, mgła):
  `engine/shaders/common/frame.glsl`.
- **Push constants** dla danych per obiekt: chunk terenu (48 B: offset, współrzędne tekstur, warstwy),
  macierz modelu + kolor Partu (80 B; w przebiegu cieni `color.x` = kaskada).
- **Przebiegi klatki**: `beginFrame` → [`beginShadowPages` – strony wirtualnej mapy cieni, albo `beginShadowPass(k)` … `endShadowPass` dla 4 kaskad] → `beginMainPass`
  (scena do obrazu **HDR** `kSceneColorFormat` = RGBA16F w rozdzielczości `sceneExtent` = okno × `renderScale`;
  przy MSAA obraz wielopróbkowy rozwiązywany do HDR; w środku `beginTransparentPass`: kopia sceny, piramida Hi-Z
  i drugi przebieg odrzucania zasłoniętych, SSAO) →
  `beginOverlayPass` (najpierw przebieg ruchu, TAA – przy `renderScale` < 1 z upscalingiem do rozdzielczości
  okna – i postprocess, potem przebieg
  swapchaina: kompozycja + UI, bez głębi i MSAA) → `endFrame`. Pominięty krok wykona się sam.
- **Oświetlenie z otoczenia (IBL)** (`render/SkyProbe`, `env_capture.comp`, `env_filter.comp`): przed pierwszym
  przebiegiem klatki (`Renderer::updateEnvironment`) compute rysuje niebo z chmurami (bez tarczy słońca – słońce liczy
  BRDF) i ziemię poniżej horyzontu, widziane z kamery, do cubemapy 256 px – jedną ścianę na klatkę, w 7. klatce mipy
  (blit) i filtrowanie: odbicia GGX (6 mipów, mip = chropowatość × 5, próbkowanie ważnościowe z mipów nieba) i światło
  rozproszone (16 px, ważone cosinusem). Pierwsza klatka / włączenie: wszystko naraz. Obrazy zawsze w `GENERAL`.
  Set 0 / binding 7–8, `FrameUniforms::envParams` (uzupełnia `Renderer`). `shade()`: światło rozproszone z
  `kaputEnvDiffuse` skalowane tak, by „Światło otoczenia” sceny dalej ustalało jasność cieni, odbicia
  `kaputEnvironment(R, roughness)` × przybliżenie split-sum (Karis); woda odbija niebo z chmurami wolumetrycznymi.
  Bez IBL (`GraphicsSettings::environmentLighting`, wyłączone na Niskiej) – dawne przybliżenie z gradientu nieba.
- **Trawa** (`TerrainRenderer::prepareGrass` / `renderGrass`, `grass_cull.comp`, `grass.vert/frag`, wspólny kod
  terenu w `shaders/common/terrain.glsl`): kafelki 16 × 16 m w zasięgu `GraphicsSettings::grassDistance` (CPU
  odrzuca kafelki poza kadrem i poza zakresem wysokości łąki – min/max wysokości kafelków liczone przy wczytaniu
  chunka). Przed cieniami compute sprawdza każde możliwe źdźbło gęstej siatki (`grassDensity` na m², losowe
  przesunięcie stałe w świecie): wysokość i normalna gruntu czytane wprost z bufora wierzchołków chunka przez
  **buffer device address** (te same trójkąty co siatka terenu), maska łąki jak warstwy terenu, zasięg wg „rangi”
  (co 4. źdźbło do końca zasięgu, co 2. znika w losowej odległości 40–62%, reszta 18–36% – gęstość spada stopniowo,
  bez pierścieni; ocalałe źdźbła poszerzają się o tyle, o ile ubyło sąsiadów), widoczność w kadrze;
  przechodzące trafiają do bufora źdźbeł w jednym z 3 poziomów (3/2/1 segment) z licznikiem w `VkDrawIndirectCommand`.
  W przebiegu sceny trzy `vkCmdDrawIndirect` (instancja = źdźbło).
  Wygląd wg „Procedural Grass in Ghost of Tsushima” (GDC 2022), wspólny kod w `shaders/common/grass.glsl`:
  - **źdźbło = krzywa Béziera 3. stopnia** (nasada, punkt nad nasadą, punkt łuku `bend`, czubek z wysokości
    i pochylenia `tilt` w kierunku `facing`); wierzchołki gęściej ku czubkowi, szerokość zwęża się do zera,
    normalne odchylone na boki (zaokrąglenie), źdźbło widziane z boku poszerzane w poprzek widoku;
  - **kępy** (`grass_cull.comp`): Voronoi z 9 przesuniętych punktów (komórka ~1,5 m) – wspólna wysokość, kierunek
    i odcień kępy, źdźbła lekko ściągane do środka i skierowane od niego (kępa „rozkłada się”);
  - **wiatr** (`TerrainSettings::wind`): duże, wolne powiewy przesuwane z wiatrem (`meadowGust` – fale na łące)
    pochylają i wyginają źdźbła, do tego kołysanie sinusem z fazą z losowej źdźbła, wolniejsze dla wyższych
    i o ograniczonym wychyleniu (wysoka trawa w silnym wietrze faluje, nie drga); to samo dla t i t − dt
    w wektorach ruchu;
  - **poziomy szczegółowości bez skoków**: 3/2/1 segment (granice 18 i 40 m), w ostatnich 35% poziomu
    wierzchołki przechodzą na łamaną następnego poziomu (geomorfing w `grassVertex`);
  - **cieniowanie** (`grass.frag`): ciemna nasada → jasny, cieplejszy czubek, żyłka wzdłuż środka (połysk),
    przesłanianie u nasady, prześwit pod słońce rosnący ku czubkowi; w oddali normalne idą ku normalnej gruntu,
    a połysk maleje (bez migotania); teren pod trawą przyciemniony (`terrainGrassShade`, ten sam cel zanikania),
    więc koniec zasięgu nie tworzy granicy;
  - **łąka w oddali** (`meadowLook` w `common/terrain.glsl`, jak dalekie LOD w Ghost): teren z maską trawy dostaje
    łaty odcienia (`meadowTone` – te same, co kępy źdźbeł), jaśniejsze fale powiewów i cieplejsze czubki pod
    kątem patrzenia – także poza zasięgiem źdźbeł i na presecie bez trawy (wyłącza je tylko Terrain → Trawa);
  - **uginanie przez Party** (także postać gracza w trybie Graj – jest złożona z Partów): `SceneRenderer` przekazuje do 64 najbliższych prostopadłościanów Partów
    (`MeshRenderer::nearbyBounds`); pod Partem leżącym na ziemi źdźbeł nie ma (obrys z zaokrąglonymi rogami),
    pod wyższym są przycięte, w pasie 0,6 m – rozchylone na zewnątrz i pochylone (bez wiatru);
  - **cienie trawy** (`GraphicsSettings::grassShadows`, od Wysokiej): `renderGrassShadow` rysuje 2 bliższe LOD
    do kaskad 0–1 (`grass_shadow.vert`, ten sam kształt co w przebiegu sceny) – łąka cieniuje samą siebie.
    Z odległością cień maleje razem ze źdźbłem (`grassShadowReach`), a `grass.frag` przechodzi na cień
    przybliżony wysokością na źdźble (nasada w cieniu) – ten sam, którego używa preset bez cieni trawy.
  Bufory: `Renderer::createDeviceBuffer`, adresy przez `Renderer::bufferAddress` (urządzenie ma włączone
  `bufferDeviceAddress`). Dalej: składanie krótkich źdźbeł w dwa, kwiaty i odmiany, kępy na plaży, ślady
  zgniecionej trawy zostające po przejściu (bufor w czasie).
- **Zasoby klastrowe** (`geometry/ClusterMesh`, ROADMAP 1.7 – wirtualna geometria): `buildClusterMesh` dzieli
  siatkę na klastry ≤ 128 trójkątów i buduje DAG uproszczeń (meshoptimizer `clusterlod`: grupy sąsiednich klastrów
  upraszczane razem z zablokowanymi granicami, błąd skumulowany) oraz BVH grup (drzewo na poziom). Klaster zna sferę
  do odrzucania, stożek normalnych, sferę i błąd swój (`lodSphere`) i rodzica (`parentSphere`); rysowany, gdy
  `clusterProjectedError(parent) > próg >= clusterProjectedError(lod)` – cięcie spójne bez dziur. `selectClusters`
  = referencja CPU wyboru na GPU (przejście BVH). Struktury w układzie std430 (bufory GPU 1:1), zapis binarny
  `saveClusterMesh`/`loadClusterMesh` (cache, wersja formatu; opcjonalne `extra` – dane wierzchołka, np. wiatr
  drzew). Czyste obliczenia – budowa w wątkach `JobSystem`.
- **Rysowanie klastrów** (`render/ClusterRenderer`, `cluster_cull.comp`, `cluster.vert/frag`, `common/cluster.glsl`;
  `SceneRenderer::clusters()`): zasoby w jednej puli GPU (indeksy przesunięte na globalne przy budowie puli – shader
  nie zna zasobu klastra), instancje (pozycja względem floating origin, kwaternion, skala, parametry materiału)
  w buforze per klatka w locie. Wybór w compute przed przebiegami: etap 0 – instancje (sfera w kadrze lub
  kaskadach) → korzenie BVH grup każdego poziomu; potem **jeden dispatch na poziom drzewa** (kolejki ping-pong,
  liczba grup `atomicMax` w nagłówku, dispatch pośredni) – bez trwałych wątków, więc bez założeń o postępie wątków
  na GPU. Węzeł: błąd rzutowany (kamera w układzie siatki) ≤ próg → poddrzewo pominięte; liść-grupa → klastry,
  których własny błąd ≤ próg (to samo cięcie co `geometry::selectClusters`). Klaster: kadr, stożek normalnych
  (zasoby jednostronne), Hi-Z z piramidą poprzedniej klatki → lista kadru albo zasłoniętych (drugi przebieg
  w `Renderer::setOcclusionPass`, razem z drzewami); kaskady cieni → osobna lista na kaskadę. Rysowanie: jedno
  `vkCmdDrawIndirect` na listę, instancja = klaster, 128 × 3 wierzchołki (nadmiar zdegenerowany), bez bufora
  indeksów. Próg: `GraphicsSettings::clusterError` (px). Materiał na razie: drzewa (`tree.glsl`) albo matowy;
  podgląd klastrów / poziomów (`setDebugView`). Pomiary: `PERFORMANCE.md`.
- **Bufor widoczności klastrów** (1.7c, `ClusterRenderer::rasterize` po `prepare`, `GpuPhase::ClusterRaster`):
  bufor `uint64` na piksel obrazu sceny (`cluster_vis.frag`: przebieg bez załączników, `atomicMax(głębia << 32 |
  ((wpis listy + 1) << 7 | trójkąt))`, bez alpha testu), `cluster_classify.comp` – kafle 16 × 16 z pikselem klastra
  → polecenie pośrednie; w przebiegu głównym `cluster_resolve` rysuje te kafle: piksel → trójkąt, barycentryczne
  z promienia kamery (`invViewProj` z jitterem – jak rasteryzacja), materiał (`common/cluster_shade.glsl`, wspólny
  z rysowaniem bezpośrednim), `gl_FragDepth` z bufora. Wymaga `vk::Context::int64Atomics()`
  (`shaderBufferInt64Atomics`); `GraphicsSettings::visibilityBuffer`. Cienie i drugi przebieg Hi-Z – rysowanie
  bezpośrednie.
- **Party w klastrach** (1.8a): `MeshRenderer::setClusterRenderer` dodaje prymitywy jako zasoby klastrowe.
  W `prepare` Part z domyślnym wyglądem (bez materiału), nieruchomy od poprzedniej klatki i z macierzą bez
  odbicia/ścinania dostaje slot `ClusterRenderer::createInstance` (pozycja, obrót, skala w osiach, kolor,
  `drawDistance`, odrzucanie małych); niezmieniony Part (pamięć `PartCache` po indeksie encji: Transform, wygląd)
  nie dotyka slotu, a `ClusterRenderer` przepisuje na GPU tylko zmienione sloty (całość po przesunięciu floating
  origin). Ruch, materiał, tryb siatki albo niegotowa pula → slot zwolniony, Part rysowany klasycznie (wektory
  ruchu, pipeline materiału, obrys zaznaczenia zawsze klasycznie). W `cluster_cull.comp` etap instancji odrzuca
  ukryte sloty, za dalekie (`params.w`) i za małe (`raster.z`, flaga instancji); skala niejednorodna: błąd LOD
  × (max/min skali), stożek normalnych tylko przy jednorodnej, normalne `clusterNormalToWorld`.
- **Materiały użytkownika w klastrach** (1.8b): materiał z gotowym wariantem klastrowym (`CompiledSurface::
  clusterFragment` – bez `vertex()`), nieprzezroczysty, dostaje numer przebiegu 1..63 (`GpuMaterial::clusterSlot`,
  bity 24–29 `info.x` instancji, `clusterMaterial`); Party z nim idą klastrami (wartości per Part – od 1.8d, niżej).
  `cluster_classify` zapisuje maskę materiałów kafla (`clusterTileMasks`, za listą kafli), domyślne cieniowanie
  (`cluster_resolve.frag`) pomija piksele z materiałem, a `MeshRenderer::renderOpaque` dla każdego materiału wiąże
  jego pipeline (`cluster_resolve.vert` + wygenerowany fragment, układ `m_layout` z push constants 96 B =
  `ResolvePush`) i set 1, potem `ClusterRenderer::drawMaterialPass` – kafle bez bitu materiału zapadają się
  w wierzchołkach. Fragment odtwarza piksel jak domyślne cieniowanie (`common/cluster_pixel.glsl`, osadzone
  w silniku przez `kaput_embed_text` razem z `cluster.glsl`/`cluster_resolve.glsl` – bez `#include`). Instancje
  z materiałem nie trafiają do 2. przebiegu Hi-Z (rysuje on bezpośrednio wbudowanym materiałem). Przy podglądach
  (`setDebugView` ≠ 0) i bez bufora widoczności wszystko cieniuje `render()`.
- **Ruchome Party w klastrach** (1.8c): `ClusterInstance::moving` + poprzednia pozycja/obrót (z instancji
  wysłanej w poprzedniej klatce); na GPU bit 23 `info.x` (`clusterMoving`) i bufor `ClusterPrevInstances` za
  instancjami (32 B na slot). `cluster_classify` ustawia bit 31 maski kafla, przebieg ruchu (`Renderer::
  setVelocityPass`) rysuje `cluster_resolve.vert` + `cluster_velocity.frag` tylko po tych kaflach: piksel
  z bufora widoczności, ten sam punkt siatki w poprzedniej transformacji i `prevViewProj`. Ruchome instancje nie
  są odrzucane przez Hi-Z w 1. przebiegu (2. rysuje bezpośrednio, bez wektorów ruchu). Bez bufora widoczności
  (`ClusterRenderer::velocityCapable`) ruchome Party idą klasycznie. Skala w poprzedniej klatce = bieżąca.
- **Dziennik zmian sceny** (1.8c): `Scene::touch` zapisuje encje przy `Entity::get<T>()` bez const dla
  Transform/Part/Hierarchy, `transform()`, `setWorldMatrix`, `setParent` oraz z sygnałów EnTT (`on_construct`/
  `on_update`/`on_destroy` Partu, `on_update` Transform); `clear()` i przepełnienie (brak odbiorcy) = `all`.
  Jedyny odbiorca to `MeshRenderer::prepare` (`takeChanges`): przelicza encje z dziennika i ich poddrzewa, Party
  ruchome w klastrach z poprzedniej klatki (zdjęcie flagi ruchu) i zmianę zaznaczenia; wszystko przy nowej scenie
  albo zmianie stanu potoku (klucz: ścieżka klastrów, bufor widoczności, tryb siatki, gotowość materiałów).
  Klasyczne Party są na liście `m_classic` (kadr, odległość, cienie co klatkę), Party w klastrach mają zwartą
  listę AABB (`nearbyBounds`). Sprawdzanie kroczące porównuje co klatkę ~1/64 pamięci Partów ze sceną; zapis
  z pominięciem dziennika (np. `registry().get<PartComponent>(h)` bez `touch`) liczy się w
  `MeshRenderStats::untrackedChanges` i jest naprawiany z opóźnieniem.
- **Wartości parametrów per Part w klastrach** (1.8d): dodatkowe dane instancji (`ClusterInstanceExtra`, 48 B
  za instancjami: poprzednia pozycja/obrót/skala, w `prevPosition.w` numer bloku parametrów). Part z własnymi
  wartościami dostaje slot bloku (`MeshRenderer::setParamSlot`, `ClusterRenderer::kParamBlockSize` = 256 B –
  większe bloki materiału: klasycznie); bloki są w buforze na klatkę w locie, przepisywane tylko dla
  przeliczonych Partów, wszystkie po zmianie wartości materiałów. W wariancie klastrowym shadera parametry są
  zmiennymi globalnymi ładowanymi w `main()` z `KaputParamBlock` (adres `ResolvePush::paramBlocks`, push 112 B)
  albo z UBO materiału (`KaputParams`, ten sam układ std140).
  `GraphicsSettings::partClusters`.
- **Narzędzia wirtualnej geometrii** (1.7e): `ClusterRenderer::setDebugView` – 0 materiał, 1 klastry, 2 poziomy
  hierarchii, 3 raster sprzętowy/programowy, 4 trójkąty, 5 overdraw (liczniki `uint` na piksel zaraz za buforem
  widoczności, zerowane i zwiększane tylko w tym trybie: `cluster_vis.frag` i `cluster_raster.comp`, mapa ciepła
  w `cluster_resolve`; tryby 3–5 kolorują piksel w `clusterInfo` / resolve). `render/ClusterTestForest` – las testowy
  (drzewa geometryczne `TreeGeometry` → `ClusterMesh`, budowane w wątkach; instancje stawiane, gdy teren się wczyta;
  po utracie urządzenia `onRendererRecreated` buduje go od nowa), używany przez edytor (Widok → Wirtualna
  geometria) i openworld.
- **Drzewa geometryczne** (1.9a, `geometry/TreeGeometry`): gatunek (`TreeType`) × odmiana → `TreeMesh` z korą
  (rurki), liśćmi (`TreeSurface::LeafGeometry`) i igłami (`NeedleGeometry`) z trójkątów – bez alpha testu
  (karty 1–2 usunięte w 1.9c), kolory gatunków w `treeAlbedoGeometric`
  (numer gatunku w shaderze = `kTreeTypeShaderBase` + `TreeType`). Kolejność wierzchołków zgodna z normalnymi (jak
  Party; test `trees`): shadery klastrów odwracają normalną tyłu trójkąta (`gl_FrontFacing`, `cluster_pixel.glsl`) –
  poza liśćmi (`extra.w` ≥ 1), których normalna jest wygładzona na zewnątrz korony (bryła). Cień powierzchni drzew
  (`treeShadow` w `cluster_shade.glsl`) próbkowany o `FrameUniforms::foliageParams.x` =
  `clusterShadowError × foliageShadowError` tekseli bliżej słońca (`kaputSunShadowOffset`) – drzewo w mapie cieni
  jest zgrubniejsze niż w kadrze i bez tego zacieniałoby samo siebie. Liście w hierarchii klastrów:
  `ClusterBuildOptions::foliage` (flaga wierzchołka) – spójne składowe = elementy; każdy element ma rangę z haszu
  (P(ranga ≥ k) = 2⁻ᵏ) i kopie powiększone √2ᵏ dopisane do wierzchołków; przy upraszczaniu grupy poziom k → k+1
  zostają elementy z rangą > k (kopie poziomu k+1), błąd = rozmiar powiększonego elementu × `foliageErrorScale`
  (0,3; większy = drobniejsze cięcie). Kora upraszcza się zwykle. Hak `custom_simplify` dokłada do
  `clusterlod.h` łatka `cmake/PatchClusterLod.cmake` (kopia w katalogu budowania, upstream bez zmian).
- **Raster programowy klastrów** (1.7d, `cluster_raster.comp`): w `cluster_cull.comp` klaster kadru, którego
  sfera ma na ekranie promień < `ClusterRenderer::softwareRasterPixels()` (32 px, z rozciągnięciem perspektywy przy brzegach ekranu – trójkąt mieści się w `kMaxSpan`) i leży cała przed bliską
  płaszczyzną, trafia do drugiej połowy listy kadru (`kClusterSoftwareCommand` = dispatch pośredni w wierszach po 512 grup, licznik w `w` – bez limitu 65 535; pierwsza
  połowa – raster sprzętowy). W `rasterize` po przebiegu sprzętowym: grupa 128 wątków na klaster, wierzchołki
  → pamięć wspólna, wątek = trójkąt (prostokąt obejmujący, środki pikseli, krawędzie włącznie, dwustronnie),
  `atomicMax` do bufora widoczności z tym samym id (numer wpisu na liście kadru)
  – cieniowanie i kafle bez zmian. `GraphicsSettings::softwareRaster`; tylko z buforem widoczności.
- **Cienie klastrów**: każda kaskada ma własne cięcie hierarchii (`cluster_cull.comp: shadowAccept` – błąd
  akceptowany, gdy wystarcza kamerze albo jest mniejszy niż `GraphicsSettings::clusterShadowError` tekseli tej
  kaskady; oba testy monotoniczne w DAG, więc cięcie jest poprawne i nigdy drobniejsze niż w obrazie). Lista kaskady
  ma dwie połowy: najpierw klastry od strony słońca (względem środka zasobu), potem reszta – drugie polecenie
  pośrednie z `firstInstance` = połowa pojemności; pełna połowa → klaster idzie do drugiej połowy tej kaskady.
  Pipeline cieni bez shadera fragmentów (sama głębia, od 1.9c). **Pojemności list** (`ClusterRenderer.h`:
  kolejka węzłów 2¹⁸ na etap, kadr 2¹⁹ – połowa sprzętowo, połowa programowo, kaskada 2¹⁸, zasłonięte 2¹⁸; ~22 MB)
  mają zapas na gęsty las (gęstość 2, Epicka: ~170 tys. klastrów kadru). Przepełnienie gubi klastry w kolejności
  wątków, czyli co klatkę inne – miganie; bity przepełnienia (`ClusterState::generatedInfo.z`,
  `ClusterRenderStats::overflow`, też instancje generatora) pokazują statystyki widoku i log `openworld --bench`.
  Zasoby z liśćmi (`addMesh(..., foliage)`, `ClusterAsset::flags & 2`):
  próg w tekselach × `GraphicsSettings::foliageShadowError` (push `raster.w`; presety 6/4/3/3) oraz pomijanie
  dalszych kaskad – gdy odcinek od klastra wzdłuż −słońca na `kFoliageShadowReach` (40 m w pionie) leży cały bliżej
  kamery niż granica kaskady k−1, piksele z tym cieniem próbkują kaskady ≤ k−1 (wybór po odległości
  w `kaputSunShadow`), więc kaskady ≥ k go nie dostają. Zastrzeżenie: cień drzewa na urwisku dłuższy niż 40 m
  w pionie może zniknąć w dalszej kaskadzie.
  **Odrzucanie rzucających cień** (1.11b, `shaders/common/shadow_cull.glsl: shadowReceiverMask` =
  `math/ShadowCascades.cpp`, zmieniaj oba; test `graphics`): mapa kaskady obejmuje kulę wokół kawałka widoku, czyli
  dużo więcej niż kadr. Obiekt trafia do kaskady tylko, gdy jego cień (odcinek od obiektu wzdłuż −słońca) może przeciąć
  bryłę kamery i leży nie dalej niż granica kaskady. Test zachowawczy, z danych tej klatki (bez historii), wspólny
  dla komórek lasu, drzew, instancji, węzłów i klastrów.
- **Drzewa i krzewy** (`render/TreeRenderer`, `geometry/TreeGeometry`, `world/Vegetation`, `tree_cull.comp`,
  materiał `shaders/common/tree.glsl`, wiatr `shaders/common/cluster_wind.glsl`) – od 1.9c wyłącznie jako
  wirtualna geometria (bez impostorów, siatek LOD i kart liści z alpha testem):
  - **siatki** (`geometry::buildTreeClusterMesh(type, variant)`, CPU, testowane): 8 gatunków (`TreeType`: dąb,
    buk, brzoza, sosna, świerk, krzew, młode, martwe) × 4 odmiany; pień i gałęzie to rurki, liście i igły
    z trójkątów (`TreeSurface` 3–4). W wierzchołku (`TreeVertex::wind` → `ClusterVertex::c`) dane wiatru:
    x = wychylenie pnia w metrach (h² × wysokość drzewa), y = gałęzi, z = faza, w = rodzaj powierzchni + AO.
    Hierarchia uproszczeń z liśćmi jako elementami (`ClusterBuildOptions::foliage`);
  - **rozmieszczenie** – bez danych instancji z CPU. Reguły w `world::placeTree` (C++, testowane, używa fizyka)
    i ich kopia `shaders/common/forest.glsl: forestPlace` (GPU) – zmiana jednego = zmiana drugiego. Kandydaci
    co 4 m (`kTreeSpacing`, do ~625 na ha) z losowym przesunięciem; los z hasha (pcg) ziarna terenu
    (`forestSeed`) i globalnych współrzędnych kandydata. Czy drzewo rośnie, decyduje **siatka lasu** chunka
    (`world::forestGrid`, co 32 m, z generatora terenu – niezależna od LOD; liczona w wątkach `WorldStreamer` przy
    `StreamingSettings::forestGrid`, `ChunkMeshData::forest`): las/polany (szum 650 m + 160 m), plamy iglastych,
    wysokość i nachylenie (bez plaży, stromych stoków i śniegu), gatunek wg wysokości. Z siatki terenu chunka
    (`sampleChunkMesh`, ta sama triangulacja) bierze się tylko wysokość nasady – drzewa stoją na tym, co widać.
    Każdy kandydat ma `presence`; rośnie, gdy `presence < terrain.forestDensity` (zmiana gęstości bez ponownego
    generowania). Różnice zaokrągleń float CPU/GPU mogą rzadko rozstrzygnąć próg inaczej (drzewo bez pnia
    w fizyce lub odwrotnie);
  - **wybór na GPU** – `tree_cull.comp` w dwóch etapach. TreeRenderer ma per chunk tylko mały bufor: siatkę lasu
    i zakres wysokości gruntu w **komórkach 32 × 32 m** (`forestCellHeights`), plus adres wierzchołków terenu
    (`TerrainRenderer::chunkVertices`). Co klatkę lista chunków w zasięgu (`GraphicsSettings::treeDistance`) →
    etap 0 (`TreeRenderer::prepare`, przed `ClusterRenderer::prepare`): wątek na komórkę – obrys (grunt +
    najwyższe drzewo, najszersza korona) sprawdzany z odległością, kadrem i kaskadami cieni; komórki idą na listę
    (nagłówek = `VkDispatchIndirectCommand`) → etap 3 (`generateClusterInstances` – generator
    `ClusterRenderer::setInstanceGenerator`, w jego `prepare`; dispatch pośredni, grupa 64 wątków = komórka
    8 × 8 kandydatów): drzewo z ziarna (`geoKind` = `TreeType` × 4 + odmiana, dwa ostatnie losowania
    `placeTree`/`forestPlace`), gęstość, zasięg (krzew ×0,25, młode ×0,5), kadr lub kaskady cieni →
    `ClusterInstance` (z flagą wiatru) + `Extra` w buforze instancji klastrów za instancjami CPU (grupa rezerwuje
    miejsce jednym `atomicAdd`, licznik i liczba grup w `ClusterState::generated`, pojemność
    `kClusterInstanceCapacity` = 131 072). Dalej wszystko jak dla innych instancji klastrowych: etap 0
    `cluster_cull.comp` (dispatch pośredni z nagłówka), cięcie hierarchii, Hi-Z w dwóch przebiegach na klastrach,
    cienie z tej samej hierarchii (`foliageShadowError`). `SceneRenderer::updateClusterForest` buduje 32 siatki
    w `JobSystem` i dodaje je do `ClusterRenderer` (`addMesh(..., false, true)` – zasoby z liśćmi); do tego czasu
    drzew nie ma. Statystyki (komórki, drzewa w komórkach, instancje) z GPU z opóźnieniem klatek w locie;
  - **wiatr** (1.9c, `common/cluster_wind.glsl: clusterWindOffset`): instancje z bitem `kClusterInstanceWind`
    (drzewa lasu, las testowy; `ClusterInstance::wind`) przesuwają wierzchołki w `cluster.vert`, rastrze
    programowym i odtworzeniu piksela (`cluster_pixel.glsl` – trójkąt liczony tak samo, więc bufor widoczności
    i cieniowanie się zgadzają). Pień ugina się z wiatrem i kołysze, gałęzie drgają z własną fazą, liście
    trzepoczą; siła = `FrameUniforms::windParams.x` (`terrain.wind`, 0 bez terenu) × powiewy (szum wartości
    w świecie, fale idą przez las). Obrysy (instancja, węzły BVH, klastry, drugi przebieg Hi-Z) powiększone
    o maksymalne wychylenie (`clusterWindReach`). Wektory ruchu: `cluster_classify` oznacza kafle z drzewami na
    wietrze, `cluster_velocity.frag` liczy poprzednią pozycję trzech wierzchołków trójkąta w chwili
    `time − dt` i interpoluje barycentrycznie. Cienie bez shadera fragmentów (sama głębia);
  - **woksele dla daleka** (1.10a): `geometry/VoxelMesh` (`kaput_core`, test `voxels`) wypieka zasób klastrowy
    z geometrii oryginalnej (klastry `refined < 0`, dane drzew z `ClusterMesh::extra`) do 5 poziomów (64 woksele
    wzdłuż najdłuższej osi, potem 32…4): próbki powierzchni → pole, normalna, pokrycie w osiach, AO, rodzaj
    powierzchni; poziomy grubsze składają dzieci (krycie wzdłuż osi `1 − (1 − a)(1 − b)`, kolumny średnio).
    Woksel (32 bity, `encodeVoxel`): normalna oktaedrycznie (średnia liści + elipsoida korony z rozrzutu liści +
    gradient gęstości – korona ma bryłę i światło z góry), krycie, AO, powierzchnia (liście ×1,5 przy wyborze).
    Woksel zostaje z prawdopodobieństwem = krycie (skrót współrzędnych) jako pełna komórka – oczekiwane pokrycie
    jak w źródle, a marsz promienia czyta tylko maski. Układ: poziomy (`VoxelLevel`: narożnik, rozmiar woksela,
    siatka cegiełek, ciasne pudełko obecnych wokseli), siatka cegiełek (indeks albo pusto), cegiełki 4³ (maska
    64 bity, przesunięcie danych, pozycja), woksele. `addMesh(..., voxels)` (las świata i testowy – wypiekanie
    w tych samych zadaniach co siatka); `rebuildPool` skleja pule (`VoxelPool`: nagłówek z przesunięciami sekcji,
    `ClusterAsset::voxels` = pierwszy poziom | liczba << 24). Etap 0 `cluster_cull.comp` (`emitVoxels`): instancja
    w kadrze, bez materiału i ruchu, poziom ≥ `ClusterParams::voxelMinLevel` (2 – drzewo ≲ 16 wokseli na ekranie;
    bliżej tylko drzewa niezasłonięte, 1.10c niżej) z wokselem ≤ `voxelPixels` px, nie zasłonięta wg Hi-Z poprzedniej klatki → najgrubszy
    taki poziom, prostokąt ciasnego pudełka na ekranie (≤ 256 px) → wpisy po 32 piksele na liście wokseli (dwa
    elementy `items`, `ClusterState::voxelDispatch/voxelInfo/voxelPool`, dispatch 2D, grupa = 2 wpisy = 2 osnowy); korzenie BVH idą wtedy
    tylko do cieni (bit `kClusterNoView` – etap 1 pomija kadr). `cluster_voxel.comp` (w `rasterize` po rastrze
    programowym, `GpuPhase::ClusterVoxels`): wątek = piksel, promień z jitterem jak raster, wczesne odrzucenie
    wg głębi w buforze, `voxelMarch` (`common/cluster.glsl`: DDA po cegiełkach z pomijaniem pustych, w cegiełce
    po komórkach; referencja CPU `voxelRaycast`) → `atomicMax(głębia | bit 31 | wpis + 1)`. Odtworzenie piksela
    (`cluster_pixel.glsl: clusterResolveVoxel`, pula w `ResolvePush::voxels`) powtarza marsz → woksel; pozycja
    z głębi, `extra.w` = powierzchnia + AO jak wierzchołki drzew, `uv.x` = skrót woksela (kolor liścia),
    `ClusterPixel::voxel`. Klasyfikacja: bit materiału 0, bez wektorów ruchu (woksele bez wiatru – tylko ruch
    kamery); podgląd: pomarańczowe. Przełącznik `GraphicsSettings::farVoxels` + `voxelPixels` (Średnia–Epicka).
    **Bliższe woksele** (1.10c, `GraphicsSettings::nearVoxels`, Wysoka i Epicka): poziom 1 (`voxelNearLevel`, drzewo
    ≲ 32 px) tylko, gdy co najmniej `voxelNearVisible` (4) z 8 oktantów pudełka wokseli nie jest zasłonięte wg
    piramidy poprzedniej klatki (`voxelVisibleOctants`) i wychylenie na wietrze (`clusterWindReach`) jest mniejsze
    od progu – woksele stoją, więc krzewy zostają trójkątami, dopóki ich ruch widać. Zasłonięte drzewo taniej
    narysują trójkąty (Hi-Z odrzuca klaster po klastrze, promień szedłby przez cały prostokąt). To wybór postaci,
    nie odrzucanie: błąd testu niczego nie usuwa z kadru. Pełna lista wpisów (`kVoxelCapacity` 2^20) → trójkąty;
  - **daleki las bez instancji** (1.11, `GraphicsSettings::forestProxy` + `forestProxyPixels`; wymaga bufora widoczności
    i 64-bitowych atomików). Dane: chunk 256 m = 84 węzły na 3 poziomach (kolumny 2 / 4 / 8 m, 16 × 16 na węzeł 32 /
    64 / 128 m), kolumna = 32 bity (góra, grubość, normalna korony, gatunek, odcień, pień; `world/ForestProxy.h` =
    `common/cluster.glsl`), strony tylko dla węzłów z drzewami (`ChunkMeshData::forestCells`, liczone w zadaniu
    chunka): do ~87 KB, typowo ~50 KB na chunk. **Wypiekanie** (`forest_proxy_bake.comp`, `TreeRenderer::bakeProxies`,
    do 16 chunków na klatkę, tylko po zmianie siatki terenu, gęstości albo potrzebnego poziomu): kandydaci chunka
    i pasa sąsiadów (`forestPlace`, siatka lasu przedłużona poza brzeg tak samo na CPU) wpisują kolumny z mapy korony
    gatunku (`geometry/CanopyMap`, 32 × 32, z wokseli w zadaniach siatek); jeden losowy pionowy promień na kolumnę, więc
    udział pełnych kolumn = krycie korony. Stare kolumny zostają do wypieczenia nowych. **Wybór** (`tree_cull.comp`
    etap 4, reguła `common/forest_proxy.glsl` = `ForestProxy.h`, test `forestProxy`: każde miejsce rysują drzewa albo
    dokładnie jeden węzeł): kolumna ≤ progu, poza zasięgiem cieni drzew; za `treeDistance` zawsze proxy, do końca
    mgły. Etap 0 zostawia w zastąpionych komórkach tylko krzewy i młode drzewa (w proxy ich nie ma), a komórki tuż przy
    granicy rysują oba (korony nad granicą nie są ucięte). Węzły idą na listę wpisów wokseli (`items[2e].x` =
    `kForestProxyEntry | chunk << 7 | węzeł`): `cluster_voxel.comp` → `forestProxyMarch` (DDA 2D, bok korony porowaty –
    `kForestSideDensity`), odtworzenie w `cluster_pixel.glsl` powtarza marsz. **Przebieg 2**: węzły zasłonięte wg
    poprzedniej piramidy (albo bez miejsca na liście wpisów) → etap 5 z nową piramidą → `forest_proxy.vert/frag`
    (prostokąt i ten sam marsz). Promienie liczy `kaputViewRay` (punkt ~3 km, nie bliska płaszczyzna – ta daleko od
    początku układu gubiła precyzję o kilka pikseli). Bez wiatru i cieni;
  - **koszt**: `treeDistance` w presetach (Niska 500 m … Epicka 2,5 km); szczegółowość dobiera błąd klastrów
    (`clusterError`, `clusterShadowError`, `foliageShadowError`); nadmiar instancji ponad pojemność jest pomijany.
    Fizyka stawia pnie drzew geometrycznych (`geometry::treeTrunk` – promień i wysokość do pierwszych gałęzi bez
    budowania siatki).
- **Chmury wolumetryczne** (`frame.glsl`: `kaputClouds`, `cloudShadow`): warstwa 1500–3600 m n.p.m., gęstość
  z mapy „pogody” (szum 2D, próg wg `LightingSettings::cloudCover`) i szumu 3D (erozja), raymarching w `sky.frag`
  (`GraphicsSettings::cloudSteps`: 0 = płaska warstwa, 16/32/48; więcej kroków przy horyzoncie; puste niebo
  przeskakiwane – nachylenie szumu pogody jest ograniczone, więc zapas do progu mówi, ile kroków na pewno jest pustych), światło: słońce
  przez chmurę (Beer + powder, dwa płaty Henyeya-Greensteina) i otoczenie z nieba, perspektywa powietrzna. Szum
  okresowy w xz (1024 km), `FrameUniforms::cloudOrigin` = floating origin − wiatr modulo okres (precyzja float).
  Cienie chmur na ziemi (tani rzut 2D) są w `shadowFactor`, więc działają w terenie, Partach, wodzie i shaderach
  użytkownika; woda odbija płaską warstwę.
- **Kopia sceny dla przezroczystych** (`Renderer::beginTransparentPass`, wołane przez `SceneRenderer` po niebie):
  przerywa główny przebieg, kopiuje obraz HDR do tekstury z mipmapami (blit) i głębię do osobnego obrazu (bez MSAA:
  `vkCmdCopyImage`; z MSAA: pusty przebieg z rozwiązaniem głębi `SAMPLE_ZERO`), po czym wznawia rysowanie w tym
  samym celu (`LOAD`). Set 0 / binding 5 = kolor, 6 = głębia; w shaderach `sceneColor`, `sceneDepth`,
  `scenePosition`, `screenUv`, SSR `kaputScreenReflection` (z `FrameUniforms::invViewProj` i `sceneParams`). Woda
  i materiały przezroczyste dostają refrakcję, głębokość wody i odbicia; nieprzezroczyste widzą poprzednią klatkę.
- **Czasy GPU** (`render/GpuTimer`, `Renderer::gpuPhase`, `gpuTimings`): timestampy Vulkan przy zmianie etapu
  klatki (`GpuPhase`), czytane bez czekania po plocie klatki w locie; etapy przebiegów stawia `Renderer`,
  rodzaje obiektów `SceneRenderer`. Wyświetlane w statystykach widoku; pomiary i tryb `--bench`: `PERFORMANCE.md`.
- **Piramida Hi-Z** (`render/DepthPyramid`, `hiz.comp`; `GraphicsSettings::occlusionCulling`, włączone we wszystkich
  presetach): w `beginTransparentPass` zaraz po kopii głębi compute buduje mipy najdalszej głębi (reverse-Z:
  minimum) – mip 0 = pół rozdzielczości sceny, dalej po połowie do 1 × 1; przy nieparzystych rozmiarach teksel bierze
  wszystkie przykryte (do 3 × 3), więc piramida jest zachowawcza. Obraz R32F stale w `GENERAL`, set 0 / binding 9
  (`kaputHiZ`), widoczny w compute, wierzchołkach i fragmentach; po zmianie rozmiaru tworzony od nowa.
  `frame.glsl: kaputHiZOccluded(bmin, bmax, viewProj)` – rzut 8 narożników, obrys + pół teksela zapasu (jitter TAA),
  poziom, na którym obrys mieści się w 2 × 2 tekselach, zasłonięty, gdy najbliższy punkt jest dalej niż najdalsza
  głębia obrysu. Odrzucanie w dwóch przebiegach: przed renderowaniem z piramidą poprzedniej klatki
  (`Renderer::hizHistoryValid()` – zbudowana w poprzedniej klatce, ten sam rozmiar; porównanie z `prevViewProj`),
  kandydaci jeszcze raz w `Renderer::setOcclusionPass` (compute zaraz po zbudowaniu piramidy tej klatki) – nic nie
  znika przy odsłanianiu. Na razie drzewa; dalej klastry geometrii (ROADMAP 1.6) i SSGI.
- **SSAO i TAA** (`render/ScreenEffects`, pipeline'y: set 0 = dane klatki, set 1 = własne obrazy):
  - SSAO (`GraphicsSettings::ssao`, `ssaoSamples`): w `beginTransparentPass` po kopii głębi `ssao.frag` liczy
    przysłanianie z głębi nieprzezroczystych (normalne z sąsiednich głębi, próbki w półkuli po spirali, zanik
    60–160 m) do obrazu R8, `ssao_blur.frag` rozmywa 4×4 z wagą różnicy głębi, a po wznowieniu przebiegu sceny
    `ssao_apply.frag` mnoży obraz (mieszanie `multiplyBlend`, pipeline z MSAA sceny). Woda i przezroczyste – bez AO.
  - TAA (`GraphicsSettings::taa`): `beginFrame` wybiera przesunięcie subpikselowe (Halton 2,3, 8 klatek,
    `Renderer::taaJitter`), `SceneRenderer` dokleja je do `viewProj` i podaje `prevViewProj` (poprzednia macierz
    bez jittera, przeliczona o przesunięcie floating origin) oraz `taaParams`. W `beginOverlayPass` głębia jest
    kopiowana ponownie (z wodą), `taa.frag` przerzutowuje historię (najbliższa głębia 3×3, próbkowanie Catmull-Rom),
    przycina ją do wariancji sąsiedztwa w YCoCg (±1,25σ przy ruchu ≥ 4 px, do ±3σ i połowa wagi bieżącej klatki
    dla pikseli nieruchomych – subpikselowe gałązki raz trafiają w próbki 3×3, raz nie, a ciasne przycinanie
    dawało miganie) i miesza (10% bieżącej, więcej przy ruchu); wynik trafia do historii
    (ping-pong) i do wejścia postprocesu (`ScreenEffects::outputView`). Historia zerowana po włączeniu TAA i zmianie
    rozmiaru. Ruch liczony bez jittera (nieruchoma kamera = historia z tego samego piksela).
  - **Wektory ruchu**: ruch kamery wynika z głębi i `prevViewProj`; obiekty ruchome rysują w `beginOverlayPass`, po
    kopii końcowej głębi, **przebieg ruchu** (`Renderer::setVelocityPass` – funkcja zgłaszana co klatkę przez
    `SceneRenderer`) do obrazu RG16F (`ScreenEffects::kVelocityFormat`, rozdzielczość renderowania): UV w poprzedniej
    klatce − UV teraz, wyczyszczony do „brak” (100) – tam TAA bierze ruch kamery. Bez własnej głębi: `velocity.frag`
    odrzuca fragmenty za `kaputSceneDepth`. Rysują: `MeshRenderer::renderVelocity` (nieprzezroczyste Party, których
    macierz świata zmieniła się od poprzedniej klatki – mapa `entity → dmat4`, poprzednia macierz w bieżącej
    przestrzeni renderowania; push 128 B: model + poprzedni model) i `TerrainRenderer::renderGrassVelocity` (trawa
    przy wietrze > 0: to samo źdźbło w czasie `t` i `t − dt`, wspólny kod `common/grass.glsl`) oraz
    `TreeRenderer::renderVelocity` (siatki drzew na wietrze, tak samo). Wierzchołki
    przesuwane w shaderach materiałów nie mają wektorów ruchu (tylko macierz Partu).
  - **Upscaling TAA** (`renderScale` < 1 przy włączonym TAA, `Renderer::taaUpscaling`): historia i wynik TAA
    w rozdzielczości okna (`ScreenEffects` ma własny obraz wyniku, postprocess – bloom, ekspozycja – też w niej).
    Każda próbka bieżącej klatki ma pozycję z jitterem; piksel wyniku bierze próbki 3×3 z wagą
    `exp(−1.5·d²)` (d w pikselach wyniku), a waga bieżącej klatki rośnie z bliskością najbliższej próbki – kolejne
    klatki (Halton) wypełniają pełną rozdzielczość. Kompozycja lekko wyostrza (`(1 − renderScale)·0.8`, ograniczone
    do zakresu sąsiadów). Klatka bez TAA przy aktywnym upscalingu (np. siatka) – zwykłe rozciągnięcie (blit).
    Zmiana TAA/`renderScale` odtwarza cele klatki (jak MSAA).
- **HDR i postprocess** (`render/PostProcess`): shadery sceny piszą kolor przez `kaputOutput` (liniowy, może
  przekraczać 1). Potem: łańcuch bloom w dół (filtr 13 próbek, średnia Karisa na pierwszym kroku, do 8 mipów,
  B10G11R11), **automatyczna ekspozycja** (compute: średnia logarytmiczna jasności, płynna adaptacja, bufor 16 B),
  bloom w górę (filtr namiotowy, mieszanie addytywne), a w przebiegu swapchaina `composite.frag`: ekspozycja,
  temperatura barwowa, **ACES**, gamma, nasycenie, kontrast, winieta, dithering. Parametry ze sceny
  (`SceneSettings::post`, `PostProcessSettings`) przez `Renderer::setPostProcess`.
- **Światła punktowe i reflektory – clustered forward**: `SceneRenderer::gatherLights` odrzuca światła poza
  frustum, wybiera `maxLights` najbliższych, a `math/LightClusters` (w `kaput_core`, testowane) przypisuje je do
  siatki 16×9×24 klastrów (kafle ekranu × logarytmiczne plastry głębi). Set 0 / binding 2 = SSBO `GpuLight[]`
  (48 B, do 4096), binding 3 = klaster → (offset, liczba), binding 4 = lista indeksów. Bufory na klatkę w locie,
  zmapowane na stałe. W shaderze `kaputPointLights` czyta tylko lampy z klastra piksela (spadek jak w UE:
  `saturate(1 - (d/r)^4)^2 / (d^2 + 1)`, stożek reflektora przez `smoothstep`).
- **Skalowalność** (`render/GraphicsSettings.h`, bez Vulkan): presety Niska/Średnia/Wysoka/Epicka + Własna –
  MSAA, `renderScale`, rozmiar mapy cieni, mnożnik zasięgu cieni, bloom, limit świateł. To ustawienia sprzętu
  i gracza, nie sceny. `Engine::setGraphics` / `RendererDesc::graphics`, w edytorze Widok → Grafika; zmiana
  działa od następnej klatki (obrazy docelowe i mapa cieni są odtwarzane, renderery porównują
  `Renderer::sampleCount()` ze swoimi pipeline'ami i same je przebudowują, także pipeline'y materiałów).
  Nowa technika graficzna = nowe pole tutaj + wartości w presetach, żeby słabszy sprzęt mógł ją wyłączyć.
- **Upload przez staging**: `Renderer::createBuffer(…, data)` nagrywa kopię na początku następnej klatki.
- **Opóźnione niszczenie**: `destroyBuffer` / `deferDestroy` zwalniają zasób dopiero, gdy GPU skończy klatki,
  które mogły go używać. Nigdy nie niszcz zasobów GPU bezpośrednio.

Renderery wysokiego poziomu:

| Klasa | Rola |
|---|---|
| `TerrainRenderer` | bufory chunków, frustum culling, teren z warstwami tekstur (splatting), teren do mapy cieni, trawa (GPU-driven, niżej) |
| `TreeRenderer` | las: siatka lasu per chunk, wybór komórek na GPU, generator instancji klastrowych drzew (wirtualna geometria) |
| `MeshRenderer` | jedna siatka na prymityw (współdzielona), materiały (kompilacja w tle, pipeline'y, UBO parametrów); klatka: `prepare` → `renderShadow` → `renderOpaque` → `renderTransparent` (+ obrys zaznaczenia) |

**Odrzucanie (culling).** Frustum culling (`math/Frustum`): chunki terenu, kafelki i źdźbła trawy, Party, światła;
w cieniach – osobny frustum każdej kaskady (`ShadowCascades::casterFrustum`). Distance culling
(`math/DistanceCulling.h`, `MeshRenderer::prepare`): Part dalej niż jego `PartComponent::drawDistance` (0 = bez
limitu) albo na ekranie mniejszy niż `GraphicsSettings::minObjectSize` (średnica / wysokość ekranu; presety 0,6%
→ 0,15%) nie jest rysowany ani nie rzuca cienia i nie ugina trawy; zaznaczony w edytorze – zawsze widoczny.
Teren ma własny zasięg (`viewDistance` w chunkach), trawa – `grassDistance`, drzewa – `treeDistance` (kadr,
odległość i kaskady cieni sprawdza na GPU `tree_cull.comp`). Occlusion culling (piramida Hi-Z, dwa przebiegi,
`GraphicsSettings::occlusionCulling`): drzewa (zob. wyżej).
| `EnvironmentRenderer` | niebo (trójkąt na cały ekran na głębokości 0) i woda morska: pierścienie LOD (clipmapa, instancje) przypięte do siatki świata z płynnym przejściem między poziomami (nic nie przeskakuje przy ruchu kamery), 32 fale Gerstnera (`shaders/common/ocean.glsl`) – duże w wierzchołkach, wszystkie w pikselu (normalne, jakobian → białe grzywy, drobne fale przechodzą w szorstkość), stan morza `waterWaves`, refrakcja i pochłanianie światła wg głębokości (kopia sceny), piana przy brzegu i na grzbietach, odbicia SSR + niebo, odblaski słońca i lamp |
| `TextureCache` | obrazy z plików (wspólne dla materiałów i terenu), wczytywanie w tle, hot reload |
| `SceneRenderer` | spina wszystko: kaskady cieni, światła (klastry), przebiegi, teren + Party + niebo + woda, parametry postprocessu, floating origin; tego używają gra i edytor |
| `PostProcess` | (w `Renderer`) bloom, automatyczna ekspozycja, tonemapping ACES i korekcja barw z obrazu HDR do swapchaina |

Kolejność rysowania w głównym przebiegu: teren → nieprzezroczyste Party → niebo (tylko tam, gdzie głębia = 0) →
[kopia sceny, Hi-Z: `beginTransparentPass`] → drzewa odsłonięte w tej klatce (`renderOccluded`) → woda →
przezroczyste Party od najdalszych → obrys zaznaczenia.

Teren (`terrain.frag`): warstwy piasek/trawa/skała/śnieg mieszane z uwzględnieniem „wysokości” tekstur (nieregularne
granice), tekstury bez widocznego powtarzania (dwie próbki obrócone, mieszane szumem), zmienność koloru w dużej skali,
relief z jasności tekstur (bump mapping z pochodnych ekranowych), mokry piasek przy wodzie i kaustyki na dnie.
Wszystkie skale tekstur i szumu dzielą okres `kTilePeriod` (2952 m), żeby nie było szwów.

## Cienie: wirtualna mapa cieni (VSM)

Domyślna technika cieni słońca (`GraphicsSettings::virtualShadows`, `render/VirtualShadowMap`, `math/ShadowClipmap`).
Zamiast kilku map na sztywno – **clipmapa 10 poziomów** o tekselu 2^k/128 m, podzielona na **strony 128 px** (120 px treści
+ 4 px obwódki na filtr). Każdy poziom ma okno 64×64 stron wokół kamery (adresowanie toroidalne: ruch kamery nie przesuwa
stron, tylko odsłania nowe). Pamięć mają tylko strony potrzebne pikselom: wspólna **pula** D32 (`shadowPages`: 512–2048 stron,
Epicka 128 MB zamiast 256 MB kaskad 4096²).

- **Dane** (set 0 / binding 10, `KaputShadowPages` w `common/frame.glsl`, bufor w `Renderer`): tablica stron (miejsce →
  strona puli + flagi), właściciele stron, żądania (bit na miejsce), liczniki, lista rysowanych. Reguła poziomu i miejsca:
  `math/ShadowClipmap` = `kaputShadowLevel`/`kaputShadowSlot` + `common/shadow_pages.glsl` (zmieniaj oba, test `shadowClipmap`).
- **Klatka**: `shadow_pages.comp` (etapy: zmiany z CPU → żądania i stan miejsc → klasy pracy → przydział stron i budżet → maski
  i polecenia) → wybór rzucających cień (compute) → jeden przebieg głębi do puli (`beginShadowPages`: czyszczenie samych
  rysowanych stron `shadow_clear.vert`, klastry, teren, Party klasyczne, trawa, daleki las z kolumn; obcięcie do strony `gl_ClipDistance`) → scena
  czyta strony (`kaputPagedShadow`) → po kopii głębi `shadow_mark.comp` zapisuje, których stron potrzebują piksele (także pod
  wodą; przezroczyste obiekty zgłaszają swoje pudełka: `setReceivers`). **Żądania działają od następnej klatki.**
- **Cache**: strona zostaje, dopóki nic się pod nią nie zmieni. Unieważniają ją: pudełka zmian (`ShadowDirtyBoxes`: ruch
  i edycja Partów, wczytanie i zmiana chunków), komórki lasu wchodzące w zasięg drzew, zmiana słońca (wszystko od nowa).
  Strony z wiatrem i trawą są **animowane**: odświeżane co 2, 4, 8… 32 klatki wg poziomu; pozostałe najrzadziej co 256.
- **Budżet 192 stron na klatkę** (384 po zmianie słońca lub ustawień, gdy nie ma starych stron), kolejność: brakujące (od najgrubszych), nieaktualne, animowane; początek listy zmienia się co
  klatkę, więc przy przeciążeniu nic nie zostaje zamrożone. Przepełnienie list klastrów: budżet o połowę i strony od nowa.
- **Brak strony**: piksel czyta poziom drobniejszy, potem coraz grubsze; najgrubszy używany jest zawsze gotowy wokół kamery.
- **Cień po horyzont** (`GraphicsSettings::farShadows`): zasięg do końca terenu albo do gęstej mgły (najwyżej 8 km) zamiast
  `Lighting.shadowDistance` (ten zostaje dla kaskad). Od poziomu `forestLevel` (zwykle 7: teksel 1 m, strona 120 m; bliżej, gdy
  zasięg drzew jest mniejszy; `prevCamera.w` w nagłówku stron) las rzuca cień z **kolumn koron** (1.11), nie z drzew:
  `tree_cull.comp` etap 6 wypisuje pary węzeł kolumn ↔ rysowana strona, `shadow_page_forest.vert` rysuje 3 ściany pudełka węzła
  od strony słońca, `.frag` maszeruje przez kolumny (2/4/8 m wg poziomu). Drzewa z generatora mają bit
  `kClusterInstanceFineShadow` i trafiają tylko do drobniejszych poziomów. Chunk bez wypieczonych kolumn dostaje cień
  w grubych stronach po wypieczeniu. Zmiany kolumn unieważniają tylko grube poziomy, zmiany drzew tylko drobne
  (`ShadowDirtyBoxes::Box::minLevel/maxLevel`). Przesunięcia próbki są tam w metrach wg szerokości kolumny. Krzewów i młodych
  drzewek nie ma w kolumnach, więc w grubych stronach nie rzucają cienia.
- **Strony zapasowe**: do 900 m wokół kamery o poziom grubsze i do 2,6 km na najgrubszym poziomie; dalej piksele (także wody)
  przy brzegu kadru proszą też o strony tuż za nim. **Pula za mała** (4K, daleki zasięg): wszystkie teksele grubsze po pół poziomu,
  aż strony się zmieszczą (w ruchu słońca: w budżecie klatki).
- **Ruch słońca** unieważnia wszystko przy każdej zmianie kierunku. Wtedy: bez dalekiego zapasu (bliski tylko, gdy leży na
  poziomach z kolumn), a przy szybkim ruchu lub zbyt wielu stronach teksele dwa razy grubsze.
- **Rzucający cień nie mogą zależeć od kamery** (strona żyje wiele klatek): bez testu kadru, Hi-Z i wielkości na ekranie.
  Szczegółowość geometrii wynika z teksela strony. Nowy rodzaj obiektów w cieniach = własny wybór stron
  (`shadowPageRect` + `shadowPageDrawn` w `common/shadow_pages.glsl`, `shadowPageFlag(…, kShadowPageDynamic)` dla ruchomych) + zgłaszanie zmian do `ShadowDirtyBoxes`.
- GPU bez `shaderClipDistance` albo wyłączony przełącznik: kaskady (niżej). `frame.shadowParams.x`: 0 brak, 1 kaskady, 2 strony.

## Cienie: kaskady (CSM, zapasowe)

Słońce ma 4 kaskady w jednej tablicy głębi (`RendererDesc::shadowMapSize`, domyślnie 2048²). `math/ShadowCascades`
(w `kaput_core`, testowane) dzieli zasięg cieni (`Lighting.shadowDistance`) na kaskady (podział mieszany
liniowo-logarytmicznie), opisuje na każdej kulę (stały rozmiar przy obrocie kamery) i przesuwa ją o całe teksele –
cienie nie migoczą. Macierze są reverse-Z (bliżej słońca = 1), obiekty przed kaskadą (od strony słońca) nie są
odrzucane i dzięki depth clamp trafiają do mapy. W shaderach: `shadowFactor(pos, normal)` – wybór kaskady po
odległości, przesunięcie wzdłuż normalnej o teksele, PCF 3×3 ze sprzętowym porównaniem, wygaszanie na końcu zasięgu.
Cień rzucają teren i nieprzezroczyste Party (bez deformacji z `vertex()` materiału).

## Otwarty świat

- **Pozycje w `double`** (`world::WorldPos`) na CPU. Na GPU trafia tylko pozycja względem `FloatingOrigin`, który
  przeskakuje (o wielokrotność rozmiaru chunku), gdy kamera odleci > 1 km. Dzięki temu nic nie drga nawet 10 000 km od startu.
- **Chunki 256 m** generowane w wątkach `JobSystem` (`WorldStreamer`): priorytet dla najbliższych, histereza
  wyładowywania, budżet uploadów na klatkę. **Wywołania Vulkan tylko w wątku głównym.**
- **LOD**: rozdzielczość siatki maleje z odległością; „spódniczki” na krawędziach zasłaniają szczeliny między LOD-ami.
- **Teren deterministyczny** (Perlin fBm + kontynenty + grzbiety): ten sam seed daje ten sam świat na każdej platformie.

## Scena

Scena (`scene::Scene`) to rejestr **EnTT** plus drzewo hierarchii. Model jest wzorowany na Roblox:

| Komponent | Znaczenie |
|---|---|
| `IdComponent` | trwały `UUID` (referencje między obiektami, zapis, cofanie) |
| `NameComponent` | nazwa w Eksploratorze |
| `TransformComponent` | pozycja (double), obrót (dquat), skala = rozmiar w metrach; lokalnie względem rodzica |
| `HierarchyComponent` | rodzic + uporządkowana lista dzieci |
| `PartComponent` | widoczny kształt (Block/Sphere/Cylinder/Wedge/Plane) i kolor; encja bez Partu = Folder |
| `LightComponent` | światło (klasa Light): punktowe albo reflektor (świeci wzdłuż −Z obiektu), kolor, jasność, zasięg, kąt |

Ustawienia sceny (`SceneSettings`): Lighting, Terrain, Physics, Player, `post` (ekspozycja i efekty) i ostatnia
pozycja kamery edytora.

`scene::Entity` to lekki uchwyt (handle + wskaźnik na scenę). **Trwale przechowuj `UUID`, nie `Entity`** –
uchwyty tracą ważność po usunięciu encji lub wczytaniu sceny (np. przy cofaniu w edytorze).

Uwaga EnTT: `emplace` może realokować pulę komponentów – nie przekazuj do niego referencji do komponentu
z tej samej puli (najpierw zrób kopię; zob. `Scene::duplicateRecursive`).

## Skrypty

`scripting::ScriptEngine` (kaput_core) wykonuje skrypty Lua sceny: jeden `lua_State` na sesję gry, każdy skrypt
we własnym `_ENV`, wszystko w korutynach (dzięki temu `wait` działa wszędzie). Obiekty sceny są w Lua
userdata z samym UUID, więc uchwyt do usuniętego obiektu jest bezpieczny (`alive == false`). API jest własne
(Kaput Lua API: `self`, `scene`, `player`, `input`, `vec3`/`quat`/`color`, zdarzenia `obj:on(...)`). Edytor tworzy `ScriptEngine` (i `PhysicsWorld`) przy **Graj** na scenie, a przy **Stop** niszczy je
i przywraca scenę z migawki JSON. Opis API: [SCRIPTING.md](SCRIPTING.md).

## Fizyka

`physics::PhysicsWorld` (kaput_core) to Jolt Physics w podwójnej precyzji ukryty za pimpl. Scena pozostaje
źródłem prawdy: co klatkę fizyka synchronizuje ciała z Partami (`Anchored`, `CanCollide`, kształt, rozmiar),
wykonuje kroki 1/60 s i zapisuje pozycje ruchomych Partów do sceny. Kolizja terenu powstaje na żądanie
(chunk pod ruchomym obiektem). Postać gracza to `CharacterVirtual`. Kontakty (początek i koniec) → `ScriptEngine::fireContacts`.
Wątki Jolt (`JobSystemThreadPool`, 1–3 wątki) działają tylko wewnątrz `update()`. Szczegóły: [PHYSICS.md](PHYSICS.md).

## Shadery i materiały

Shadery silnika w `engine/shaders/` są kompilowane przy budowaniu. Shadery użytkownika (materiały, obiekty sceny)
kompiluje w locie `kaput/shader` (glslang jako biblioteka w `kaput_core`, bez GPU – testowane); `MeshRenderer`
robi to w wątkach `JobSystem` i podmienia pipeline w wątku głównym (hot reload). Tekstury materiałów:
`core/Image` (dekodowanie stb_image, bez GPU) + `render/TextureCache` (wczytywanie w tle, wysyłanie i mipmapy
w wątku głównym, hot reload). Opis: [SHADERS.md](SHADERS.md).

## Utrata urządzenia (TDR)

`VK_ERROR_DEVICE_LOST` z dowolnego wywołania (przez `vk::check`/`vk::fail`) rzuca `vk::DeviceLostError`.
`Engine::run` łapie go w pętli klatki i wywołuje `recoverDevice`: `Application::onDeviceLost` (aplikacja zwalnia
swoje zasoby GPU i zwraca, czy próbować dalej) → `ImGuiLayer::releaseGpu` → nowy `Renderer` →
`ImGuiLayer::restoreGpu` → `Application::onDeviceRestored` (odtworzenie rendererów). Dane CPU (scena, świat,
fizyka) nie są ruszane. Kto trzyma zasoby GPU, musi umieć je odtworzyć z danych CPU.
Kontrakt, którego pilnujemy: set 0 = `FrameUniforms` (tylko dopisywanie pól na końcu), set 1 = materiał,
push constants ≤ 128 B na dane obiektu.

## Wątki

| Wątek | Co robi |
|---|---|
| główny | okno, wejście, logika, UI, **wszystkie wywołania Vulkan** |
| robotnicy `JobSystem` | generowanie wysokości i siatek chunków (czyste dane CPU) |
| wątki Jolt | kroki fizyki – tylko w trakcie `PhysicsWorld::update()` (wywołanie blokuje do końca) |
| wątek logu | wypisywanie linii logu na stdout/stderr |

Logger jest bezpieczny wątkowo; odbiorniki (`log::addSink`) są wołane synchronicznie w wątku, który loguje.
Na konsolę linie trafiają przez kolejkę w osobnym wątku: zapis do okna konsoli Windows trwa 1–10 ms
i przycinał grę, gdy skrypt logował w zdarzeniu (np. `touch`). `log::error` czeka na wypisanie
(błąd ma być widoczny nawet przed awarią), `log::flush()` czeka na wszystkie linie.
