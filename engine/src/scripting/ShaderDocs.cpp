// Shadery materialow w edytorze kodu: leksyka GLSL, dokumentacja (Surface, frame, funkcje), podpowiedzi.
// Opis kontraktu: docs/SHADERS.md, generator: engine/src/shader/SurfaceShader.cpp.

#include "kaput/scripting/ApiDocs.h"
#include "kaput/scripting/LuaLexer.h"
#include "kaput/shader/SurfaceShader.h"

#include "CompletionUtil.h"

#include <algorithm>
#include <array>
#include <set>
#include <string>

namespace kaput::scripting {
namespace {

using K = ApiKind;

// clang-format off
const ApiEntry kShaderEntries[] = {
    // --- punkty wejscia i struktury ---
    {"glsl", "surface", K::Function, "", "", "void surface(inout Surface s)",
     "Wymagana funkcja materiału: ustala wygląd powierzchni w każdym pikselu.",
     "Silnik wypełnia Surface (kolor Partu, normalna, pozycje), wywołuje surface(s), a potem dokłada "
     "oświetlenie i mgłę. Zmieniasz tylko to, co potrzebne.\n\n"
     "void surface(inout Surface s) {\n    float pas = step(0.5, fract(s.localPos.y * 4.0));\n"
     "    s.albedo = mix(s.albedo, vec3(1.0), pas);\n}"},
    {"glsl", "vertex", K::Function, "", "", "void vertex(inout Vertex v)",
     "Opcjonalna funkcja: przesuwa wierzchołki w przestrzeni obiektu (falowanie, deformacje).",
     "Kod surface() nie trafia do etapu wierzchołków, więc można w nim używać discard.\n\n"
     "void vertex(inout Vertex v) {\n    v.position.y += sin(time * 2.0 + v.position.x * 4.0) * 0.05;\n}"},
    {"glsl", "fragment", K::Function, "", "vec4", "vec4 fragment(Surface s)",
     "Opcjonalna funkcja: pełna kontrola koloru piksela (zamiast oświetlenia i mgły silnika).",
     "Gdy jest fragment(), surface() nie jest wymagane (jeśli jest, wykona się wcześniej). Zwracasz kolor "
     "i krycie (a działa w materiale przezroczystym). Oświetlenie silnika możesz dołożyć sam: "
     "applyLighting(...) i applyFog(...).\n\n"
     "vec4 fragment(Surface s) {\n    float rim = 1.0 - abs(dot(s.normal, s.viewDir));\n"
     "    return vec4(vec3(0.2, 0.9, 1.0) * rim, rim);\n}"},
    {"glsl", "uniform", K::Keyword, "", "", "uniform <typ> Nazwa = wartosc;   // opis",
     "Parametr materiału: pole w panelu Właściwości i material:setParam w Lua.",
     "Typy: float, int, bool, vec2, vec3, vec4, color (vec3 z próbnikiem koloru) oraz sampler2D (tekstura, "
     "ścieżka w cudzysłowie). Komentarz na końcu linii jest podpowiedzią w Właściwościach. Jeden parametr na "
     "linię. Wartości można też ustawić osobno dla jednego Partu (part:setParam).\n\n"
     "uniform float Speed = 1.0;              // szybkość\nuniform color Tint = color(0.2, 0.6, 1.0);\n"
     "uniform bool Pulse = true;\nuniform sampler2D Cegly = \"assets/textures/cegla.png\";"},
    {"glsl", "sampler2D", K::Keyword, "", "", "uniform sampler2D Nazwa = \"sciezka/obraz.png\";",
     "Tekstura z pliku (PNG, JPG, TGA, BMP) - najwyżej 8 na materiał.",
     "Ścieżka względem folderu sceny (albo katalogu roboczego). Brak ścieżki albo pliku = biała tekstura. "
     "Zmiana pliku na dysku odświeża teksturę w edytorze (hot reload). Inny obraz bez zmiany kodu: "
     "Właściwości materiału albo material:setParam(\"Nazwa\", \"plik.png\").\n\n"
     "uniform sampler2D Cegly = \"assets/textures/cegla.png\";\n"
     "void surface(inout Surface s) {\n    s.albedo = texture(Cegly, s.tiledUv / 2.0).rgb;\n}"},
    {"glsl", "texture", K::Function, "", "vec4", "vec4 texture(sampler2D tex, vec2 uv)",
     "Kolor tekstury w punkcie uv (powtarzanie poza 0..1, filtrowanie z mipmapami).",
     "s.albedo = texture(Cegly, s.uv).rgb;            // 0..1 na ścianie (rozciąga się)\n"
     "s.albedo = texture(Cegly, s.tiledUv / 2.0).rgb; // co 2 m (powtarza się)"},
    {"glsl", "triplanar", K::Function, "", "vec4", "vec4 triplanar(sampler2D tex, vec3 p, vec3 n)",
     "Tekstura rzutowana z trzech osi - bez UV, bez szwów na dowolnych kształtach (Kaput).",
     "p = pozycja (np. s.worldPos / 2.0 - tekstura co 2 m w świecie), n = normalna.\n\n"
     "s.albedo = triplanar(Cegly, s.worldPos * 0.5, s.normal).rgb;"},
    {"glsl", "normalMap", K::Function, "", "vec3", "vec3 normalMap(sampler2D tex, vec2 uv, vec3 normal, vec3 position, float strength)",
     "Normalna z mapy normalnych (tekstura RGB z Blendera/Substance, zielony = w górę). Detal reliefu bez dodatkowej "
     "geometrii. strength 0 = płasko, 1 = jak w teksturze. Brak tekstury = bez zmian. Tylko w surface()/fragment(), "
     "poza if-ami zależnymi od piksela.",
     "uniform sampler2D Normalna = \"assets/textures/cegla_n.png\";\n"
     "void surface(inout Surface s) {\n"
     "    s.normal = normalMap(Normalna, s.tiledUv / 2.0, s.normal, s.position, 1.0);\n"
     "}"},
    {"glsl", "bumpNormal", K::Function, "", "vec3", "vec3 bumpNormal(vec3 normal, vec3 position, float height)",
     "Normalna z wysokości (w metrach) liczonej w pikselu - np. z jasności tekstury albo szumu (bump mapping). "
     "Tylko w surface()/fragment().",
     "float h = noise(s.worldPos * 4.0) * 0.03; // wypukłości do 3 cm\n"
     "s.normal = bumpNormal(s.normal, s.position, h);"},
    {"glsl", "perturbNormal", K::Function, "", "vec3", "vec3 perturbNormal(vec3 normal, vec3 position, vec2 uv, vec3 tangentNormal)",
     "Normalna z wektora w przestrzeni stycznej (xyz w -1..1, z = od powierzchni). Baza styczna liczona z pochodnych "
     "pozycji i UV - z tego korzysta normalMap.", ""},
    {"glsl", "Surface", K::Module, "Surface", "", "struct Surface",
     "Dane powierzchni przekazywane do surface(s).", ""},
    {"glsl", "Vertex", K::Module, "Vertex", "", "struct Vertex", "Dane wierzchołka przekazywane do vertex(v).", ""},
    {"glsl", "frame", K::Module, "frame", "", "frame (set 0)",
     "Dane klatki wspólne dla wszystkich shaderów: kamera, słońce, mgła, czas.", ""},
    {"glsl", "time", K::Constant, "float", "", "float time", "Sekundy od startu (do animacji).",
     "s.emissive = vec3(1.0, 0.3, 0.0) * (sin(time * 4.0) * 0.5 + 0.5);"},
    {"glsl", "deltaTime", K::Constant, "float", "", "float deltaTime", "Czas trwania klatki w sekundach.", ""},
    {"glsl", "discard", K::Keyword, "", "", "discard;", "Odrzuca piksel (dziury, wycięcia). Tylko w surface().",
     "if (noise(s.localPos * 8.0) < 0.3) discard;"},

    // --- biblioteka Kaput ---
    {"glsl", "noise", K::Function, "", "float", "float noise(vec3 p) / noise(vec2 p)",
     "Szum wartości 0..1, gładki (Kaput). Skala p decyduje o wielkości plam.",
     "float n = noise(s.worldPos * 0.5 + vec3(0.0, time, 0.0));"},
    {"glsl", "fbm", K::Function, "", "float", "float fbm(vec3 p)",
     "Szum fraktalny (5 oktaw noise) ~0..1 - chmury, skały, lawa (Kaput).", ""},
    {"glsl", "hash", K::Function, "", "float", "float hash(vec3 p)", "Pseudolosowa liczba 0..1 z punktu (Kaput).", ""},
    {"glsl", "remap", K::Function, "", "float", "float remap(float v, float inMin, float inMax, float outMin, float outMax)",
     "Przelicza wartość z jednego zakresu na inny (Kaput).", ""},
    {"glsl", "hsv", K::Function, "", "vec3", "vec3 hsv(float h, float s, float v)",
     "Kolor z barwy (h 0..1), nasycenia i jasności (Kaput).", "s.albedo = hsv(fract(time * 0.1), 0.8, 1.0);"},

    // --- typy (konstruktory) ---
    {"glsl", "float", K::Function, "", "float", "float(x)", "Liczba zmiennoprzecinkowa.", ""},
    {"glsl", "int", K::Function, "", "int", "int(x)", "Liczba całkowita.", ""},
    {"glsl", "bool", K::Function, "", "bool", "bool(x)", "Prawda/fałsz.", ""},
    {"glsl", "vec2", K::Function, "", "vec2", "vec2(x, y)", "Wektor 2D. Jeden argument = obie składowe.", ""},
    {"glsl", "vec3", K::Function, "", "vec3", "vec3(x, y, z)", "Wektor 3D albo kolor RGB. Składowe: .xyz / .rgb.", ""},
    {"glsl", "vec4", K::Function, "", "vec4", "vec4(x, y, z, w)", "Wektor 4D.", ""},
    {"glsl", "mat3", K::Function, "", "mat3", "mat3(...)", "Macierz 3x3.", ""},
    {"glsl", "mat4", K::Function, "", "mat4", "mat4(...)", "Macierz 4x4.", ""},

    // --- funkcje wbudowane GLSL ---
    {"glsl", "sin", K::Function, "", "float", "sin(x)", "Sinus (radiany).", ""},
    {"glsl", "cos", K::Function, "", "float", "cos(x)", "Cosinus (radiany).", ""},
    {"glsl", "tan", K::Function, "", "float", "tan(x)", "Tangens (radiany).", ""},
    {"glsl", "asin", K::Function, "", "float", "asin(x)", "Arcus sinus.", ""},
    {"glsl", "acos", K::Function, "", "float", "acos(x)", "Arcus cosinus.", ""},
    {"glsl", "atan", K::Function, "", "float", "atan(y, x)", "Arcus tangens (z dwoma argumentami: kąt wektora).", ""},
    {"glsl", "pow", K::Function, "", "float", "pow(x, y)", "Potęga x^y (x >= 0).", ""},
    {"glsl", "exp", K::Function, "", "float", "exp(x)", "e^x.", ""},
    {"glsl", "log", K::Function, "", "float", "log(x)", "Logarytm naturalny.", ""},
    {"glsl", "sqrt", K::Function, "", "float", "sqrt(x)", "Pierwiastek kwadratowy.", ""},
    {"glsl", "abs", K::Function, "", "", "abs(x)", "Wartość bezwzględna (także składowe wektora).", ""},
    {"glsl", "sign", K::Function, "", "", "sign(x)", "-1, 0 albo 1.", ""},
    {"glsl", "floor", K::Function, "", "", "floor(x)", "Zaokrąglenie w dół.", ""},
    {"glsl", "ceil", K::Function, "", "", "ceil(x)", "Zaokrąglenie w górę.", ""},
    {"glsl", "fract", K::Function, "", "", "fract(x)", "Część ułamkowa (x - floor(x)) - powtarzanie wzoru.", ""},
    {"glsl", "mod", K::Function, "", "", "mod(x, y)", "Reszta z dzielenia (zawsze dodatnia dla y > 0).", ""},
    {"glsl", "min", K::Function, "", "", "min(a, b)", "Mniejsza wartość.", ""},
    {"glsl", "max", K::Function, "", "", "max(a, b)", "Większa wartość.", ""},
    {"glsl", "clamp", K::Function, "", "", "clamp(x, lo, hi)", "Ogranicza x do zakresu.", ""},
    {"glsl", "mix", K::Function, "", "", "mix(a, b, t)", "Interpolacja liniowa: a przy t = 0, b przy t = 1.",
     "s.albedo = mix(s.albedo, vec3(1.0, 0.2, 0.0), 0.5);"},
    {"glsl", "step", K::Function, "", "", "step(edge, x)", "0 gdy x < edge, inaczej 1 (ostre przejście).", ""},
    {"glsl", "smoothstep", K::Function, "", "", "smoothstep(e0, e1, x)", "Gładkie przejście 0..1 między e0 i e1.", ""},
    {"glsl", "length", K::Function, "", "float", "length(v)", "Długość wektora.", ""},
    {"glsl", "distance", K::Function, "", "float", "distance(a, b)", "Odległość między punktami.", ""},
    {"glsl", "dot", K::Function, "", "float", "dot(a, b)", "Iloczyn skalarny (cos kąta dla wektorów jednostkowych).", ""},
    {"glsl", "cross", K::Function, "", "vec3", "cross(a, b)", "Iloczyn wektorowy.", ""},
    {"glsl", "normalize", K::Function, "", "", "normalize(v)", "Wektor o długości 1.", ""},
    {"glsl", "reflect", K::Function, "", "vec3", "reflect(i, n)", "Odbicie kierunku i względem normalnej n.", ""},

    // --- Surface ---
    {"Surface", "albedo", K::Field, "vec3", "", "s.albedo: vec3", "Kolor bazowy (na starcie: kolor Partu).", ""},
    {"Surface", "alpha", K::Field, "float", "", "s.alpha: float",
     "Krycie 0..1 - działa, gdy materiał jest przezroczysty (Właściwości / material.transparent).", ""},
    {"Surface", "emissive", K::Field, "vec3", "", "s.emissive: vec3",
     "Światło własne dodawane po oświetleniu (świecenie). Wartości > 1 dają poświatę (bloom) - obraz jest w HDR.",
     "s.emissive = s.albedo * 4.0; // neon"},
    {"Surface", "normal", K::Field, "vec3", "", "s.normal: vec3", "Normalna w świecie (długość 1) - można ją zaburzać.", ""},
    {"Surface", "position", K::Field, "vec3", "", "s.position: vec3",
     "Pozycja względem floating origin (dokładna także daleko od środka świata).", ""},
    {"Surface", "worldPos", K::Field, "vec3", "", "s.worldPos: vec3",
     "Pozycja w świecie (float: tysiące km od środka tracą dokładność - wtedy lepsze localPos).", ""},
    {"Surface", "localPos", K::Field, "vec3", "", "s.localPos: vec3",
     "Pozycja w przestrzeni obiektu, -0.5..0.5 - wzór przyklejony do obiektu.", ""},
    {"Surface", "uv", K::Field, "vec2", "", "s.uv: vec2",
     "Współrzędne tekstury 0..1 na każdej ścianie prymitywu (tekstura rozciąga się z rozmiarem Partu).", ""},
    {"Surface", "tiledUv", K::Field, "vec2", "", "s.tiledUv: vec2",
     "UV w metrach: rzut na ścianę z uwzględnieniem rozmiaru Partu - tekstura się powtarza, nie rozciąga.",
     "s.albedo = texture(Cegly, s.tiledUv / 2.0).rgb; // jedna kopia tekstury na 2 m"},
    {"Surface", "size", K::Field, "vec3", "", "s.size: vec3", "Rozmiar Partu w metrach.", ""},
    {"Surface", "localNormal", K::Field, "vec3", "", "s.localNormal: vec3", "Normalna w przestrzeni obiektu.", ""},
    {"Surface", "roughness", K::Field, "float", "", "s.roughness: float",
     "Chropowatość 0 (gładkie lustro) - 1 (mat). Domyślnie 0.8. Wpływa na odblask słońca i odbicie nieba (PBR).",
     "s.roughness = 0.2;  // polerowany plastik / lakier"},
    {"Surface", "metallic", K::Field, "float", "", "s.metallic: float",
     "0 = dielektryk (drewno, plastik, kamień), 1 = metal: odbija światło w kolorze albedo, nie ma koloru rozproszonego.",
     "s.albedo = vec3(1.0, 0.78, 0.34); // złoto\ns.metallic = 1.0;\ns.roughness = 0.25;"},
    {"Surface", "viewDir", K::Field, "vec3", "", "s.viewDir: vec3", "Kierunek od powierzchni do kamery (efekty krawędzi, fresnel).",
     "float rim = 1.0 - max(dot(s.normal, s.viewDir), 0.0);\ns.emissive += vec3(0.3, 0.6, 1.0) * pow(rim, 3.0);"},

    // --- Vertex ---
    {"Vertex", "position", K::Field, "vec3", "", "v.position: vec3", "Pozycja wierzchołka w przestrzeni obiektu (-0.5..0.5).", ""},
    {"Vertex", "normal", K::Field, "vec3", "", "v.normal: vec3", "Normalna wierzchołka w przestrzeni obiektu.", ""},
    {"Vertex", "uv", K::Field, "vec2", "", "v.uv: vec2", "Współrzędne tekstury wierzchołka (trafiają do s.uv).", ""},

    // --- frame ---
    {"frame", "viewProj", K::Field, "mat4", "", "frame.viewProj: mat4", "Macierz projekcja * widok (reverse-Z).", ""},
    {"frame", "cameraPos", K::Field, "vec4", "", "frame.cameraPos: vec4", "Pozycja kamery (xyz, względem floating origin).", ""},
    {"frame", "sunDir", K::Field, "vec4", "", "frame.sunDir: vec4", "xyz = kierunek do słońca, w = światło otoczenia.", ""},
    {"frame", "skyFog", K::Field, "vec4", "", "frame.skyFog: vec4", "rgb = kolor nieba, a = gęstość mgły.", ""},
    {"frame", "time", K::Field, "vec4", "", "frame.time: vec4", "x = sekundy od startu, y = czas klatki.", ""},
    {"frame", "origin", K::Field, "vec4", "", "frame.origin: vec4", "Floating origin: pozycja w świecie = pozycja + origin.", ""},
    {"frame", "shadowMatrices", K::Field, "mat4[4]", "", "frame.shadowMatrices: mat4[4]",
     "Macierze kaskad cieni (przestrzeń renderowania -> mapa cieni), tylko gdy shadowParams.x == 1. Używaj shadowFactor().", ""},
    {"frame", "cascadeSplits", K::Field, "vec4", "", "frame.cascadeSplits: vec4", "Dalekie granice kaskad cieni (m od kamery), tylko gdy shadowParams.x == 1.", ""},
    {"frame", "cascadeTexel", K::Field, "vec4", "", "frame.cascadeTexel: vec4", "Rozmiar teksela mapy cieni w metrach (na kaskadę), tylko gdy shadowParams.x == 1.", ""},
    {"frame", "shadowParams", K::Field, "vec4", "", "frame.shadowParams: vec4",
     "x = cienie (0 brak, 1 kaskady, 2 wirtualna mapa), y = 1 / rozmiar mapy, z = zasięg cieni (m), w = siła.", ""},
    {"frame", "viewport", K::Field, "vec4", "", "frame.viewport: vec4",
     "xy = rozmiar obrazu sceny w pikselach (okno x skala renderowania), zw = 1 / rozmiar.", ""},
    {"frame", "clusterGrid", K::Field, "vec4", "", "frame.clusterGrid: vec4",
     "Klastry świateł: xyz = liczba kafli X, Y i plastrów głębi, w = liczba świateł w klatce.", ""},
    {"frame", "clusterDepth", K::Field, "vec4", "", "frame.clusterDepth: vec4",
     "Plaster klastra = log(głębokość) * x + y; z = near, w = far (dalej lampy nie świecą).", ""},
    {"frame", "cameraForward", K::Field, "vec4", "", "frame.cameraForward: vec4", "xyz = kierunek patrzenia kamery.", ""},
    {"frame", "shade", K::Function, "", "vec3", "vec3 shade(vec3 albedo, vec3 normal, vec3 position, float roughness, float metallic)",
     "Pełne oświetlenie silnika (PBR): słońce z cieniem, lampy (obiekty Light), światło nieba, odbicie nieba. "
     "Tego używa silnik po surface(). Wynik może przekraczać 1 (HDR).",
     "Przydatne w fragment(): własny efekt + normalne oświetlenie.\n\n"
     "vec4 fragment(Surface s) {\n    vec3 c = shade(s.albedo, s.normal, s.position, 0.3, 0.0);\n"
     "    return vec4(applyFog(c, s.position), 1.0);\n}"},
    {"frame", "shadowFactor", K::Function, "", "float", "float shadowFactor(vec3 position, vec3 normal)",
     "1 = w pełnym słońcu, 0 = w cieniu (cienie kaskadowe, miękkie krawędzie).", "s.emissive += vec3(0.1) * (1.0 - shadowFactor(s.position, s.normal));"},
    {"frame", "skyColor", K::Function, "", "vec3", "vec3 skyColor(vec3 direction)",
     "Kolor nieba w danym kierunku (gradient, słońce) - np. do własnych odbić.", "vec3 r = skyColor(reflect(-s.viewDir, s.normal));"},
    {"frame", "sunColor", K::Function, "", "vec3", "vec3 sunColor()", "Kolor i siła słońca (ciepły nisko nad horyzontem, 0 w nocy).", ""},
    {"frame", "toLinear", K::Function, "", "vec3", "vec3 toLinear(vec3 c) / toGamma(vec3 c)",
     "Zamiana koloru ekranowego (gamma) na liniowy i z powrotem - do własnych obliczeń światła.", ""},
    {"frame", "applyLighting", K::Function, "", "vec3", "vec3 applyLighting(vec3 albedo, vec3 normal[, vec3 position])",
     "Proste oświetlenie (2 argumenty, bez cieni - dla zgodności) albo z cieniami (3 argumenty = shade(..., 0.8, 0.0)).", ""},
    {"frame", "applyFog", K::Function, "", "vec3", "vec3 applyFog(vec3 color, vec3 position)",
     "Mgła zależna od odległości, w kolorze nieba w tym kierunku.", ""},
    {"frame", "kaputPointLights", K::Function, "", "vec3",
     "vec3 kaputPointLights(vec3 position, vec3 normal, vec3 viewDir, vec3 albedo, float roughness, float metallic, vec3 f0)",
     "Światło lamp (punktowe i reflektory) w punkcie - liniowe (albedo też liniowe: toLinear). "
     "Liczone tylko dla lamp z klastra piksela, więc setki świateł w scenie są w porządku.",
     "vec3 lamps = kaputPointLights(s.position, s.normal, s.viewDir, toLinear(s.albedo), 0.5, 0.0, vec3(0.04));\n"
     "s.emissive += toGamma(lamps) * 0.2; // np. dodatkowe podświetlenie"},
    {"frame", "kaputBrdf", K::Function, "", "vec3", "vec3 kaputBrdf(vec3 n, vec3 v, vec3 l, vec3 albedo, float roughness, float metallic, vec3 f0)",
     "BRDF silnika (GGX + Lambert) dla światła z kierunku l, razy cos - do własnych świateł (wartości liniowe).", ""},
    {"frame", "invViewProj", K::Field, "mat4", "", "frame.invViewProj: mat4",
     "Odwrotność viewProj: (uv, głębia) z ekranu -> pozycja. Zwykle wygodniej: scenePosition(uv).", ""},
    {"frame", "sceneParams", K::Field, "vec4", "", "frame.sceneParams: vec4",
     "x = kopia sceny dostępna (1/0), y = liczba mipmap koloru, z = odbicia SSR włączone (Widok -> Grafika).", ""},
    {"frame", "sceneAvailable", K::Function, "", "bool", "bool sceneAvailable()",
     "Czy w tej klatce jest kopia sceny (kolor i głębia za obiektem). Jest dla wody i materiałów przezroczystych; "
     "w nieprzezroczystych to obraz z poprzedniej klatki.", ""},
    {"frame", "screenUv", K::Function, "", "vec2", "vec2 screenUv(vec3 position)",
     "Punkt (s.position) -> współrzędne na ekranie 0..1 (lewy górny róg = 0,0) - do sceneColor / sceneDepth.", ""},
    {"frame", "sceneColor", K::Function, "", "vec3", "vec3 sceneColor(vec2 uv, float blur)",
     "Kolor sceny za obiektem (to, co już narysowano: teren, Party nieprzezroczyste, niebo). blur 0..1 = rozmycie "
     "(matowe szkło). Wersja sceneColor(uv) bez rozmycia. Do szkła, wody, zniekształceń - w materiale przezroczystym.",
     "// Szkło z załamaniem światła\n"
     "vec4 fragment(Surface s) {\n"
     "    vec2 uv = screenUv(s.position) + s.normal.xz * 0.03;\n"
     "    vec3 behind = sceneColor(uv, 0.1) * vec3(0.85, 0.95, 1.0);\n"
     "    return vec4(behind + shade(vec3(0.0), s.normal, s.position, 0.05, 0.0), 1.0);\n"
     "}"},
    {"frame", "sceneDepth", K::Function, "", "float", "float sceneDepth(vec2 uv)",
     "Odległość (m) od kamery do nieprzezroczystej powierzchni w uv (niebo = 1e7). Grubość warstwy za obiektem: "
     "sceneDepth(uv) - length(s.position - frame.cameraPos.xyz) - np. mgła w wodzie, miękkie krawędzie.", ""},
    {"frame", "scenePosition", K::Function, "", "vec3", "vec3 scenePosition(vec2 uv)",
     "Pozycja (jak s.position) nieprzezroczystej powierzchni widocznej w uv.", ""},
    {"frame", "kaputScreenReflection", K::Function, "", "vec4", "vec4 kaputScreenReflection(vec3 position, vec3 dir, float jitter)",
     "Odbicie w przestrzeni ekranu (SSR): marsz promienia po głębi sceny. rgb = kolor (liniowy), a = pewność "
     "(0 = nic nie trafiono - użyj nieba). jitter 0..1 rozmywa schodki. Zwraca 0, gdy SSR wyłączone.",
     "vec4 r = kaputScreenReflection(s.position, reflect(-s.viewDir, s.normal), 0.5);\n"
     "vec3 odbicie = mix(skyColor(reflect(-s.viewDir, s.normal)), toGamma(r.rgb), r.a);"},
    {"frame", "cloudParams", K::Field, "vec4", "", "frame.cloudParams: vec4",
     "x = zachmurzenie 0..1 (Lighting -> Zachmurzenie), y = kroki raymarchingu chmur (Widok -> Grafika -> Chmury).", ""},
    {"frame", "cloudOrigin", K::Field, "vec4", "", "frame.cloudOrigin: vec4",
     "xyz = przesunięcie pozycji renderowania do współrzędnych chmur (z wiatrem), w = siła cieni chmur.", ""},
    {"frame", "prevViewProj", K::Field, "mat4", "", "frame.prevViewProj: mat4",
     "Macierz kamery poprzedniej klatki (bez jittera TAA) dla bieżących pozycji renderowania: "
     "prevViewProj * vec4(pozycja, 1) = gdzie punkt był na ekranie (wektory ruchu, TAA).", ""},
    {"frame", "taaParams", K::Field, "vec4", "", "frame.taaParams: vec4",
     "xy = przesunięcie subpikselowe TAA tej klatki (NDC), z = 1 gdy TAA włączone, w = numer klatki % 1024 "
     "(np. do szumu zmieniającego się w czasie - TAA go wygładzi).", ""},
    {"frame", "envParams", K::Field, "vec4", "", "frame.envParams: vec4",
     "x = 1, gdy oświetlenie z otoczenia (IBL) jest dostępne, y = liczba mipów odbić.", ""},
    {"frame", "windParams", K::Field, "vec4", "", "frame.windParams: vec4",
     "x = siła wiatru 0..1 (ustawienie terenu sceny, ta sama co dla trawy i drzew). Czas: frame.time.x.",
     "vec3 p = s.position + vec3(0.8, 0.0, 0.6) * sin(frame.time.x * 2.0) * frame.windParams.x * 0.1;"},
    {"frame", "foliageParams", K::Field, "vec4", "", "frame.foliageParams: vec4",
     "x = o ile tekseli mapy cieni silnik przesuwa ku słońcu próbkę cienia drzew (drzewa w mapie cieni są "
     "uproszczone, bez tego zacieniałyby same siebie). Własnym obiektom zwykle niepotrzebne - shadowFactor().", ""},
    {"frame", "environment", K::Function, "", "vec3", "vec3 environment(vec3 direction, float roughness)",
     "Światło otoczenia (niebo z chmurami, ziemia poniżej) przychodzące z kierunku - rozmyte jak w odbiciu od "
     "powierzchni o danej chropowatości (0 = lustro). Bez IBL: gradient nieba. Już wliczone w shade().",
     "vec3 r = environment(reflect(-s.viewDir, s.normal), 0.2); // odbicie otoczenia"},
    {"frame", "environmentDiffuse", K::Function, "", "vec3", "vec3 environmentDiffuse(vec3 normal)",
     "Średnie światło otoczenia padające na powierzchnię o danej normalnej (z nieba i odbite od ziemi). "
     "Już wliczone w shade().", "vec3 ambient = s.albedo * environmentDiffuse(s.normal);"},
    {"frame", "environmentAvailable", K::Function, "", "bool", "bool environmentAvailable()",
     "true, gdy działa oświetlenie z otoczenia (IBL, Widok -> Grafika).", ""},
    {"frame", "cloudShadow", K::Function, "", "float", "float cloudShadow(vec3 position)",
     "Cień chmur w punkcie: 1 = słońce, mniej = chmura zasłania słońce. Już wliczony w shadowFactor.", ""},
    {"frame", "kaputClouds", K::Function, "", "vec4", "vec4 kaputClouds(vec3 position, vec3 dir, int steps, float jitter)",
     "Chmury widziane z punktu w kierunku dir: rgb = światło chmur (liniowe), a = przepuszczalność (1 = czyste niebo). "
     "steps 0 = tania płaska warstwa (np. do odbić), więcej = wolumetryczne.",
     "vec3 r = reflect(-s.viewDir, s.normal);\n"
     "vec4 c = kaputClouds(s.position, r, 0, 0.0);\n"
     "vec3 odbicie = toLinear(skyColor(r)) * c.a + c.rgb;"},
    {"frame", "kaputOutput", K::Function, "", "vec4", "vec4 kaputOutput(vec3 color, float alpha)",
     "Zamiana koloru ekranowego na zapis do obrazu sceny (liniowy HDR). Szablon materiału robi to sam - "
     "fragment() zwraca zwykły kolor, wartości > 1 świecą (bloom).", ""},
};

const ApiType kShaderTypes[] = {
    {"glsl", "Shader: funkcje i zmienne", "Kod materiału (GLSL): surface() / fragment(), parametry uniform i tekstury, funkcje wbudowane i biblioteka Kaput."},
    {"Surface", "Shader: Surface", "Powierzchnia w funkcji surface(inout Surface s)."},
    {"Vertex", "Shader: Vertex", "Wierzchołek w funkcji vertex(inout Vertex v)."},
    {"frame", "Shader: frame", "Dane klatki (set 0) - wspólne dla shaderów silnika i materiałów."},
};
// clang-format on

constexpr std::string_view kGlslKeywords[] = {
    "if",    "else",  "for",      "while",  "do",    "return", "break", "continue", "discard",
    "const", "in",    "out",      "inout",  "void",  "struct", "true",  "false",    "uniform",
    "float", "int",   "uint",     "bool",   "vec2",  "vec3",   "vec4",  "ivec2",    "ivec3",
    "mat2",  "mat3",  "mat4",     "switch", "case",  "color", "sampler2D"}; // color = vec3 (typ parametrow Kaput)

const ApiEntry* findShaderMember(std::string_view owner, std::string_view name) {
    for (const ApiEntry& e : kShaderEntries)
        if (e.owner == owner && e.name == name) return &e;
    return nullptr;
}

std::size_t lineBegin(std::string_view text, std::size_t pos) {
    const std::size_t nl = pos == 0 ? std::string_view::npos : text.rfind('\n', pos - 1);
    return nl == std::string_view::npos ? 0 : nl + 1;
}

// Typ zmiennej z deklaracji w tekscie: "Surface s", "inout Vertex v" -> "Surface"/"Vertex"; frame -> "frame".
std::string_view variableType(std::string_view text, std::string_view name) {
    if (name == "frame") return "frame";
    for (std::string_view type : {std::string_view("Surface"), std::string_view("Vertex")}) {
        for (std::size_t at = text.find(type); at != std::string_view::npos; at = text.find(type, at + 1)) {
            if (at > 0 && isIdentChar(text[at - 1])) continue;
            std::size_t p = at + type.size();
            if (p >= text.size() || (text[p] != ' ' && text[p] != '\t')) continue;
            while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) ++p;
            const std::size_t b = p;
            while (p < text.size() && isIdentChar(text[p])) ++p;
            if (text.substr(b, p - b) == name) return type;
        }
    }
    return {};
}

// Czy pozycja jest w komentarzu (wg leksera calego tekstu do tej linii).
bool inComment(std::string_view text, std::size_t pos) {
    LexState state;
    std::vector<Token> tokens;
    std::size_t ls = 0;
    while (true) {
        std::size_t le = text.find('\n', ls);
        if (le == std::string_view::npos) le = text.size();
        if (pos <= le) {
            tokenizeGlslLine(text.substr(ls, pos - ls), state, tokens);
            return !tokens.empty() && tokens.back().kind == TokenKind::Comment &&
                   tokens.back().begin + tokens.back().length == pos - ls;
        }
        tokenizeGlslLine(text.substr(ls, le - ls), state, tokens);
        ls = le + 1;
    }
}

const ApiEntry* resolveWord(std::string_view text, std::size_t begin, std::size_t end) {
    const std::string_view word = text.substr(begin, end - begin);
    if (begin >= 2 && text[begin - 1] == '.') {
        std::size_t rb = begin - 1;
        while (rb > 0 && isIdentChar(text[rb - 1])) --rb;
        const std::string_view receiver = text.substr(rb, begin - 1 - rb);
        if (receiver.empty() || (rb > 0 && text[rb - 1] == '.')) return nullptr; // np. s.albedo.x
        const std::string_view type = variableType(text, receiver);
        return type.empty() ? nullptr : findShaderMember(type, word);
    }
    for (std::string_view f : {"applyLighting", "applyFog", "shade", "shadowFactor", "skyColor", "sunColor", "toLinear", "toGamma",
                               "kaputPointLights", "kaputBrdf", "kaputOutput", "sceneAvailable", "screenUv", "sceneColor",
                               "sceneDepth", "scenePosition", "kaputScreenReflection", "cloudShadow", "kaputClouds",
                               "environment", "environmentDiffuse", "environmentAvailable"})
        if (word == f) return findShaderMember("frame", word == "toGamma" ? std::string_view("toLinear") : word);
    return findShaderMember("glsl", word);
}

} // namespace

