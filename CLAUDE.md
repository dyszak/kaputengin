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
- Generowanie chunków działa w wątkach `JobSystem`; wywołania OpenGL tylko w wątku głównym.
- Funkcje OpenGL: `kaput::gl::Nazwa(...)`, nowe dopisuje się do `KAPUT_GL_FUNCTIONS` w `render/GL.h`.
