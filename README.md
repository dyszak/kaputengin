# kaputengin

Silnik gier 3D w C++20 nastawiony na **otwarty świat**, z edytorem **Kaput Studio** w stylu Roblox Studio.
Grafika: **Vulkan 1.3** (dynamic rendering, synchronization2), UI: Dear ImGui (docking) + ImGuizmo, sceny: EnTT + JSON,
skrypty: **Lua 5.4** z własnym **Kaput Lua API** (`vec3`/`quat`, zdarzenia `obj:on("touch")`, raycast, atrybuty),
fizyka: **Jolt Physics** (postać gracza, kontakty, raycast). W przeciwieństwie do Robloxa planujemy też **własne shadery** użytkownika
([docs/SHADERS.md](docs/SHADERS.md)).

Do uruchomienia wystarczy sterownik GPU z Vulkan 1.3. **Vulkan SDK nie jest wymagany**: nagłówki, volk, VMA i kompilator
shaderów (glslang) pobierają się automatycznie.

![Kaput Studio](docs/images/kaputstudio.png)

## Szybki start

Wymagania: CMake ≥ 3.25, kompilator C++20, Git. Pierwsza konfiguracja trwa dłużej (pobieranie zależności, budowa glslang).

**Windows – MinGW (MSYS2 UCRT64)** – sprawdzona ścieżka na maszynie deweloperskiej:
```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
cmake --preset mingw-release
cmake --build --preset mingw-release -j 8
ctest --preset mingw-release
.\build\mingw-release\editor\kaputstudio.exe            # edytor
.\build\mingw-release\samples\openworld\openworld.exe   # przykładowa gra
# openworld.exe --quality low|medium|high|epic --waves 0..1 --clouds 0..1 --cloud-steps <n> --wind 0..1 --grass <m> --grass-height <m> --trees <m> --view <chunki> --proxy 0|1 --proxy-px <px> --tree-detail 0.25..3 --density 0..2 --occlusion 0|1 --bench <s> --fly <m/s> --bench-out <plik> --label <tekst> --cluster-trees <n> --cluster-radius <m> --cluster-debug 0..5 --cluster-error <px> --cluster-vis 0|1 --cluster-shadow-error <teksele> --cluster-sw 0|1 --cluster-sw-px <px> --vsm 0|1 --shadow-px <px> --shadow-pages <n> --far-shadows 0|1 --sun-speed <stopnie/s> --sun-height <stopnie> --parts <n> --part-clusters 0|1 --ibl 0|1 --taa 0|1 --scale 0.5..2 --camera x y z yaw pitch   (np. brzeg wyspy: --camera -820 12 -380 180 -12, łąka: --camera -3560 19 -3960 90 -6)
```

**Windows – Visual Studio 2022:** `cmake --preset vs2022` i `cmake --build --preset vs2022-release`
(albo otwórz `build/vs2022/kaputengin.sln`).

**Linux:**
```bash
sudo apt install xorg-dev   # + sterownik z Vulkan 1.3 (np. mesa-vulkan-drivers)
cmake --preset linux-release && cmake --build --preset linux-release -j && ctest --preset linux-release
```

Opcje CMake: `KAPUT_BUILD_EDITOR`, `KAPUT_BUILD_SAMPLES`, `KAPUT_BUILD_TESTS` (domyślnie wszystkie `ON`).

## Struktura repozytorium

```
kaputengin/
├─ cmake/                 # zależności (FetchContent), flagi kompilatora, kompilacja shaderów
├─ engine/                # SILNIK
│  ├─ include/kaput/      #   publiczne API (nagłówki)
│  ├─ src/                #   implementacja (ten sam podział na katalogi co include/)
│  └─ shaders/            #   GLSL -> SPIR-V wbudowany w .exe (common/ = wspólne pliki .glsl)
├─ editor/                # EDYTOR Kaput Studio (aplikacja na silniku)
│  └─ src/panels/         #   jeden panel = jeden plik
├─ samples/openworld/     # przykładowa gra bez edytora
├─ tests/                 # testy jednostkowe (CTest), bez okna i GPU
└─ docs/                  # dokumentacja
```

