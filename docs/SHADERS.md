# Własne shadery i materiały

W Roblox nie da się pisać własnych shaderów. W kaputengin **da się**: materiał to obiekt sceny z kodem GLSL,
który silnik kompiluje w locie (glslang → SPIR-V) i od razu pokazuje w widoku 3D.

Status: **zaimplementowane** – shadery „surface” (+ opcjonalny `vertex`), pełny `fragment()`, parametry
(także osobno dla jednego Partu), tekstury z plików, hot reload kodu i obrazów, przezroczystość, biblioteka
materiałów `.kmat`, strażnik pętli i przetrwanie resetu sterownika (TDR). Zob. też [Ograniczenia](#ograniczenia).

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
5. Właściwości Partu → **Parametry materiału (ten Part)**: wartości tylko dla tego Partu (niebieskie, z `*`);
   PPM → „Jak w materiale”. Ten sam materiał może więc wyglądać inaczej na różnych Partach.
6. Z Lua: `part.material = scene.find("Materialy/Lawa")`, `mat:setParam("Speed", 3)`,
   `part:setParam("Tint", color(1, 0, 0))` (tylko ten Part) – zob. [SCRIPTING.md](SCRIPTING.md).

Materiał jest obiektem sceny (jak skrypt): zapisuje się razem ze sceną, działa cofanie (Ctrl+Z), duplikowanie
i `scene.find` z Lua. Do przenoszenia między projektami służą pliki `.kmat` (niżej: [Biblioteka](#biblioteka-materiałów-kmat)).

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
Numery linii w błędach to linie Twojego kodu. Wektory ruchu dla TAA (docs/ARCHITECTURE.md) biorą tylko ruch Partu,
nie deformację z `vertex()` – przy szybko falujących wierzchołkach smugom zapobiega samo przycinanie historii.

**Parametry** – linia `uniform <typ> Nazwa = wartość; // opis`. Typy: `float`, `int`, `bool`, `vec2`, `vec3`,
`vec4`, `color` (= `vec3`, w edytorze próbnik koloru) oraz `sampler2D` (tekstura). Domyślna wartość z kodu
obowiązuje, dopóki nie ustawisz innej we Właściwościach albo z Lua. Kolejność: wartość Partu > wartość materiału >
wartość z kodu. Linie `uniform` (bez tekstur) zamieniane są na blok UBO set 1 (std140).

**Tekstury** – `uniform sampler2D Cegly = "assets/textures/cegla.png"; // opis` (ścieżka w cudzysłowie, może być
pusta). Najwyżej 8 na materiał. Formaty: PNG, JPG, TGA, BMP. Ścieżka względna jest szukana najpierw względem folderu
sceny (niezapisana scena: katalog roboczy), potem względem katalogu roboczego. Obraz wczytuje się w tle; do tego czasu
(i gdy pliku brak) shader dostaje białą teksturę. Zmiana pliku na dysku odświeża teksturę (sprawdzane co 1 s).
Inny obraz bez zmiany kodu: Właściwości materiału (pole + „...” z listą obrazów projektu) albo
`mat:setParam("Cegly", "plik.png")`. Tekstury są wspólne dla materiału (nie per Part). Próbkowanie: liniowe,
powtarzanie, mipmapy, anizotropia do 8×.

```glsl
uniform sampler2D Cegly = "assets/textures/cegla.png";
uniform float Skala = 2.0;   // metry na kopię tekstury
void surface(inout Surface s) {
    s.albedo *= texture(Cegly, s.tiledUv / Skala).rgb;     // powtarza się zamiast rozciągać
    // albo bez UV, na dowolnym kształcie: triplanar(Cegly, s.worldPos / Skala, s.normal).rgb
}
```

**Pełny fragment** – zamiast (albo oprócz) `surface()` można napisać `vec4 fragment(Surface s)`: zwracany kolor
i krycie idą prosto na ekran, bez oświetlenia i mgły silnika (można je dołożyć: `applyLighting`, `applyFog`).
Jeśli jest też `surface()`, wykona się wcześniej i wypełni `s`.

```glsl
vec4 fragment(Surface s) {     // Hologram (materiał Przezroczysty)
    float rim = 1.0 - abs(dot(s.normal, s.viewDir));
    float lines = step(0.5, fract(s.worldPos.y * 8.0 - time * 2.0));
    return vec4(vec3(0.2, 0.9, 1.0) * (rim + 0.3 * lines), rim * 0.8 + 0.1);
}
```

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
| `localNormal` | vec3 | normalna w przestrzeni obiektu |
| `uv` | vec2 | współrzędne tekstury 0..1 na każdej ścianie (tekstura rozciąga się z rozmiarem Partu) |
| `tiledUv` | vec2 | UV w metrach (rzut na ścianę × rozmiar Partu) – tekstura się powtarza |
| `size` | vec3 | rozmiar Partu w metrach |
| `roughness` | float | chropowatość: 0 = lustro, 1 = mat (domyślnie 0.8) |
| `metallic` | float | 0 = dielektryk (drewno, plastik), 1 = metal (odbicie w kolorze `albedo`) |
| `viewDir` | vec3 | kierunek od powierzchni do kamery |

**Vertex**: `position` (przestrzeń obiektu, −0.5..0.5), `normal`, `uv`.

**Oświetlenie (PBR)**: po `surface()` silnik liczy `shade(albedo, normal, position, roughness, metallic)`: słońce
(GGX) z cieniem, światło nieba (od góry w kolorze nieba, od dołu ciepłe odbite), odbicie nieba zależne od
chropowatości, potem mgła. Obliczenia w przestrzeni liniowej, kolory wejścia/wyjścia jak na ekranie (gamma).
Przykład – złoto: `s.albedo = vec3(1.0, 0.78, 0.34); s.metallic = 1.0; s.roughness = 0.25;` (materiał `Metal`
w bibliotece). W `fragment()` te same klocki są pod ręką: `shade(...)`, `shadowFactor(position, normal)` (1 = słońce,
0 = cień), `skyColor(kierunek)` (np. własne odbicia), `sunColor()`, `toLinear`/`toGamma`,
`kaputPointLights(...)` (lampy z obiektów Light, liniowo) i `kaputBrdf(...)` (BRDF silnika do własnych świateł).

**HDR**: obraz sceny jest w HDR, a na końcu klatki przechodzi przez ekspozycję, bloom i tonemapping ACES. Kolory
w shaderach dalej są „jak na ekranie”, ale mogą przekraczać 1: `s.emissive = s.albedo * 4.0` świeci i daje poświatę.
Zapis wyniku robi szablon przez `kaputOutput(color, alpha)` (zamiana na liniowy HDR) – `fragment()` zwraca zwykły
kolor.

**Normalne z map** (bez tangentów w siatce – baza z pochodnych ekranowych, więc działa na każdym Parcie i przy
`vertex()`): `s.normal = normalMap(Tekstura, uv, s.normal, s.position, siła)` (mapa normalnych OpenGL, zielony =
w górę; brak tekstury = bez zmian), `bumpNormal(s.normal, s.position, wysokośćWMetrach)` (relief z szumu albo jasności
tekstury), `perturbNormal(...)`. Tylko w `surface()`/`fragment()` i poza `if`-ami zależnymi od piksela.

**Kopia sceny (szkło, woda, zniekształcenia)**: w materiale przezroczystym widać to, co już narysowano za obiektem:
`sceneColor(screenUv(s.position) + przesunięcie, rozmycie)`, `sceneDepth(uv)` (odległość do powierzchni za
obiektem, np. do mgły w wodzie), `scenePosition(uv)`, `sceneAvailable()`, odbicia `kaputScreenReflection(...)` (SSR,
gdy włączone w Widok → Grafika). W nieprzezroczystych kopia pochodzi z poprzedniej klatki.

```glsl
// Szkło z załamaniem (materiał przezroczysty)
vec4 fragment(Surface s) {
    vec2 uv = screenUv(s.position) + s.normal.xz * 0.03;
    vec3 behind = sceneColor(uv, 0.1) * vec3(0.85, 0.95, 1.0);
    return vec4(behind + shade(vec3(0.0), s.normal, s.position, 0.05, 0.0), 1.0);
}
```

**Biblioteka**: `time`, `deltaTime`, `hash(vec3)`, `noise(vec2|vec3)`, `fbm(vec3)`, `remap(v, a, b, c, d)`,
`texture(tex, uv)`, `triplanar(tex, p, n)`, `shade(...)`, `shadowFactor(p, n)`, `skyColor(dir)`, `sunColor()`,
`hsv(h, s, v)`, `applyLighting(albedo, normal[, renderPos])` (2 argumenty: stare oświetlenie bez cieni, dla
zgodności), `applyFog(color, renderPos)`, struktura `frame` (`frame.cameraPos`, `frame.sunDir`, `frame.skyFog`,
`frame.time`, `frame.origin`, `frame.shadowMatrices`, `frame.cascadeSplits`, `frame.cascadeTexel`,
`frame.shadowParams`, `frame.viewport`, `frame.clusterGrid`, `frame.clusterDepth`, `frame.cameraForward`,
`frame.invViewProj`, `frame.sceneParams`, `frame.cloudParams`, `frame.cloudOrigin`, `frame.prevViewProj`,
`frame.taaParams`, `frame.envParams`, `frame.windParams` – x = siła wiatru 0..1 ze sceny, np. kołysanie własnych roślin, `frame.foliageParams` – x = przesunięcie próbki cienia drzew ku słońcu w tekselach), `kaputPointLights`, `kaputBrdf`, `kaputOutput`, `normalMap`, `bumpNormal`,
`perturbNormal`, `sceneColor`, `sceneDepth`, `scenePosition`, `screenUv`, `sceneAvailable`,
`kaputScreenReflection`, `kaputClouds` (chmury w kierunku – np. do odbić), `cloudShadow` (wliczony w `shadowFactor`),
`environment(dir, roughness)` i `environmentDiffuse(normal)` (oświetlenie z otoczenia – niebo z chmurami, już wliczone
w `shade`), `environmentAvailable()`
i cały wbudowany GLSL
(`mix`, `smoothstep`, `sin`, `discard`...). Pełny opis: panel Dokumentacja w Kaput Studio (sekcje Shader).

## Biblioteka materiałów (`.kmat`)

Plik `.kmat` to JSON z jednym materiałem: `{"kmat": 1, "name": "Cegla", "source": "...", "params": {...},
"textures": {...}, "transparent": false, "doubleSided": false}` (te same pola co `material` w scenie,
zob. [SCENE_FORMAT.md](SCENE_FORMAT.md)). Ścieżki tekstur zapisują się tak, jak w materiale (względne).

- **Eksport**: Właściwości materiału → „Zapisz w bibliotece” → `materials/<Nazwa>.kmat` obok sceny
  (niezapisana scena: w katalogu roboczym).
- **Import**: panel Wstaw → **Biblioteka materiałów** – pliki z `materials/` projektu oraz wbudowane
  z `assets/materials/`. Kliknięcie dodaje kopię do folderu `Materialy` (z cofaniem) i przypisuje ją zaznaczonemu Partowi.
- Wbudowane: `Cegla`, `Deski` (tekstury z `assets/textures/`), `Hologram` (`fragment()`), `Siatka`, `Lawa`, `Fala`.
  Test `shaderFeatures` kompiluje każdy plik z `assets/materials/` i sprawdza, że jego tekstury istnieją.

## Bezpieczeństwo GPU: pętle i TDR

- **Strażnik pętli**: każda pętla `for`/`while`/`do` w kodzie użytkownika dostaje dodatkowy warunek
  `&& kaputLoop()` – licznik przerywa pętle po 8192 obrotach na jedno wywołanie shadera (`kLoopBudget`).
  Pętla bez końca nie zawiesza więc GPU. Komentarze i numery linii się nie zmieniają (`guardLoops`, test `shaderFeatures`).
- **Utrata urządzenia** (reset sterownika, `VK_ERROR_DEVICE_LOST` – np. bardzo ciężki shader): `vk::fail` rzuca
  `vk::DeviceLostError`, `Engine::run` łapie go i odtwarza renderer: `Application::onDeviceLost` → zwolnienie
  zasobów ImGui → nowy `Renderer` (urządzenie, swapchain) → odtworzenie ImGui → `onDeviceRestored`. Scena i stan
  edytora zostają. Po 3 utratach w ciągu 60 s silnik się poddaje.
- Edytor przy utracie wyłącza **podejrzane materiały**: te, których pipeline zbudowano w ciągu ostatnich 15 s
  (gdy takich nie ma – wszystkie). Rysują się zwykłym oświetleniem, a Konsola pokazuje
  `[Shader] Nazwa: wylaczony po utracie GPU`. Zmiana kodu materiału zdejmuje blokadę.
- Test ręczny: menu **Test → Symuluj utratę GPU (TDR)** (`Renderer::simulateDeviceLost`).

## Kontrakt shadera (stabilne API)

| Zasób | Gdzie | Zawartość |
|---|---|---|
| set 0, binding 0 | `engine/shaders/common/frame.glsl` → `frame` | `viewProj`, `cameraPos`, `sunDir`, `skyFog`, `time` (x = s, y = dt), `origin`, `shadowMatrices[4]`, `cascadeSplits`, `cascadeTexel`, `shadowParams`, `viewport`, `clusterGrid`, `clusterDepth`, `cameraForward`, `invViewProj`, `sceneParams`, `cloudParams`, `cloudOrigin`, `prevViewProj`, `taaParams`, `envParams`, `windParams`, `foliageParams` |
| set 0, binding 1 | `kaputShadowMap` | mapa cieni słońca (`sampler2DArrayShadow`): pula stron wirtualnej mapy (jedna warstwa) albo kaskady (warstwa = kaskada) – używaj **tylko** przez `shadowFactor` |
| set 0, binding 2–4 | SSBO świateł | lampy (`KaputLight`), klastry (offset, liczba), lista indeksów – używaj przez `kaputPointLights` |
| set 0, binding 5–6 | `kaputSceneColor`, `kaputSceneDepth` | kopia sceny przed przezroczystymi: kolor HDR z mipmapami i głębia reverse-Z – używaj przez `sceneColor` / `sceneDepth` |
| set 0, binding 7–8 | `kaputEnvSpecular`, `kaputEnvIrradiance` | oświetlenie z otoczenia (IBL): cubemapa odbić z mipami wg chropowatości i światło rozproszone – używaj przez `environment` / `environmentDiffuse` |
| set 0, binding 10 | `kaputPages` | strony wirtualnej mapy cieni (tylko odczyt, dane wewnętrzne) – używaj przez `shadowFactor` |
| wyjście | location 0 | obraz HDR (RGBA16F, liniowy) – zapis przez `kaputOutput` |
| set 1, binding 0 | generowany z `uniform`-ów materiału | parametry (UBO **dynamiczny**, std140: wspólny bufor klatki, blok na materiał + blok na Part z własnymi wartościami) |
| set 1, binding 1–8 | `uniform sampler2D` (kolejno) | tekstury materiału (`COMBINED_IMAGE_SAMPLER`, nieużyte = biała 1×1) |
| push constants | ≤ 128 B | `mat4 model` + `vec4 color` (80 B) |
| wejścia wierzchołka | `geometry::Vertex` | `position` (location 0), `normal` (location 1), `uv` (location 2) (później: tangent) |

`frame.shadowParams.x`: 0 = bez cieni, 1 = kaskady, 2 = wirtualna mapa cieni (domyślnie). `shadowMatrices`, `cascadeSplits`
i `cascadeTexel` opisują mapę cieni tylko przy wartości 1; `shadowFactor(pos, normal)` działa zawsze.

Zasady zgodności: pola w `FrameUniforms` / `frame.glsl` tylko **dopisujemy na końcu** (pilnuje tego
`static_assert` w `Renderer.h`); numery setów się nie zmieniają; nowe dane wierzchołka dostają nowe `location`.
`frame.glsl` jest wbudowywany w silnik (`kaput_embed_text`), więc shadery użytkownika widzą dokładnie ten sam plik.

## Jak to działa technicznie

- `kaput/shader/ShaderCompiler.h` – `compileGlsl(stage, source)`: glslang jako biblioteka (Vulkan 1.3, SPIR-V 1.6),
  błędy jako `{linia, komunikat}`.
- `kaput/shader/SurfaceShader.h` – `parseSurfaceShader` (parametry, offsety std140), `generateSurfaceShader`
  (szablon + `#line`, żeby numery linii zgadzały się z kodem użytkownika; z etapu wierzchołka usuwany jest
  `surface()`, z fragmentu `vertex()`), `compileSurfaceShader`, `packParams`. Bez Vulkan – testowane w `tests/`.
- Scena: `MaterialComponent { source, params, textures, transparent, doubleSided }` (klasa `Material`),
  `PartComponent::material` (UUID, 0 = brak) i `PartComponent::materialParams` (wartości tylko dla Partu).
  Format: [SCENE_FORMAT.md](SCENE_FORMAT.md).
- `TextureCache` (`render/TextureCache.cpp`, własność `MeshRenderer`): dekodowanie obrazów (`core/Image`, stb_image)
  w wątkach `JobSystem`, wysyłanie na GPU w wątku głównym (staging + mipmapy blitem), nowa wersja używana od
  następnej klatki; hot reload po dacie modyfikacji; tekstury nieużywane przez 600 klatek są zwalniane.
- `MeshRenderer` (`render/MeshRenderer.cpp`): co klatkę porównuje hash kodu każdego materiału; po zmianie kompiluje
  w wątku `JobSystem`, a pipeline tworzy w wątku głównym, gdy kompilacja się skończy (stary pipeline do zwolnienia
  przez `deferDestroy`). Parametry pakowane co klatkę do zmapowanego bufora danej klatki (blok materiału, a dla
Partu z własnymi wartościami – osobny blok, wybierany dynamicznym offsetem). Rysowanie: najpierw
  nieprzezroczyste pogrupowane wg materiału, potem przezroczyste od najdalszych.
- Edytor sprawdza kod osobno (`std::async`) tylko po to, żeby pokazać błędy w liniach; renderer kompiluje sam.
- **Wirtualna geometria** (1.8b): materiał bez `vertex()` kompiluje się też w wariancie klastrowym
  (`generateClusterSurfaceShader`, `CompiledSurface::clusterFragment`). Party z nim (materiał
  nieprzezroczysty) są rysowane klastrami: fragment czyta piksel z bufora widoczności i
  odtwarza wejścia `Surface` z trójkąta (`position`, `normal`, `uv`, `localPos`, `localNormal`, `size`, `tiledUv`),
  makro `KAPUT_CLUSTER` = 1. Kod użytkownika jest ten sam; błąd w wariancie klastrowym (błąd szablonu) daje tylko
  ostrzeżenie i rysowanie klasyczne. Wartości parametrów per Part (1.8d) też działają w klastrach – parametry są
  tam zmiennymi globalnymi wczytanymi na początku `main()` (blok Partu albo materiału); blok materiału do 256 B.

## Ograniczenia

- **Bezpieczeństwo GPU**: shader nie ma pełnej piaskownicy jak Lua. Pętle są ograniczone, a reset sterownika
  silnik przeżywa (zob. wyżej), ale bardzo ciężki shader nadal może przyciąć system na chwilę. Shadery z cudzych
  projektów traktuj jak niezaufany kod.
- Tekstury są wspólne dla materiału (wartości liczbowe mogą być per Part). Brak tangentów (normal mapy: później),
  tekstury w przestrzeni gamma (swapchain UNORM).
- `vertex()` zmienia tylko wygląd – kolizje (Jolt) i cień liczą się z niezdeformowanego kształtu.
- Materiały przezroczyste nie rzucają cienia (ale go dostają).
- W klastrach `dFdx`/`dFdy` (np. `normalMap`, `bumpNormal`) na krawędziach trójkątów mogą liczyć się z sąsiedniego
  trójkąta albo innego materiału – możliwe pojedyncze jaśniejsze piksele na krawędziach brył.

## Czego pilnujemy (żeby nie zamknąć sobie drogi)

- Dane wspólne dla shaderów idą przez `FrameUniforms` (set 0), nie przez stałe wpisane w shadery.
- Dane per obiekt – push constants (budżet 128 B); set 1 należy do materiałów.
- Kod sceny (`kaput_core`) nie wie nic o pipeline'ach – Part opisuje *co* narysować, renderer decyduje *jak*.
- Nowe shadery silnika używają `#include "common/frame.glsl"` – ten sam plik dostają shadery użytkownika.
