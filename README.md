# kaputengin

Silnik gier 3D w C++20 nastawiony na **otwarty świat**. Na start: OpenGL 3.3 core, GLFW, GLM.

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
| `render/*` | Własny loader OpenGL, shadery, siatki GPU, renderer terenu (oświetlenie, mgła, kolory wg wysokości i nachylenia) |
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
│     └─ platform/  render/  scene/ Engine.cpp -> biblioteka kaput
├─ sandbox/            # przykładowa gra: lot nad nieskończonym terenem
├─ tests/              # testy jednostkowe (CTest)
└─ .github/workflows/  # CI: Windows + Linux
```

## Budowanie

Wymagania: CMake ≥ 3.25, kompilator C++20, Git (zależności pobierają się automatycznie).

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
sudo apt install xorg-dev libgl1-mesa-dev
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
    void onRender(kaput::Engine& e) override { /* ... */ }
};

int main() {
    kaput::Engine engine;
    MyGame game;
    return engine.run(game);
}
```

## Plan rozwoju

- [ ] ECS (encje/komponenty) + streaming obiektów razem z chunkami
- [ ] Reverse-Z depth buffer (lepsza precyzja głębi na duże odległości)
- [ ] Tekstury terenu (splatting), woda, niebo/atmosfera, cienie (CSM)
- [ ] Ładowanie modeli (glTF), system assetów
- [ ] Zapis/odczyt zmian świata (modyfikacje chunków na dysku)
- [ ] Fizyka (np. Jolt) i kolizje z terenem
- [ ] Dear ImGui: konsola i debug UI
- [ ] Audio