std::span<const ApiEntry> shaderApiEntries() { return kShaderEntries; }
std::span<const ApiType> shaderApiTypes() { return kShaderTypes; }

bool isGlslKeyword(std::string_view word) {
    return std::find(std::begin(kGlslKeywords), std::end(kGlslKeywords), word) != std::end(kGlslKeywords);
}

void tokenizeGlslLine(std::string_view line, LexState& state, std::vector<Token>& out) {
    out.clear();
    auto push = [&](std::size_t begin, std::size_t end, TokenKind kind) {
        if (end > begin) out.push_back({static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end - begin), kind});
    };
    std::size_t i = 0;
    if (state.longComment) { // kontynuacja /* ... */
        const std::size_t close = line.find("*/");
        if (close == std::string_view::npos) {
            push(0, line.size(), TokenKind::Comment);
            return;
        }
        push(0, close + 2, TokenKind::Comment);
        state = {};
        i = close + 2;
    }
    // preprocesor: cala linia
    std::size_t first = i;
    while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) ++first;
    if (first < line.size() && line[first] == '#') {
        push(i, first, TokenKind::Whitespace);
        const std::size_t comment = line.find("//", first);
        push(first, comment == std::string_view::npos ? line.size() : comment, TokenKind::String);
        if (comment != std::string_view::npos) push(comment, line.size(), TokenKind::Comment);
        return;
    }
    while (i < line.size()) {
        const char c = line[i];
        const std::size_t start = i;
        if (c == ' ' || c == '\t' || c == '\r') {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
            push(start, i, TokenKind::Whitespace);
        } else if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            push(start, line.size(), TokenKind::Comment);
            return;
        } else if (c == '/' && i + 1 < line.size() && line[i + 1] == '*') {
            const std::size_t close = line.find("*/", i + 2);
            if (close == std::string_view::npos) {
                push(start, line.size(), TokenKind::Comment);
                state.longComment = true;
                state.longLevel = 0;
                return;
            }
            i = close + 2;
            push(start, i, TokenKind::Comment);
        } else if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < line.size() && line[i + 1] >= '0' && line[i + 1] <= '9')) {
            while (i < line.size() && (isIdentChar(line[i]) || line[i] == '.' ||
                                       ((line[i] == '+' || line[i] == '-') && (line[i - 1] == 'e' || line[i - 1] == 'E'))))
                ++i;
            push(start, i, TokenKind::Number);
        } else if (isIdentStart(c)) {
            while (i < line.size() && isIdentChar(line[i])) ++i;
            push(start, i, isGlslKeyword(line.substr(start, i - start)) ? TokenKind::Keyword : TokenKind::Identifier);
        } else if (c == '(' || c == ')' || c == '{' || c == '}' || c == '[' || c == ']' || c == ',' || c == ';' || c == '.') {
            ++i;
            push(start, i, TokenKind::Punct);
        } else if (static_cast<unsigned char>(c) >= 0x80) {
            ++i;
            while (i < line.size() && (static_cast<unsigned char>(line[i]) & 0xC0) == 0x80) ++i;
            push(start, i, TokenKind::Identifier);
        } else {
            ++i;
            if (i < line.size() && (line[i] == '=' || (line[i] == c && (c == '&' || c == '|' || c == '+' || c == '-'))))
                ++i;
            push(start, i, TokenKind::Operator);
        }
    }
}

