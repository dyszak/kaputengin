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
6. Jeśli komponent zmienia wygląd lub położenie Partu: zapis przez `Entity::get<T>()` trafia do dziennika zmian
   sceny tylko dla Transform/Part/Hierarchy – dla nowego typu dopisz go w `Entity::get` (Scene.h) albo wołaj
   `scene.touch(handle)`; inaczej renderer zauważy zmianę dopiero sprawdzaniem kroczącym (`untrackedChanges`).

## Nowy shader

1. Plik `engine/shaders/<nazwa>.vert|frag` (wspólne rzeczy: `#include "common/frame.glsl"`).
2. Dopisz go w `kaput_compile_shaders(...)` w `engine/CMakeLists.txt`.
3. W C++: `#include "shaders/<nazwa>.vert.h"` → tablica `kSpv_<nazwa>_vert`; pipeline przez `vk::GraphicsPipelineDesc`.
   Pipeline głównego przebiegu: `colorFormat = renderer.sceneColorFormat()` (HDR), kolor zapisuj przez
   `kaputOutput(color, alpha)`, `desc.samples = renderer.sampleCount()` i przebudowa, gdy MSAA się zmieni
   (wzór: `TerrainRenderer::render`). Do mapy cieni: bez fragment shadera, `colorFormat` = UNDEFINED,
   `depthFormat = renderer.shadowFormat()`, ujemny depth bias (reverse-Z), `depthClamp`.
   Wirtualna mapa cieni (domyślna) nie używa tego przebiegu: obiekt musi też trafić do stron – wzór `shadow_page_mesh.comp/.vert`
   (wybór stron) i zgłaszanie zmian do `ShadowDirtyBoxes`; zob. ARCHITECTURE.md, „Cienie: wirtualna mapa cieni”.
4. Układ: set 0 = `Renderer::frameSetLayout()` (uniformy klatki, mapa cieni, światła, kopia sceny), set 1 zarezerwowany dla materiałów,
   dane per obiekt w push constants (≤ 128 B).
5. Nowe dane klatki: pole na **końcu** `FrameUniforms` i bloku `FrameData` w `frame.glsl` (popraw `static_assert`).
   To kontrakt także dla shaderów użytkownika (materiałów) – zob. [SHADERS.md](SHADERS.md).
6. Nowa funkcja / pole dla shaderów użytkownika: biblioteka w `engine/src/shader/SurfaceShader.cpp` (`kLibrary`)
   + wpis w `engine/src/scripting/ShaderDocs.cpp` (dokumentacja i podpowiedzi) + [SHADERS.md](SHADERS.md).
7. Kosztowna technika: pole w `GraphicsSettings` (i wartości w presetach), żeby dało się ją wyłączyć na słabym sprzęcie.

## Nowy panel edytora

1. Deklaracja `void drawX(EditorContext&, bool* open)` i tytuł okna w `editor/src/panels/Panels.h`
   (`"Polska nazwa###StałeId"` – id nie zmienia się po przetłumaczeniu).
2. Plik `editor/src/panels/X.cpp`, wpis w `editor/CMakeLists.txt`.
3. Wywołanie w `EditorApp::onGui`, flaga widoczności w `PanelVisibility`, pozycja w menu Widok
   i (opcjonalnie) miejsce w `EditorApp::buildDefaultLayout`.
4. Każda zmiana sceny: najpierw `ctx.beginEdit()`.

## Nowe API Lua

API jest własne (Kaput Lua API, opis w [SCRIPTING.md](SCRIPTING.md)): nazwy `lowerCamelCase`, właściwości
jako zwykłe pola, zdarzenia przez `:on("nazwa", fn)`, wartości `vec3` / `quat` / `color`. Nie kopiujemy nazw
z Roblox – lepiej krótko i spójnie. Wszystko w `engine/src/scripting/ScriptEngine.cpp`:

1. Nowe pole obiektu: odczyt w `getField`, zapis w `setField` (sprawdź klasę obiektu; pola tylko do odczytu
   zgłaszają błąd przy zapisie). Pole zapisywalne działa od razu w `scene.create(klasa, {pole = ...})`
   i `:clone{...}` (przez `applyProps`).
2. Nowa metoda obiektu: funkcja `int objX(lua_State*)` + wpis w `objectMethods()`.
3. Nowa funkcja modułu (`scene`, `input`, `log`…) albo globalna: rejestracja w konstruktorze `ScriptEngine`.
   Nowy typ wartości: metatabela przez `registerType`.
4. Nowe zdarzenie: wartość w `Connection::EventKind`, obsługa w `:on` i miejsce w kolejności klatki
   (`ScriptEngine::update` / `fireContacts`).
5. Błędy zgłaszaj przez `luaL_error` – Lua jest kompilowana jako C++, więc to wyjątek i destruktory się wykonają.
6. Dostęp do fizyki: `impl(L).physics` (może być `nullptr` – wtedy pole ma działać bez fizyki albo zgłosić
   czytelny błąd).
7. Test w `tests/engine_tests.cpp` (`luaScripts`, `luaPhysics`, `deleteDuringPlay`).
8. Dokumentacja w trzech miejscach naraz: [SCRIPTING.md](SCRIPTING.md), definicje typów
   [api/kaput.lua](api/kaput.lua) i wpis w `engine/src/scripting/ApiDocs.cpp` (sygnatura, opis, przykład, typ wyniku –
   z niego korzystają podpowiedzi, dymki i zakładka Dokumentacja API). Test `apiDocs` sprawdza, że każdy wpis
   istnieje w Lua i że moduły nie mają nieopisanych funkcji.

## Testy

`tests/engine_tests.cpp` – prosty runner bez zależności: funkcja testu + wpis w tablicy w `main()`,
asercje `CHECK(...)`. Uruchamianie: `ctest --preset mingw-release` (albo bezpośrednio `kaput_tests.exe`).
