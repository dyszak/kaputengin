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

## Architektura
- `kaput_core` (engine/src/core, math, world): bez OpenGL/GLFW, w pełni testowalne w `tests/`.
- `kaput` (platform, render, scene, Engine): okno, renderer, pętla główna.
- Pozycje świata to `double` (`world::WorldPos`); na GPU idą tylko pozycje względem `FloatingOrigin`.
- Generowanie chunków działa w wątkach `JobSystem`; wywołania Vulkan tylko w wątku głównym.
- Grafika: Vulkan 1.3 (dynamic rendering + synchronization2), funkcje przez volk, pamięć przez VMA. Bez Vulkan SDK na tej maszynie: glslang budowany ze źródeł.
- Konwencje renderera: viewport z ujemną wysokością (Y w górę), reverse-Z (głębia czyszczona do 0, `GREATER_OR_EQUAL`), `GLM_FORCE_DEPTH_ZERO_TO_ONE`.
- Zasoby GPU zwalniaj przez `Renderer::destroyBuffer` / `deferDestroy` (GPU może ich jeszcze używać), nie bezpośrednio.
- Shadery: `engine/shaders/*.vert|frag`, dopisz w `kaput_compile_shaders(...)`; w C++ `#include "shaders/<plik>.h"` -> tablica `kSpv_<plik>`.
