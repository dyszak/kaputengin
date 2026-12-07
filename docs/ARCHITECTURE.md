# Architektura kaputengin

## Warstwy

```
 samples/openworld      editor/ (Kaput Studio)        <- aplikacje (dziedziczą po kaput::Application)
          \                 /
           kaput  (platform, render, camera, ui, Engine)   <- okno, Vulkan, ImGui, pętla główna
              |
           kaput_core (core, math, geometry, world, scene, scripting, physics, shader)  <- czysta logika, bez GPU, testowana
              |
  glm · EnTT · nlohmann_json · Lua 5.4 · Jolt Physics · (GLFW · volk · VMA · Vulkan-Headers · Dear ImGui · ImGuizmo dla kaput)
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
  kolor nieba + gęstość mgły, czas, floating origin, macierze i granice kaskad cieni. Set 0 / binding 1: mapa cieni
  (`sampler2DArrayShadow`). Wspólny kod (oświetlenie PBR `shade`, cienie `shadowFactor`, niebo `skyColor`, mgła):
  `engine/shaders/common/frame.glsl`.
- **Push constants** dla danych per obiekt: chunk terenu (48 B: offset, współrzędne tekstur, warstwy),
  macierz modelu + kolor Partu (80 B; w przebiegu cieni `color.x` = kaskada).
- **Przebiegi klatki**: `beginFrame` → [`beginShadowPass(k)` … `endShadowPass` dla 4 kaskad] → `beginMainPass`
  (scena; przy MSAA rysujemy do obrazu wielopróbkowego rozwiązywanego do swapchaina) → `beginOverlayPass`
  (UI: swapchain, bez głębi i MSAA) → `endFrame`. Pominięty krok wykona się sam (np. `endFrame` wyczyści ekran).
- **MSAA** (`RendererDesc::msaa`, `Engine::setMsaa`, w edytorze Widok → Antyaliasing): zmiana w trakcie działania
  odtwarza obrazy docelowe; renderery porównują `Renderer::sampleCount()` z liczbą próbek swoich pipeline'ów i same
  je przebudowują (także pipeline'y materiałów).
- **Upload przez staging**: `Renderer::createBuffer(…, data)` nagrywa kopię na początku następnej klatki.
- **Opóźnione niszczenie**: `destroyBuffer` / `deferDestroy` zwalniają zasób dopiero, gdy GPU skończy klatki,
  które mogły go używać. Nigdy nie niszcz zasobów GPU bezpośrednio.

Renderery wysokiego poziomu:

| Klasa | Rola |
|---|---|
| `TerrainRenderer` | bufory chunków, frustum culling, teren z warstwami tekstur (splatting), teren do mapy cieni |
| `MeshRenderer` | jedna siatka na prymityw (współdzielona), materiały (kompilacja w tle, pipeline'y, UBO parametrów); klatka: `prepare` → `renderShadow` → `renderOpaque` → `renderTransparent` (+ obrys zaznaczenia) |
| `EnvironmentRenderer` | niebo (trójkąt na cały ekran na głębokości 0) i woda morska (siatka wokół kamery, fale, odbicie nieba) |
| `TextureCache` | obrazy z plików (wspólne dla materiałów i terenu), wczytywanie w tle, hot reload |
| `SceneRenderer` | spina wszystko: kaskady cieni, przebiegi, teren + Party + niebo + woda, floating origin; tego używają gra i edytor |

Kolejność rysowania w głównym przebiegu: teren → nieprzezroczyste Party → niebo (tylko tam, gdzie głębia = 0) →
woda (przezroczysta) → przezroczyste Party od najdalszych → obrys zaznaczenia.

## Cienie (CSM)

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

Ustawienia sceny (`SceneSettings`): Lighting, Terrain i ostatnia pozycja kamery edytora.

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