Completion completeShaderAt(std::string_view text, std::size_t cursor, bool explicitRequest) {
    Completion result;
    cursor = std::min(cursor, text.size());
    std::size_t j = cursor;
    while (j > 0 && isIdentChar(text[j - 1])) --j;
    const std::string_view prefix = text.substr(j, cursor - j);
    result.replaceFrom = j;
    if (!prefix.empty() && std::isdigit(static_cast<unsigned char>(prefix.front()))) return result;
    if (inComment(text, cursor)) return result;
    const std::size_t ls = lineBegin(text, cursor);
    const std::string_view lineHead = text.substr(ls, j - ls);
    if (lineHead.find('#') != std::string_view::npos) return result;

    auto add = [&](std::string_view label, ApiKind kind, const ApiEntry* entry) {
        for (const CompletionItem& item : result.items)
            if (item.label == label) return;
        result.items.push_back({std::string(label), kind, entry});
    };

    // Czlonek: s.<...>, v.<...>, frame.<...>
    if (j > 0 && text[j - 1] == '.') {
        std::size_t rb = j - 1;
        while (rb > 0 && isIdentChar(text[rb - 1])) --rb;
        const std::string_view receiver = text.substr(rb, j - 1 - rb);
        if (receiver.empty() || (rb > 0 && text[rb - 1] == '.')) return result; // swizzle (.xyz) - bez podpowiedzi
        const std::string_view type = variableType(text, receiver);
        if (type.empty()) return result;
        for (const ApiEntry& e : kShaderEntries)
            if (e.owner == type) add(e.name, e.kind, &e);
        detail::sortAndTrim(result.items, prefix);
        return result;
    }
    if (prefix.empty() && !explicitRequest) return result;

    for (const ApiEntry& e : kShaderEntries)
        if (e.owner == "glsl") add(e.name, e.kind, &e);
    for (std::string_view k : kGlslKeywords) add(k, ApiKind::Keyword, nullptr);
    // parametry materialu (uniform) i slowa z dokumentu
    for (const shader::ParamInfo& p : shader::parseSurfaceShader(text).params) add(p.name, ApiKind::Constant, nullptr);
    std::set<std::string_view> words;
    for (std::size_t i = 0; i < text.size();) {
        if (!isIdentStart(text[i]) || (i > 0 && isIdentChar(text[i - 1]))) {
            ++i;
            continue;
        }
        std::size_t e = i;
        while (e < text.size() && isIdentChar(text[e])) ++e;
        if (e - i >= 3 && !(i <= j && j <= e)) words.insert(text.substr(i, e - i));
        i = e;
    }
    for (std::string_view w : words) add(w, ApiKind::Field, nullptr);
    detail::sortAndTrim(result.items, prefix);
    return result;
}

