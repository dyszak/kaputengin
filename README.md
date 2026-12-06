# kaputengin

Silnik gier 3D w C++20 nastawiony na **otwarty świat**. Grafika: **Vulkan 1.3** (dynamic rendering, synchronization2), okno: GLFW, matematyka: GLM.

Do uruchomienia wystarczy sterownik GPU z Vulkan 1.3. **Vulkan SDK nie jest wymagany** do budowania: nagłówki, volk, VMA i kompilator shaderów (glslang) pobierają się automatycznie. Jeśli SDK jest zainstalowane, użyty zostanie jego `glslangValidator`, a w buildzie Debug włączą się warstwy walidacji.

## Co już działa

| Moduł | Opis |
|---|---|
| `core/JobSystem` | Pula wątków: generowanie świata w tle, bez przycinania klatek |
| `core/Log` | Prosty, bezpieczny wątkowo logger (`log::info("x = {}", x)`) |
| `world/WorldStreamer` | **Streaming chunków** wokół kamery: ładowanie, wyładowywanie z histerezą, priorytet dla najbliższych, budżet uploadów na klatkę |
| `world/ChunkMesher` | Siatki terenu z **LOD** zależnym od odległości i „spódniczkami” zasłaniającymi szczeliny między LOD-ami |
| `world/TerrainGenerator` | Deterministyczny teren proceduralny (Perlin fBm, kontynenty, grzbiety górskie), ten sam na każdej platformie |
| `world/FloatingOrigin` | Pozycje świata w `double`; GPU dostaje tylko współrzędne względem ruchomego środka, więc nic nie drga nawet 10 000 km od startu |
| `math/Frustum` | Pomijanie chunków spoza pola widzenia kamery (frustum culling) |
| `render/vk/*` | Warstwa Vulkan: instancja/urządzenie (`Context`), `Swapchain`, budowanie pipeline'ów; ładowanie funkcji przez volk, pamięć przez VMA |
| `render/Renderer` | Klatki w locie (2), bufor głębi **reverse-Z** (D32, precyzja na kilometry), wysyłanie buforów przez staging, opóźnione niszczenie zasobów, obsługa zmiany rozmiaru okna |
| `render/TerrainRenderer` | Renderer terenu: push constants (bez descriptor setów), oświetlenie, mgła, kolory wg wysokości i nachylenia, wireframe |
| `engine/shaders/` | Shadery GLSL kompilowane przy budowaniu do SPIR-V i wbudowywane w plik `.exe` |
| `platform/*` | Okno, klawiatura, mysz (GLFW) |
| `scene/FlyCamera` | Swobodna kamera do latania po świecie |

## Struktura

```
kaputengin/
├─ cmake/              # zależności (FetchContent) i flagi kompilatora
├─ engine/
│  ├─ include/kaput/   # publiczne API silnika
│  └─ src/
│     ├─ core/  math/  world/      -> biblioteka kaput_core (bez grafiki, testowalna)
│     └─ platform/  render/(vk/)  scene/ Engine.cpp -> biblioteka kaput
│  └─ shaders/         # GLSL -> SPIR-V (kompilowane automatycznie)
├─ sandbox/            # przykładowa gra: lot nad nieskończonym terenem
├─ tests/              # testy jednostkowe (CTest)
└─ .github/workflows/  # CI: Windows + Linux
```

## Budowanie

Wymagania: CMake ≥ 3.25, kompilator C++20, Git (zależności pobierają się automatycznie; pierwsza konfiguracja i build trwają dłużej, bo budowany jest glslang).

**Windows – MinGW (MSYS2 UCRT64):**
```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
cmake --preset mingw-release
cmake --build --preset mingw-release -j 8
ctest --preset mingw-release
.\build\mingw-release\sandbox\sandbox.exe
```

**Windows – Visual Studio 2022** (wymaga zainstalowanego pakietu „Programowanie aplikacji klasycznych w C++”):
```powershell
cmake --preset vs2022
cmake --build --preset vs2022-release
```
albo otwórz `build/vs2022/kaputengin.sln`.

**Linux:**
```bash
sudo apt install xorg-dev   # + sterownik z obsługą Vulkan 1.3 (np. mesa-vulkan-drivers)
cmake --preset linux-release && cmake --build --preset linux-release -j
```

## Sterowanie w sandboxie

| Klawisz | Akcja |
|---|---|
| PPM (przytrzymaj) / Tab | rozglądanie się myszą |
| W A S D, Q / E (Spacja) | ruch, dół / góra |
| Shift / Ctrl | ×10 szybciej / ×0.1 wolniej |
| Kółko myszy | prędkość bazowa |
| F1 | siatka (wireframe) |
| F2 | teleport +100 km (test floating origin) |
| F3 | powrót na start |
| Esc | wyjście |

## Jak dodać własną grę

```cpp
#include <kaput/Engine.h>

class MyGame : public kaput::Application {
    void onInit(kaput::Engine& e) override { /* ... */ }
    void onUpdate(kaput::Engine& e, double dt) override { /* ... */ }
    void onRender(kaput::Engine& e, const kaput::FrameContext& frame) override {
        // frame.cmd: VkCommandBuffer w trakcie dynamic rendering
    }
    void onShutdown(kaput::Engine& e) override { /* zwolnij zasoby GPU */ }
};

int main() {
    kaput::Engine engine;
    MyGame game;
    return engine.run(game);
}
```

## Plan rozwoju

- [ ] ECS (encje/komponenty) + streaming obiektów razem z chunkami
- [x] Renderer Vulkan 1.3 + reverse-Z depth buffer
- [ ] Descriptor sets / bindless (tekstury, materiały), MSAA
- [ ] Tekstury terenu (splatting), woda, niebo/atmosfera, cienie (CSM)
- [ ] Ładowanie modeli (glTF), system assetów
- [ ] Zapis/odczyt zmian świata (modyfikacje chunków na dysku)
- [ ] Fizyka (np. Jolt) i kolizje z terenem
- [ ] Dear ImGui: konsola i debug UI
- [ ] Audio
