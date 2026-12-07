# Własne shadery i materiały

W Roblox nie da się pisać własnych shaderów. W kaputengin **da się**: materiał to obiekt sceny z kodem GLSL,
który silnik kompiluje w locie (glslang → SPIR-V) i od razu pokazuje w widoku 3D.

Status: **zaimplementowane** – shadery „surface” (+ opcjonalny `vertex`), parametry, hot reload, przezroczystość.
Jeszcze nie ma: tekstur, parametrów per Part, pełnych shaderów (własny cały fragment), odporności na TDR
(zob. [Ograniczenia](#ograniczenia)).

## Jak tego używać

1. Panel **Wstaw → Materiał** (albo we Właściwościach Partu: Materiał → „+ Nowy materiał...”).
   Materiał trafia do folderu `Materialy` w Workspace; zaznaczony Part od razu go dostaje.
2. Otwiera się zakładka z kodem (ten sam edytor co dla skryptów: kolorowanie GLSL, podpowiedzi `s.`,
   Ctrl+klik / F1 → dokumentacja). Kod kompiluje się w tle po chwili bez pisania; błędy są zaznaczone w liniach,
   a widok 3D przełącza się na nową wersję, gdy tylko się skompiluje (**hot reload**). Przy błędzie obiekt rysuje
   się poprzednią poprawną wersją (albo zwykłym oświetleniem), a w Konsoli pojawia się
   `[Shader] Nazwa:linia: komunikat` – kliknięcie przenosi do kodu.
3. Właściwości materiału: wartości parametrów (linie `uniform`), **Przezroczysty**, **Dwustronny**.
   PPM na polu parametru → „Przywróć wartość z kodu”.
4. Właściwości Partu → **Materiał**: wybór materiału (jeden materiał może mieć wiele Partów).
5. Z Lua: `part.material = scene.find("Materialy/Lawa")`, `mat:setParam("Speed", 3)` – zob. [SCRIPTING.md](SCRIPTING.md).

Dlaczego materiał jest obiektem sceny, a nie plikiem `.kmat`, jak planowaliśmy? Tak samo jak skrypty: zapisuje się
razem ze sceną, działa cofanie (Ctrl+Z), duplikowanie i `scene.find` z Lua, a gra nie potrzebuje osobnych plików.
Pliki/biblioteki materiałów można dodać później jako import/eksport.

## Shader „surface”

```glsl
// Lawa: płynący szum i świecenie.
uniform color Hot = color(1.0, 0.55, 0.1);    // najgorętsze miejsca  (komentarz = podpowiedź we Właściwościach)
uniform color Cold = color(0.22, 0.05, 0.02);
uniform float Speed = 0.25;
uniform float Scale = 3.0;

void surface(inout Surface s) {
    float n = fbm(s.localPos * Scale + vec3(0.0, time * Speed, 0.0));
    float heat = smoothstep(0.42, 0.72, n);
    s.albedo = mix(Cold, Hot, heat);
    s.emissive = Hot * heat * 1.6;
}

void vertex(inout Vertex v) {   // opcjonalnie: deformacja w przestrzeni obiektu (-0.5..0.5)
    v.position.xz *= 1.0 + 0.1 * sin(v.position.y * 9.0 - time * 3.0);
}
```

Użytkownik pisze tylko te funkcje; silnik dokleja wejścia wierzchołka, `frame`, push constants, oświetlenie i mgłę.
Numery linii w błędach to linie Twojego kodu.

**Parametry** – linia `uniform <typ> Nazwa = wartość; // opis`. Typy: `float`, `int`, `bool`, `vec2`, `vec3`,
`vec4`, `color` (= `vec3`, w edytorze próbnik koloru). Domyślna wartość z kodu obowiązuje, dopóki nie ustawisz innej
we Właściwościach albo z Lua. Linie `uniform` zamieniane są na blok UBO set 1 (std140).

**Surface** (wejście: kolor Partu i geometria, wyjście: kolor):

| Pole | Typ | Znaczenie |
|---|---|---|
| `albedo` | vec3 | kolor bazowy (na starcie: kolor Partu) |
| `alpha` | float | krycie 0–1 (działa, gdy materiał jest Przezroczysty) |
| `emissive` | vec3 | światło własne, dodawane po oświetleniu |
| `normal` | vec3 | normalna w świecie (można zaburzać) |
| `position` | vec3 | pozycja względem floating origin (dokładna) |
| `worldPos` | vec3 | pozycja w świecie (float – daleko od 0 traci dokładność) |
| `localPos` | vec3 | pozycja w przestrzeni obiektu (−0.5..0.5) – wzory „przyklejone” do Partu |
| `viewDir` | vec3 | kierunek od powierzchni do kamery |

**Vertex**: `position` (przestrzeń obiektu, −0.5..0.5), `normal`.

**Biblioteka**: `time`, `deltaTime`, `hash(vec3)`, `noise(vec2|vec3)`, `fbm(vec3)`, `remap(v, a, b, c, d)`,
`hsv(h, s, v)`, `applyLighting(albedo, normal)`, `applyFog(color, renderPos)`, struktura `frame`
(`frame.cameraPos`, `frame.sunDir`, `frame.skyFog`, `frame.time`, `frame.origin`) i cały wbudowany GLSL
(`mix`, `smoothstep`, `sin`, `discard`...). Pełny opis: panel Dokumentacja w Kaput Studio (sekcje Shader).

## Kontrakt shadera (stabilne API)

| Zasób | Gdzie | Zawartość |
|---|---|---|
| set 0, binding 0 | `engine/shaders/common/frame.glsl` → `frame` | `viewProj`, `cameraPos`, `sunDir`, `skyFog`, `time` (x = s, y = dt), `origin` |
| set 1, binding 0 | generowany z `uniform`-ów materiału | parametry materiału (UBO, std140, osobny bufor na klatkę w locie) |
| set 1, binding 1+ | (później) | tekstury materiału |
| push constants | ≤ 128 B | `mat4 model` + `vec4 color` (80 B) |
| wejścia wierzchołka | `geometry::Vertex` | `position` (location 0), `normal` (location 1) (później: uv, tangent) |

Zasady zgodności: pola w `FrameUniforms` / `frame.glsl` tylko **dopisujemy na końcu** (pilnuje tego
`static_assert` w `Renderer.h`); numery setów się nie zmieniają; nowe dane wierzchołka dostają nowe `location`.
`frame.glsl` jest wbudowywany w silnik (`kaput_embed_text`), więc shadery użytkownika widzą dokładnie ten sam plik.

## Jak to działa technicznie

- `kaput/shader/ShaderCompiler.h` – `compileGlsl(stage, source)`: glslang jako biblioteka (Vulkan 1.3, SPIR-V 1.6),
  błędy jako `{linia, komunikat}`.
- `kaput/shader/SurfaceShader.h` – `parseSurfaceShader` (parametry, offsety std140), `generateSurfaceShader`
  (szablon + `#line`, żeby numery linii zgadzały się z kodem użytkownika; z etapu wierzchołka usuwany jest
  `surface()`, z fragmentu `vertex()`), `compileSurfaceShader`, `packParams`. Bez Vulkan – testowane w `tests/`.
- Scena: `MaterialComponent { source, params, transparent, doubleSided }` (klasa `Material`),
  `PartComponent::material` (UUID, 0 = brak). Format: [SCENE_FORMAT.md](SCENE_FORMAT.md).
- `MeshRenderer` (`render/MeshRenderer.cpp`): co klatkę porównuje hash kodu każdego materiału; po zmianie kompiluje
  w wątku `JobSystem`, a pipeline tworzy w wątku głównym, gdy kompilacja się skończy (stary pipeline do zwolnienia
  przez `deferDestroy`). Parametry pakowane co klatkę do zmapowanego UBO danej klatki. Rysowanie: najpierw
  nieprzezroczyste pogrupowane wg materiału, potem przezroczyste od najdalszych.
- Edytor sprawdza kod osobno (`std::async`) tylko po to, żeby pokazać błędy w liniach; renderer kompiluje sam.

## Ograniczenia

- **Bezpieczeństwo GPU**: shader nie ma piaskownicy jak Lua. Pętla bez końca może wywołać reset sterownika
  (TDR → `VK_ERROR_DEVICE_LOST`); renderer jeszcze tego nie przeżywa. Shadery z cudzych projektów traktuj jak
  niezaufany kod.
- Brak tekstur i UV (geometria ma tylko pozycję i normalną) – wzory liczymy proceduralnie (`noise`, `fbm`).
- Parametry są wspólne dla wszystkich Partów z tym materiałem (per Part: tylko kolor → `s.albedo`).
- `vertex()` zmienia tylko wygląd – kolizje (Jolt) liczą się z niezdeformowanego kształtu.
- Brak cieni (silnik ich jeszcze nie ma) – gdy będą, shader „surface” dostanie je automatycznie.

## Czego pilnujemy (żeby nie zamknąć sobie drogi)

- Dane wspólne dla shaderów idą przez `FrameUniforms` (set 0), nie przez stałe wpisane w shadery.
- Dane per obiekt – push constants (budżet 128 B); set 1 należy do materiałów.
- Kod sceny (`kaput_core`) nie wie nic o pipeline'ach – Part opisuje *co* narysować, renderer decyduje *jak*.
- Nowe shadery silnika używają `#include "common/frame.glsl"` – ten sam plik dostają shadery użytkownika.
