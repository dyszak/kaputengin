# kaputengin – zasady projektu

## Workflow (obowiązkowe)
1. Pracuj najpierw lokalnie, w `D:\Projekty\kaputengin`.
2. Potem wypychaj **wszystkie** commity na GitHub: `git push origin main` (https://github.com/dyszak/kaputengin).

## Budowanie i testy
Na tej maszynie instalacja Visual Studio 2022 nie ma bibliotek runtime C++ (brak `MSVCRTD.lib`), więc buduj przez MinGW z MSYS2:
```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
cmake --preset mingw-release
cmake --build --preset mingw-release -j 8
ctest --preset mingw-release
```
Przed commitem: kompilacja bez ostrzeżeń + zielone testy.

Uruchamianie: `build\mingw-release\editor\kaputstudio.exe` (edytor), `build\mingw-release\samples\openworld\openworld.exe` (przykład).

## Struktura
- `engine/` silnik, `editor/` Kaput Studio (panele w `editor/src/panels/`, jeden plik = jeden panel), `samples/` przykładowe gry, `tests/` testy, `docs/` dokumentacja.
- Szczegóły: `docs/PERFORMANCE.md` (pomiary, `openworld --bench`; każdy krok grafiki dopisuje pomiar, nowy kosztowny przebieg = nowy `GpuPhase`), `docs/ARCHITECTURE.md`, `docs/EDITOR.md`, `docs/SCENE_FORMAT.md`, `docs/SCRIPTING.md`, `docs/PHYSICS.md`, `docs/SHADERS.md`, `docs/CONTRIBUTING.md` (jak dodać komponent/shader/panel), `docs/ROADMAP.md`. Aktualizuj je razem z kodem.

## Architektura
- `kaput_core` (engine/src/core, math, geometry, world, scene): bez Vulkan/GLFW/ImGui, w pełni testowalne w `tests/`.
- `kaput` (platform, render, camera, ui, Engine): okno, renderer, Dear ImGui, pętla główna.
- Scena: EnTT; trwałe referencje to `UUID`, nie `scene::Entity`. Nie przekazuj do `emplace` referencji do komponentu z tej samej puli (realokacja).
- Edytor: każda zmiana sceny poprzedzona `ctx.beginEdit()` (cofanie oparte na migawkach JSON).
- Skrypty: Lua 5.4 (z lua.org, kompilowana jako C++ → nagłówki Lua bez `extern "C"`), własne **Kaput Lua API** (nie kopia Roblox: `lowerCamelCase`, `obj:on(...)`, `vec3`/`quat`/`color`) w `engine/src/scripting/ScriptEngine.cpp`. Zmiana API = aktualizacja `docs/SCRIPTING.md`, `docs/api/kaput.lua` i bazy `engine/src/scripting/ApiDocs.cpp` (podpowiedzi + dokumentacja w edytorze; test `apiDocs`). Interfejs edytora ma być przyjazny jak Roblox Studio, technologia ma iść dalej. Piaskownica: bez io/os/require.
- **Własne shadery użytkownika** (w odróżnieniu od Roblox) – materiały to obiekty sceny (`MaterialComponent`, kod GLSL „surface”), kompilowane w locie przez `kaput/shader` (glslang); zob. `docs/SHADERS.md`. Zmiana biblioteki shaderów = `SurfaceShader.cpp` + `ShaderDocs.cpp` + `docs/SHADERS.md`. Nie zamykaj tej drogi: set 0 = `FrameUniforms` (pola tylko dopisywane na końcu, `static_assert`), set 1 zarezerwowany dla materiałów, dane obiektu w push constants ≤ 128 B, scena nie zna pipeline'ów.
- Pozycje świata to `double` (`world::WorldPos`); na GPU idą tylko pozycje względem `FloatingOrigin`.
- Generowanie chunków działa w wątkach `JobSystem`; wywołania Vulkan tylko w wątku głównym.
- Fizyka: Jolt (double precision) w `engine/src/physics/PhysicsWorld.cpp`, schowany za pimpl – nie dołączaj Jolt w nagłówkach `kaput/`. Scena jest źródłem prawdy (fizyka synchronizuje się z Partami co klatkę), opis w `docs/PHYSICS.md`. Kolejność klatki gry: fizyka → `fireContacts` → skrypty. Ustawienia gracza/fizyki są w scenie (`SceneSettings::player`/`physics`). Na MinGW Jolt ma wyłączone AVX/AVX2 (błąd wyrównania stosu).
- Grafika: Vulkan 1.3 (dynamic rendering + synchronization2, `bufferDeviceAddress` – trawa czyta bufory terenu po adresie), funkcje przez volk, pamięć przez VMA. Bez Vulkan SDK na tej maszynie: glslang budowany ze źródeł.
- Konwencje renderera: viewport z ujemną wysokością (Y w górę), reverse-Z (głębia czyszczona do 0, `GREATER_OR_EQUAL`), `GLM_FORCE_DEPTH_ZERO_TO_ONE`.
- Klatka: wybór trawy i drzew na GPU (compute przed przebiegami: `prepareGrass`, `TreeRenderer::prepare` – drzewa bez danych instancji: komórki lasu 32 m → drzewa liczone z ziarna, reguły w `world::placeTree` = `shaders/common/forest.glsl`, zmieniaj oba) → przebiegi cienie (`beginShadowPass`; trawa w kaskadach 0–1 przy `grassShadows`, kształt źdźbła wspólny w `shaders/common/grass.glsl`; drzewa – uproszczona siatka, wspólny kod `shaders/common/tree.glsl`) → scena (`beginMainPass`, MSAA, obraz HDR RGBA16F × `renderScale`; w `beginTransparentPass` kopia sceny, piramida Hi-Z + drugi przebieg odrzucania zasłoniętych (`Renderer::setOcclusionPass`; pierwszy z piramidą poprzedniej klatki, `hizHistoryValid`), SSAO) → przebieg ruchu (`Renderer::setVelocityPass`: ruchome Party, trawa, drzewa) + TAA (`ScreenEffects`, jitter w `viewProj`, `prevViewProj`; `renderScale` < 1 = upscaling TAA, postprocess w rozdzielczości okna) → postprocess (bloom, ekspozycja) + kompozycja ACES i UI (`beginOverlayPass`). Pipeline sceny ma `colorFormat = renderer.sceneColorFormat()`, `desc.samples = renderer.sampleCount()`, przebudowuje się po zmianie MSAA, a shader pisze kolor przez `kaputOutput`. Nowe pola dla shaderów tylko na końcu `FrameUniforms`; set 0 binding 1 = mapa cieni, 2–4 = światła (clustered forward), 5–6 = kopia koloru i głębi sceny (`beginTransparentPass`, przed wodą i przezroczystymi), 7–8 = IBL (`SkyProbe`: odbicia, światło rozproszone; aktualizacja compute przed pierwszym przebiegiem), 9 = piramida Hi-Z (`DepthPyramid`, budowana w `beginTransparentPass` po kopii głębi; `kaputHiZOccluded`). Bindingi setu 0 widoczne też w compute.
- Wirtualna geometria: zasoby `geometry/ClusterMesh` (klastry ≤ 128 trójkątów, DAG uproszczeń + BVH grup, meshoptimizer `clusterlod`; struktury = bufory GPU std430, `static_assert` rozmiarów); wybór cięcia na GPU musi dawać to samo co `selectClusters` (test `clusterMesh`). Rysowanie: `render/ClusterRenderer` (`cluster_cull.comp`: dispatch na poziom BVH, Hi-Z w dwóch przebiegach, listy cieni na kaskadę; `cluster.vert`: instancja = klaster, bez indeksów; bufor widoczności `uint64` (atomicMax, przebieg bez załączników) → kafle → `cluster_resolve` cieniuje raz na piksel, materiał we wspólnym `common/cluster_shade.glsl`; cienie: własne cięcie na kaskadę (`shadowAccept`, próg w tekselach), najpierw strona słońca; małe klastry kadru → raster programowy `cluster_raster.comp` (druga połowa listy kadru, ten sam bufor widoczności); materiały użytkownika: numer przebiegu w instancji (bity 24–29), maski materiałów kafli, wariant klastrowy shadera (`generateClusterSurfaceShader`, odtworzenie piksela we wspólnym `common/cluster_pixel.glsl`, osadzonym w silniku – nagłówki klastrów bez `#include`) rysowany przez `ClusterRenderer::drawMaterialPass`; podglądy `setDebugView` 0–5 (overdraw: liczniki za buforem widoczności), las testowy `render/ClusterTestForest` (edytor: Widok → Wirtualna geometria); struktury GPU w `common/cluster.glsl` = C++ – push constants z jawnym wyrównaniem std430, `static_assert` offsetów).
- Culling: frustum (`math/Frustum`) + distance (`math/DistanceCulling.h`: `PartComponent::drawDistance`, `GraphicsSettings::minObjectSize`) w `MeshRenderer::prepare` (Party klasyczne) i na GPU w `cluster_cull.comp` (Party w klastrach – nieruchome, bez materiału albo z materiałem bez `vertex()`/przezroczystości/wartości per Part, sloty `ClusterRenderer::createInstance`, skala niejednorodna; ruchome i z materiałem klasycznie), occlusion (Hi-Z, dwa przebiegi, `GraphicsSettings::occlusionCulling`; na razie drzewa); nowe rodzaje obiektów też je respektują.
- Kierunek grafiki (docs/ROADMAP.md, pkt 1): wirtualna geometria jak Nanite – klastry z hierarchią LOD (błąd < 1 px), visibility buffer, woksele dla daleka, proxy bez danych instancji, wirtualne mapy cieni, GI z wokseli + SSGI. Nie dodawaj nowych impostorów ani ditheru LOD; nowe techniki projektuj pod GPU-driven potok klastrów (koszt wg pikseli, nie liczby obiektów).
- Skalowalność: `GraphicsSettings` (presety Niska–Epicka). Każda kosztowna technika graficzna dostaje tam przełącznik/wartości w presetach.
- Zasoby GPU zwalniaj przez `Renderer::destroyBuffer` / `deferDestroy` (GPU może ich jeszcze używać), nie bezpośrednio.
- Utrata urządzenia (TDR) odtwarza `Renderer` (`Engine::recoverDevice`, docs/ARCHITECTURE.md): każdy zasób GPU musi dać się odbudować z danych CPU; nie trzymaj uchwytów Vulkan poza obiektami odtwarzanymi w `onDeviceRestored`.
- Shadery: `engine/shaders/*.vert|frag`, dopisz w `kaput_compile_shaders(...)`; w C++ `#include "shaders/<plik>.h"` -> tablica `kSpv_<plik>`.
