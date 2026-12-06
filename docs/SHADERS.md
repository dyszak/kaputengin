# Własne shadery użytkownika (projekt)

W Roblox nie da się pisać własnych shaderów. W kaputengin **ma się dać** – ten dokument opisuje docelowe
rozwiązanie i zasady, których pilnujemy już teraz, żeby później nie trzeba było przebudowywać silnika.

Status: **zaprojektowane, przygotowane w kodzie, jeszcze niezaimplementowane** (zob. [ROADMAP.md](ROADMAP.md)).

## Jak to będzie wyglądać dla użytkownika

1. W panelu Wstaw → **Materiał** powstaje plik `materials/lawa.kmat` + `shaders/lawa.kshader`.
2. W edytorze kodu (ten sam co dla skryptów) piszesz funkcję powierzchni w GLSL:

```glsl
// shaders/lawa.kshader - shader "powierzchniowy": silnik dokleja oświetlenie, mgłę, cienie.
uniform float Speed = 1.0;        // parametr materiału -> pole w panelu Właściwości
uniform vec3  HotColor = vec3(1.0, 0.4, 0.05);

void surface(inout Surface s) {
    float wave = sin(s.worldPos.x * 0.5 + frame.time.x * Speed) * 0.5 + 0.5;
    s.albedo   = mix(s.albedo, HotColor, wave);
    s.emissive = HotColor * wave * 2.0;
}
```

3. W Właściwościach Partu wybierasz **Materiał**; parametry (`Speed`, `HotColor`) pojawiają się jako pola.
4. Zapis pliku = natychmiastowy podgląd (hot reload); błąd kompilacji z numerem linii trafia do Konsoli,
   a obiekt rysuje się do tego czasu poprzednią wersją shadera.
5. Z Lua: `part.Material = "materials/lawa.kmat"`, `part:SetShaderParam("Speed", 3)`.

Dwa poziomy:

| Poziom | Co pisze użytkownik | Dla kogo |
|---|---|---|
| **Surface** (domyślny) | tylko `void surface(inout Surface s)` | 95% przypadków; przeżywa zmiany renderera (cienie, PBR) |
| **Pełny** | własny `vertex()` i/lub cały fragment shader | efekty specjalne: deformacje, woda, hologramy |

## Kontrakt shadera (stabilne API)

| Zasób | Gdzie | Zawartość |
|---|---|---|
| set 0, binding 0 | `shaders/common/frame.glsl` → `frame` | `viewProj`, `cameraPos`, `sunDir`, `skyFog`, `time` (x = s, y = dt) |
| set 1, binding 0 | generowany z `uniform`-ów materiału | parametry materiału (UBO, std140) |
| set 1, binding 1+ | (później) | tekstury materiału |
| push constants | ≤ 128 B | `mat4 model` + `vec4 color` (dziś 80 B) |
| wejścia wierzchołka | `geometry::Vertex` | `position`, `normal` (później: uv, tangent) |

Zasady zgodności: pola w `FrameUniforms` / `frame.glsl` tylko **dopisujemy na końcu** (pilnuje tego
`static_assert` w `Renderer.h`); numery setów się nie zmieniają; nowe dane wierzchołka dostają nowe `location`.

## Jak to zrobimy technicznie

1. **Kompilacja w locie**: glslang jest już budowany ze źródeł (używamy go do shaderów silnika). Podłączymy jego
   bibliotekę do `kaput` i dodamy `ShaderCompiler` (GLSL → SPIR-V, własny `#include` dla `kaput/*.glsl`),
   z pamięcią podręczną SPIR-V na dysku (klucz = hash źródła + wersja kontraktu).
2. **Generowanie shadera**: kod użytkownika jest wstawiany do szablonu (`templates/surface.vert|frag`), a lista
   `uniform`-ów zamieniana na blok UBO set 1 (to też daje listę pól do Właściwości). Odbicie (reflection) z SPIR-V
   weryfikuje, że shader trzyma się kontraktu.
3. **Materiał** (`*.kmat`, JSON): ścieżka shadera, wartości parametrów, stan renderowania (blend, cull,
   zapis głębi). `PartComponent` dostanie opcjonalne pole `material` – format sceny pozostaje zgodny wstecz
   (brak pola = domyślny materiał, czyli dzisiejszy `mesh.vert/frag`).
4. **Renderer**: `MeshRenderer` zamiast jednego pipeline'u będzie grupował Party wg materiału
   (cache pipeline'ów wg shader + stan + format wierzchołka). Dzisiejszy shader `mesh` stanie się
   „materiałem domyślnym”, napisanym tym samym mechanizmem.
5. **Bezpieczeństwo**: shader działa na GPU, nie ma tu piaskownicy jak w Lua. Pętla bez końca może
   wywołać reset sterownika (TDR → `VK_ERROR_DEVICE_LOST`). Renderer musi to przeżyć: zgłosić błąd, wyłączyć
   materiał i odtworzyć urządzenie. Shadery z cudzych projektów oznaczamy jako niezaufane.

## Czego pilnujemy już teraz (żeby nie zamknąć sobie drogi)

- Dane wspólne dla shaderów idą przez `FrameUniforms` (set 0), nie przez stałe wpisane w shadery.
- Dane per obiekt – push constants (budżet 128 B); set 1 jest **zarezerwowany dla materiałów**.
- Kod sceny (`kaput_core`) nie wie nic o pipeline'ach – Part opisuje *co* narysować, renderer decyduje *jak*.
- Nowe shadery silnika używają `#include "common/frame.glsl"` – ten sam include dostaną shadery użytkownika.