std::optional<ApiSpan> resolveShaderAt(std::string_view text, std::size_t offset) {
    if (offset > text.size()) return std::nullopt;
    std::size_t begin = offset, end = offset;
    while (begin > 0 && isIdentChar(text[begin - 1])) --begin;
    while (end < text.size() && isIdentChar(text[end])) ++end;
    if (begin == end || !isIdentStart(text[begin]) || inComment(text, begin)) return std::nullopt;
    if (const ApiEntry* e = resolveWord(text, begin, end)) return ApiSpan{e, begin, end};
    return std::nullopt;
}

std::optional<CallInfo> callShaderAt(std::string_view text, std::size_t cursor) {
    cursor = std::min(cursor, text.size());
    int depth = 0, argument = 0;
    std::size_t i = cursor;
    const std::size_t limit = cursor > 2000 ? cursor - 2000 : 0;
    while (i > limit) {
        const char c = text[--i];
        if (c == ';' || c == '{' || c == '}') return std::nullopt;
        if (c == ')' || c == ']') ++depth;
        else if (c == '(' || c == '[') {
            if (depth > 0) {
                --depth;
                continue;
            }
            if (c == '[') return std::nullopt;
            std::size_t nameEnd = i;
            while (nameEnd > 0 && (text[nameEnd - 1] == ' ' || text[nameEnd - 1] == '\t')) --nameEnd;
            std::size_t nameBegin = nameEnd;
            while (nameBegin > 0 && isIdentChar(text[nameBegin - 1])) --nameBegin;
            if (nameBegin == nameEnd) return std::nullopt;
            const ApiEntry* e = resolveWord(text, nameBegin, nameEnd);
            if (!e || e->kind != ApiKind::Function) return std::nullopt;
            return CallInfo{e, argument};
        } else if (c == ',' && depth == 0) {
            ++argument;
        }
    }
    return std::nullopt;
}

} // namespace kaput::scripting