Moduły silnika (`engine/include/kaput/…`):

| Katalog | Biblioteka | Zawartość |
|---|---|---|
| `core/` | `kaput_core` | logger z odbiornikami, `JobSystem` (pula wątków), `UUID` |
| `math/` | `kaput_core` | `Frustum` (culling), `Ray` (picking) |
| `geometry/` | `kaput_core` | siatki prymitywów: blok, kula, walec, klin, płyta |
| `world/` | `kaput_core` | teren proceduralny, chunki z LOD, `WorldStreamer`, `FloatingOrigin` |
| `scene/` | `kaput_core` | scena (EnTT): komponenty, hierarchia, raycast, zapis `.kscene` |
| `scripting/` | `kaput_core` | skrypty Lua 5.4 (Kaput Lua API, piaskownica) |
| `physics/` | `kaput_core` | fizyka Jolt: Party, kolizje terenu, postać gracza, kontakty, raycast |
| `platform/` | `kaput` | okno i wejście (GLFW) |
| `render/` | `kaput` | `Renderer` (Vulkan), `vk/` (kontekst, swapchain, pipeline), renderery terenu/siatek, `SceneRenderer` |
| `camera/` | `kaput` | `FlyCamera` |
| `ui/` | `kaput` | `ImGuiLayer` (Dear ImGui na Vulkanie) |

`kaput_core` nie zależy od grafiki – wszystko w nim jest testowane w `tests/`.

## Dokumentacja

| Plik | O czym |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | jak działa silnik: pętla, renderer, otwarty świat, scena |
| [docs/EDITOR.md](docs/EDITOR.md) | Kaput Studio: panele, sterowanie, skróty |
| [docs/SCENE_FORMAT.md](docs/SCENE_FORMAT.md) | format plików `.kscene` |
| [docs/SCRIPTING.md](docs/SCRIPTING.md) | skrypty Lua: pełny opis Kaput Lua API (+ [docs/api/kaput.lua](docs/api/kaput.lua) dla VS Code) |
| [docs/PHYSICS.md](docs/PHYSICS.md) | fizyka Jolt: Party, teren, postać gracza, kontakty, ustawienia sceny |
| [docs/SHADERS.md](docs/SHADERS.md) | własne shadery użytkownika: projekt i zasady zgodności |
| [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md) | jak dodać komponent, shader, panel, test; zasady kodu |
| [docs/ROADMAP.md](docs/ROADMAP.md) | co jest zrobione i co dalej |

## Własna gra w 30 linijkach

```cpp
#include <kaput/Engine.h>
#include <kaput/render/SceneRenderer.h>
#include <kaput/scene/SceneSerializer.h>

class MyGame : public kaput::Application {
    void onInit(kaput::Engine& e) override {
        m_renderer = std::make_unique<kaput::SceneRenderer>(e.renderer(), e.jobs());
        kaput::scene::SceneSerializer::loadFromFile(m_scene, "scenes/level1.kscene"); // z Kaput Studio
    }
    void onUpdate(kaput::Engine& e, double dt) override {
        m_camera.update(e.input(), dt, e.input().mouseDown(kaput::MouseButton::Right));
        m_renderer->update(m_scene, m_camera.position);
    }
    void onRender(kaput::Engine&, const kaput::FrameContext& frame) override {
        m_renderer->render(frame, m_scene, m_camera);
    }
    void onShutdown(kaput::Engine&) override { m_renderer.reset(); } // zasoby GPU przed rendererem

    kaput::scene::Scene m_scene;
    kaput::FlyCamera m_camera;
    std::unique_ptr<kaput::SceneRenderer> m_renderer;
};

int main() {
    kaput::Engine engine;
    MyGame game;
    return engine.run(game);
}
```

Pełny przykład: [samples/openworld/src/main.cpp](samples/openworld/src/main.cpp).
