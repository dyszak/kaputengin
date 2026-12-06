# Architektura kaputengin

## Warstwy

```
 samples/openworld      editor/ (Kaput Studio)        <- aplikacje (dziedziczą po kaput::Application)
          \                 /
           kaput  (platform, render, camera, ui, Engine)   <- okno, Vulkan, ImGui, pętla główna
              |
           kaput_core (core, math, geometry, world, scene, scripting)  <- czysta logika, bez GPU, testowana
              |
  glm · EnTT · nlohmann_json · Lua 5.4 · (GLFW · volk · VMA · Vulkan-Headers · Dear ImGui · ImGuizmo dla kaput)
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
  kolor nieba + gęstość mgły. Wspólny kod oświetlenia i mgły: `engine/shaders/common/frame.glsl`.
- **Push constants** dla danych per obiekt: offset chunku terenu (16 B), macierz modelu + kolor Partu (80 B).
- **Upload przez staging**: `Renderer::createBuffer(…, data)` nagrywa kopię na początku następnej klatki.
- **Opóźnione niszczenie**: `destroyBuffer` / `deferDestroy` zwalniają zasób dopiero, gdy GPU skończy klatki,
  które mogły go używać. Nigdy nie niszcz zasobów GPU bezpośrednio.

Renderery wysokiego poziomu:

| Klasa | Rola |
|---|---|
| `TerrainRenderer` | bufory chunków, frustum culling, rysowanie terenu |
| `MeshRenderer` | jedna siatka na prymityw (współdzielona), rysowanie Partów sceny + obrys zaznaczenia |
| `SceneRenderer` | spina wszystko: teren + Party + oświetlenie + floating origin; tego używają gra i edytor |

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
we własnym `_ENV`, wszystko w korutynach (dzięki temu `task.wait` działa wszędzie). Obiekty sceny są w Lua
userdata z samym UUID. Edytor tworzy `ScriptEngine` przy **Graj** na scenie, a przy **Stop** niszczy go
i przywraca scenę z migawki JSON. Opis API: [SCRIPTING.md](SCRIPTING.md).

## Shadery i materiały

Dziś: shadery silnika w `engine/shaders/`, kompilowane przy budowaniu. Docelowo także własne shadery
użytkownika (materiały) kompilowane w locie – projekt i zasady zgodności: [SHADERS.md](SHADERS.md).
Kontrakt, którego pilnujemy: set 0 = `FrameUniforms` (tylko dopisywanie pól na końcu), set 1 = materiał,
push constants ≤ 128 B na dane obiektu.

## Wątki

| Wątek | Co robi |
|---|---|
| główny | okno, wejście, logika, UI, **wszystkie wywołania Vulkan** |
| robotnicy `JobSystem` | generowanie wysokości i siatek chunków (czyste dane CPU) |

Logger jest bezpieczny wątkowo; odbiorniki (`log::addSink`) mogą być wywołane z dowolnego wątku.
