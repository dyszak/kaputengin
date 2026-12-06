# Jak rozwijać kaputengin

## Zasady

- Najpierw lokalnie, potem `git push origin main` (zob. `CLAUDE.md`).
- **Przed commitem**: build bez ostrzeżeń (`-Wall -Wextra -Wpedantic -Wshadow` / `/W4`) i zielone `ctest`.
- C++20, nazwy: `PascalCase` typy, `camelCase` funkcje i zmienne, `m_` pola klas, `k` stałe.
- Logika bez GPU idzie do `kaput_core` i ma test w `tests/engine_tests.cpp`.
- Zasoby GPU zwalniaj przez `Renderer::destroyBuffer` / `deferDestroy`.
- Komentarze po polsku bez znaków diakrytycznych w kodzie; UI i dokumentacja z pełnymi polskimi znakami (pliki UTF-8).

## Gdzie co dodać

| Chcę dodać… | Gdzie |
|---|---|
| typ matematyczny, algorytm | `engine/include/kaput/math/` + `engine/src/math/` → `kaput_core` |
| nowy kształt (prymityw) | `geometry/Primitives.*` (enum + `kPrimitiveNames` + `makeX`), raycast w `Scene::raycast` |
| komponent sceny | patrz niżej |
| shader | patrz niżej |
| panel edytora | patrz niżej |
| przykładową grę | `samples/<nazwa>/` + `add_subdirectory` w `samples/CMakeLists.txt` |

Nowy plik `.cpp` silnika dopisz do odpowiedniej listy w `engine/CMakeLists.txt`
(`kaput_core` – bez grafiki, `kaput` – reszta).

## Nowy komponent sceny

1. Struktura w `engine/include/kaput/scene/Components.h`.
2. Zapis/odczyt w `engine/src/scene/SceneSerializer.cpp` (pole opcjonalne, wartości domyślne) i opis w `docs/SCENE_FORMAT.md`.
3. Kopiowanie w `Scene::duplicateRecursive` (pamiętaj: kopia wartości przed `emplace`).
4. Edycja w `editor/src/panels/Properties.cpp` (każde pole: `trackEdit(ctx)` po widgecie → działa cofanie).
5. Test zapisu/odczytu w `tests/engine_tests.cpp`.

## Nowy shader

1. Plik `engine/shaders/<nazwa>.vert|frag` (wspólne rzeczy: `#include "common/frame.glsl"`).
2. Dopisz go w `kaput_compile_shaders(...)` w `engine/CMakeLists.txt`.
3. W C++: `#include "shaders/<nazwa>.vert.h"` → tablica `kSpv_<nazwa>_vert`; pipeline przez `vk::GraphicsPipelineDesc`.
4. Układ: set 0 = `Renderer::frameSetLayout()` (uniformy klatki), set 1 zarezerwowany dla materiałów,
   dane per obiekt w push constants (≤ 128 B).
5. Nowe dane klatki: pole na **końcu** `FrameUniforms` i bloku `FrameData` w `frame.glsl` (popraw `static_assert`).
   To kontrakt także dla przyszłych shaderów użytkownika – zob. [SHADERS.md](SHADERS.md).

## Nowy panel edytora

1. Deklaracja `void drawX(EditorContext&, bool* open)` i tytuł okna w `editor/src/panels/Panels.h`
   (`"Polska nazwa###StałeId"` – id nie zmienia się po przetłumaczeniu).
2. Plik `editor/src/panels/X.cpp`, wpis w `editor/CMakeLists.txt`.
3. Wywołanie w `EditorApp::onGui`, flaga widoczności w `PanelVisibility`, pozycja w menu Widok
   i (opcjonalnie) miejsce w `EditorApp::buildDefaultLayout`.
4. Każda zmiana sceny: najpierw `ctx.beginEdit()`.

## Nowe API Lua

Wszystko w `engine/src/scripting/ScriptEngine.cpp`:

1. Nowe pole obiektu: odczyt w `instIndex`, zapis w `instNewIndex` (sprawdź klasę obiektu).
2. Nowa metoda obiektu: funkcja `int instX(lua_State*)` + wpis w tablicy metod na początku `instIndex`.
3. Nowa globalna/serwis: rejestracja w konstruktorze `ScriptEngine` (i w `game:GetService`, jeśli to serwis).
4. Błędy zgłaszaj przez `luaL_error` – Lua jest kompilowana jako C++, więc to wyjątek i destruktory się wykonają.
5. Test w `tests/engine_tests.cpp` (`luaScripts`, `luaPhysics`) i opis w `docs/SCRIPTING.md`.
6. Dostęp do fizyki: `impl(L).physics` (może być `nullptr` – wtedy pole ma działać bez fizyki).

Trzymaj nazwy jak w Roblox (`PascalCase` pól, `:Metody()`), żeby skrypty dało się łatwo przenosić.

## Testy

`tests/engine_tests.cpp` – prosty runner bez zależności: funkcja testu + wpis w tablicy w `main()`,
asercje `CHECK(...)`. Uruchamianie: `ctest --preset mingw-release` (albo bezpośrednio `kaput_tests.exe`).
