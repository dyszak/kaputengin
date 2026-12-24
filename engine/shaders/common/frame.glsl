// Wspolne dane klatki i oswietlenie. Dolaczaj przez:
//   #extension GL_GOOGLE_include_directive : require
//   #include "common/frame.glsl"
// Odpowiada strukturze kaput::FrameUniforms (render/Renderer.h).
// To stabilne API takze dla wlasnych shaderow uzytkownika (docs/SHADERS.md):
// pola tylko dopisujemy na koncu, nie zmieniamy istniejacych.

layout(set = 0, binding = 0) uniform FrameData {
    mat4 viewProj;  // przestrzen renderowania (wzgledem floating origin), reverse-Z
    vec4 cameraPos; // xyz
    vec4 sunDir;    // xyz = kierunek do slonca, w = swiatlo otoczenia
    vec4 skyFog;    // rgb = kolor nieba (horyzont), a = gestosc mgly
    vec4 time;      // x = sekundy od startu, y = czas klatki (dt)
    vec4 origin;    // xyz = floating origin: pozycja w swiecie = pozycja renderowania + origin
    mat4 shadowMatrices[4]; // cienie kaskadowe: przestrzen renderowania -> mapa cieni
    vec4 cascadeSplits;     // dalekie granice kaskad (m od kamery)
    vec4 cascadeTexel;      // rozmiar teksela mapy cieni (m)
    vec4 shadowParams;      // x = wlaczone (1 = kaskady, 2 = strony, kaputShadowPages), y = 1 / rozmiar mapy, z = zasieg (m), w = sila
    vec4 viewport;          // xy = rozmiar obrazu sceny (px), zw = 1 / rozmiar
    vec4 clusterGrid;       // xyz = liczba klastrow swiatel (kafle X, Y, plastry), w = liczba swiatel
    vec4 clusterDepth;      // x, y = plaster = log(glebokosc) * x + y; z = near, w = far
    vec4 cameraForward;     // xyz = kierunek patrzenia kamery
    mat4 invViewProj;       // odwrotnosc viewProj (glebia ekranu -> pozycja)
    vec4 sceneParams;       // x = kopia sceny dostepna, y = liczba mipow koloru, z = odbicia SSR wlaczone
    vec4 cloudParams;       // x = zachmurzenie 0..1, y = kroki raymarchingu chmur (0 = plaska warstwa)
    vec4 cloudOrigin;       // xyz = przesuniecie: pozycja renderowania -> wspolrzedne chmur (wiatr), w = sila cieni chmur
    mat4 prevViewProj;      // viewProj poprzedniej klatki (bez jittera TAA) w biezacej przestrzeni renderowania
    vec4 taaParams;         // xy = przesuniecie subpikselowe TAA tej klatki (NDC), z = TAA wlaczone, w = numer klatki % 1024
    vec4 envParams;         // x = oswietlenie z otoczenia (IBL) dostepne, y = liczba mipow odbic
    vec4 windParams;        // x = sila wiatru 0..1 (ustawienie sceny; drzewa, trawa)
    vec4 foliageParams;     // x = przesuniecie probki cienia drzew ku sloncu (teksele) - kaputSunShadowOffset
} frame;

// Mapa cieni slonca (warstwa = kaskada) albo pula stron wirtualnej mapy cieni. Uzywaj przez shadowFactor().
layout(set = 0, binding = 1) uniform sampler2DArrayShadow kaputShadowMap;

// Swiatla punktowe i reflektory (obiekty Light w scenie), przypisane do klastrow bryly kamery.
struct KaputLight {
    vec4 positionRange;  // xyz = pozycja (przestrzen renderowania), w = zasieg (m)
    vec4 colorInner;     // rgb = kolor liniowy * jasnosc, w = cos kata wewnetrznego reflektora
    vec4 directionOuter; // xyz = kierunek swiecenia, w = cos kata zewnetrznego (< -1: swiatlo punktowe)
};
layout(std430, set = 0, binding = 2) readonly buffer KaputLightBuffer { KaputLight kaputLights[]; };
layout(std430, set = 0, binding = 3) readonly buffer KaputClusterBuffer { uvec2 kaputClusters[]; };
layout(std430, set = 0, binding = 4) readonly buffer KaputLightIndexBuffer { uint kaputLightIndices[]; };

// Kopia sceny (nieprzezroczyste + niebo), robiona przed woda i przezroczystymi Partami. Liniowy HDR z mipami
// i glebia reverse-Z. Uzywaj przez sceneColor / sceneDepth / scenePosition (w nieprzezroczystych: poprzednia klatka).
layout(set = 0, binding = 5) uniform sampler2D kaputSceneColor;
layout(set = 0, binding = 6) uniform sampler2D kaputSceneDepth;

// Oswietlenie z otoczenia (IBL, SkyProbe): niebo z chmurami i ziemia widziane z kamery. Odbicia przefiltrowane
// wg chropowatosci (mip = roughness * (mipy - 1)) i swiatlo rozproszone (srednie wazone cosinusem). Liniowe.
// Uzywaj przez environment / environmentDiffuse (dzialaja tez bez IBL - wtedy przyblizenie z gradientu nieba).
layout(set = 0, binding = 7) uniform samplerCube kaputEnvSpecular;
layout(set = 0, binding = 8) uniform samplerCube kaputEnvIrradiance;

// Piramida Hi-Z (DepthPyramid): mipy najdalszej glebi nieprzezroczystych (reverse-Z: minimum), mip 0 = pol
// rozdzielczosci sceny. Budowana po nieprzezroczystych (beginTransparentPass); wczesniej w klatce - z poprzedniej
// klatki (porownuj wtedy z frame.prevViewProj). Uzywaj przez kaputHiZOccluded.
layout(set = 0, binding = 9) uniform sampler2D kaputHiZ;

// Czy prostopadloscian (przestrzen renderowania) jest na pewno zasloniety wg piramidy Hi-Z: najblizszy jego
// punkt jest dalej niz najdalsza glebia na calym jego obrysie na ekranie. Przed kamera (lub przecinajacy plaszczyzne
// bliska) - nigdy zasloniety. viewProj: frame.viewProj (piramida tej klatki) albo frame.prevViewProj (poprzedniej).
bool kaputHiZOccluded(vec3 bmin, vec3 bmax, mat4 viewProj) {
    vec2 lo = vec2(1e9), hi = vec2(-1e9);
    float nearest = 0.0;
    for (int i = 0; i < 8; ++i) {
        vec3 p = vec3((i & 1) != 0 ? bmax.x : bmin.x, (i & 2) != 0 ? bmax.y : bmin.y, (i & 4) != 0 ? bmax.z : bmin.z);
        vec4 c = viewProj * vec4(p, 1.0);
        if (c.w <= 1e-4) return false;
        vec3 n = c.xyz / c.w;
        vec2 uv = vec2(n.x * 0.5 + 0.5, 0.5 - n.y * 0.5);
        lo = min(lo, uv);
        hi = max(hi, uv);
        nearest = max(nearest, n.z);
    }
    if (nearest >= 1.0) return false; // przed plaszczyzna bliska
    if (any(lessThan(hi, vec2(0.0))) || any(greaterThan(lo, vec2(1.0)))) return true; // poza ekranem
    vec2 size = vec2(textureSize(kaputHiZ, 0));
    lo = clamp(lo - 0.5 / size, 0.0, 1.0); // pol teksela zapasu (jitter TAA, zaokraglenia)
    hi = clamp(hi + 0.5 / size, 0.0, 1.0);
    vec2 extent = (hi - lo) * size;
    int levels = textureQueryLevels(kaputHiZ);
    int level = clamp(int(ceil(log2(max(max(extent.x, extent.y), 1.0)))), 0, levels - 1);
    ivec2 a, b;
    for (;;) { // obrys na poziomie miesci sie w 2 x 2 tekselach
        ivec2 ls = textureSize(kaputHiZ, level);
        a = clamp(ivec2(lo * vec2(ls)), ivec2(0), ls - 1);
        b = clamp(ivec2(hi * vec2(ls)), ivec2(0), ls - 1);
        if (all(lessThanEqual(b - a, ivec2(1))) || level >= levels - 1) break;
        ++level;
    }
    float d = min(min(texelFetch(kaputHiZ, a, level).r, texelFetch(kaputHiZ, ivec2(b.x, a.y), level).r),
                  min(texelFetch(kaputHiZ, ivec2(a.x, b.y), level).r, texelFetch(kaputHiZ, b, level).r));
    return nearest < d;
}

// Wirtualna mapa cieni slonca (VSM, 1.12; math/ShadowClipmap.h, render/VirtualShadowMap): poziomy po 64 x 64 strony wokol
// kamery, strony po 128 tekseli w puli (kaputShadowMap, warstwa 0) przydzielane tam, gdzie patrza piksele. Aktywna, gdy
// frame.shadowParams.x > 1.5. Uzywaj przez shadowFactor(). Zapis tylko w compute (common/shadow_pages.glsl).
#ifndef KAPUT_SHADOW_PAGES_ACCESS
#define KAPUT_SHADOW_PAGES_ACCESS readonly
#endif
const uint kShadowLevels = 10u, kShadowWindow = 64u, kShadowPageSize = 128u, kShadowPageBorder = 4u, kShadowPageContent = 120u;
const uint kShadowSlots = 40960u;    // kShadowLevels * kShadowWindow^2
const uint kShadowMaxPages = 2048u;   // najwieksza pula
const uint kShadowClasses = 12u;      // kolejnosc rysowania stron: brakujace od najgrubszych, nieaktualne, animowane
const uint kShadowPageMask = 0xFFFFu; // wpis tablicy: numer strony puli + 1 (0 = brak), wyzej flagi
const uint kShadowPageStale = 0x10000u;   // tresc nieaktualna - narysowac od nowa
const uint kShadowPageDynamic = 0x20000u; // w stronie jest cos ruchomego na wietrze (drzewa, trawa) - odswiezana okresowo
const uint kShadowPageHole = 0x40000u;    // tresc niepelna (przepelniona lista) - czytany grubszy poziom
struct KaputShadowLevel {
    vec4 x; // pozycja renderowania -> teksele poziomu od poczatku okna
    vec4 y;
    ivec4 origin; // xy: numer bezwzgledny pierwszej strony okna, z: promien stron zapasowych (teksele poziomu, 0 = bez),
                  // w: ten promien w metrach (taki sam na kazdym poziomie)
};
layout(std430, set = 0, binding = 10) KAPUT_SHADOW_PAGES_ACCESS buffer KaputShadowPages {
    // Z CPU co klatke:
    vec4 depthRow;   // pozycja renderowania -> glebia (reverse-Z)
    vec4 params;     // x: odleglosc (m) -> teksele najdrobniejszego poziomu na piksel, y: teksel poziomu 0 (m),
                     // z: zasieg (m), w: poziom wody (przestrzen renderowania; < -1e8 = bez wody)
    vec4 prevCamera; // xyz: kamera poprzedniej klatki (biezaca przestrzen renderowania), w: od tego poziomu cien lasu rzucaja
                     // kolumny koron (1.12b; kShadowLevels = nigdzie)
    uvec4 pool;      // x: strony puli, y: strony w wierszu, zw: rozmiar puli (px)
    uvec4 control;   // x: numer klatki, y: flagi (1 = wszystko od nowa, 2 = wszystko nieaktualne, 4 = slonce w ruchu), z: liczba poziomow,
                     // w: najwiekszy budzet stron na klatke
    KaputShadowLevel levels[kShadowLevels];
    // Zerowane co klatke:
    uvec4 counters;   // x: strony rysowane, y: zadane, z: brakujace, w: maska poziomow z rysowanymi stronami
    uvec4 clearDraw;  // VkDrawIndirectCommand czyszczenia stron
    uvec4 candidates; // xyz: strony puli do wziecia (wolne, dawno nieuzywane, pozostale), w: strony w uzyciu
    uvec2 blocks[kShadowLevels];   // bit = blok 8 x 8 stron z rysowana strona
    uvec2 classes[kShadowClasses]; // x: strony klasy, y: licznik przydzialu
    // Trwale:
    uvec4 state;               // x: budzet stron, y: przepelniona lista stron, z: zgubione wezly / instancje
    uint table[kShadowSlots];  // toroidalnie wg numeru bezwzglednego strony
    uint coords[kShadowSlots]; // numer bezwzgledny (16 + 16 bitow)
    uint requested[kShadowSlots / 32u]; // bity miejsc zadanych przez piksele (shadow_mark.comp, poprzednia klatka)
    uvec2 drawn[kShadowLevels * kShadowWindow]; // strony rysowane w tej klatce (wzgledem okna, wiersz = 64 bity)
    uvec4 owners[kShadowMaxPages]; // strona puli: x: miejsce w tablicy + 1, y: ostatnie uzycie, z: ostatnie rysowanie (klatki)
    vec4 views[kShadowMaxPages];   // xy: teksele poziomu -> teksele puli, z: poziom
    uint drawList[kShadowMaxPages];
    uint candidateList[3u * kShadowMaxPages];
} kaputPages;

uint kaputShadowSlot(uint level, ivec2 absolutePage) {
    uvec2 p = uvec2(absolutePage & ivec2(int(kShadowWindow) - 1));
    return (level * kShadowWindow + p.y) * kShadowWindow + p.x;
}
// Poziom dla odleglosci od kamery (teksel mapy <= piksel, zob. shadowClipLevel).
uint kaputShadowLevel(float dist) {
    return uint(clamp(floor(log2(max(dist * kaputPages.params.x, 1.0))), 0.0, float(kShadowLevels - 1u)));
}

const float KAPUT_PI = 3.14159265;

vec3 toLinear(vec3 c) { return pow(max(c, vec3(0.0)), vec3(2.2)); }
vec3 toGamma(vec3 c) { return pow(max(c, vec3(0.0)), vec3(1.0 / 2.2)); }

// Kolor i sila slonca: cieplejsze nisko nad horyzontem, gasnie pod nim.
vec3 sunColor() {
    float h = normalize(frame.sunDir.xyz).y;
    vec3 warm = mix(vec3(1.0, 0.5, 0.25), vec3(1.0, 0.97, 0.92), smoothstep(0.0, 0.35, h));
    return warm * smoothstep(-0.08, 0.06, h);
}

// Kolor nieba w kierunku dir (gradient horyzont -> zenit, tarcza i poswiata slonca). Kolor horyzontu =
// kolor mgly, wiec dalekie obiekty wtapiaja sie w niebo. Przydatne tez do odbic: skyColor(reflect(...)).
vec3 kaputSky(vec3 dir, float sunDisk) {
    dir = normalize(dir);
    vec3 sun = normalize(frame.sunDir.xyz);
    vec3 horizon = frame.skyFog.rgb;
    float day = smoothstep(-0.15, 0.2, sun.y);
    vec3 zenith = mix(horizon * 0.35, mix(horizon, vec3(0.20, 0.40, 0.78), 0.55), day);
    float up = dir.y;
    vec3 c = mix(horizon, zenith, pow(clamp(up, 0.0, 1.0), 0.6));
    c = mix(c, horizon * vec3(0.55, 0.55, 0.6), smoothstep(0.0, -0.35, up)); // ponizej horyzontu
    float sd = max(dot(dir, sun), 0.0);
    vec3 sc = sunColor();
    float lowSun = 1.0 - smoothstep(0.05, 0.4, sun.y);
    c += sc * (pow(sd, 6.0) * (0.12 + 0.35 * lowSun) * (1.0 - clamp(up, 0.0, 1.0) * 0.5)); // poswiata
    c += sc * pow(sd, 120.0) * 0.35;
    c += sc * smoothstep(0.99955, 0.9998, sd) * 6.0 * sunDisk; // tarcza (jasna w HDR - poswiata bloomu)
    return c;
}
vec3 skyColor(vec3 dir) { return kaputSky(dir, 1.0); }

// --- Oswietlenie z otoczenia (IBL) ---
bool environmentAvailable() { return frame.envParams.x > 0.5; }
// Swiatlo otoczenia przychodzace z kierunku dir, rozmyte jak w odbiciu od powierzchni o chropowatosci roughness
// (0 = lustro). Liniowe. Bez IBL: gradient nieba (bez chmur).
vec3 kaputEnvironment(vec3 dir, float roughness) {
    if (environmentAvailable())
        return textureLod(kaputEnvSpecular, dir, clamp(roughness, 0.0, 1.0) * (frame.envParams.y - 1.0)).rgb;
    return toLinear(kaputSky(dir, 0.0));
}
// Srednie swiatlo otoczenia padajace na powierzchnie o normalnej n (niebo + odbite od ziemi). Liniowe.
vec3 kaputEnvDiffuse(vec3 n) {
    if (environmentAvailable()) return textureLod(kaputEnvIrradiance, n, 0.0).rgb;
    vec3 sky = toLinear(frame.skyFog.rgb);
    return sky * mix(0.45, 1.0, normalize(n).y * 0.5 + 0.5);
}
// To samo w kolorach "jak na ekranie" (gamma) - dla shaderow uzytkownika.
vec3 environment(vec3 dir, float roughness) { return toGamma(kaputEnvironment(dir, roughness)); }
vec3 environmentDiffuse(vec3 n) { return toGamma(kaputEnvDiffuse(n)); }
// Czesc odbicia otoczenia (split-sum, przyblizenie analityczne Karisa): f0 * A + B.
vec3 kaputEnvBrdf(vec3 f0, float roughness, float ndv) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// --- Chmury (wolumetryczne) ---
// Warstwa chmur kaputCloudBottom..kaputCloudTop (m nad poziomem morza). Szum okresowy w xz (okres 1024 km),
// wspolrzedne: pozycja renderowania + frame.cloudOrigin (floating origin + wiatr, zawiniete na CPU).
const float kaputCloudBottom = 1500.0;
const float kaputCloudTop = 3600.0;
const float kaputCloudScale = 4000.0; // rozmiar komorki pogody (m); 256 komorek = okres
const float kaputCloudPeriod = 256.0;

float kaputHash3(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}
// Szum wartosci 3D, okresowy w x i z (period komorek).
float kaputNoise3(vec3 p, float period) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec2 x0 = mod(i.xz, period), x1 = mod(i.xz + 1.0, period);
    float a = kaputHash3(vec3(x0.x, i.y, x0.y)), b = kaputHash3(vec3(x1.x, i.y, x0.y));
    float c = kaputHash3(vec3(x0.x, i.y, x1.y)), d = kaputHash3(vec3(x1.x, i.y, x1.y));
    float e = kaputHash3(vec3(x0.x, i.y + 1.0, x0.y)), g = kaputHash3(vec3(x1.x, i.y + 1.0, x0.y));
    float h = kaputHash3(vec3(x0.x, i.y + 1.0, x1.y)), k = kaputHash3(vec3(x1.x, i.y + 1.0, x1.y));
    return mix(mix(mix(a, b, f.x), mix(c, d, f.x), f.z), mix(mix(e, g, f.x), mix(h, k, f.x), f.z), f.y);
}
float kaputNoise2(vec2 p, float period) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec2 x0 = mod(i, period), x1 = mod(i + 1.0, period);
    float a = kaputHash3(vec3(x0, 7.0)), b = kaputHash3(vec3(x1.x, x0.y, 7.0));
    float c = kaputHash3(vec3(x0.x, x1.y, 7.0)), d = kaputHash3(vec3(x1, 7.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// Szum pogody 0..1 w punkcie (wspolrzedne chmur xz w m). octaves: 1..4.
float kaputCloudWeather(vec2 xz, int octaves) {
    vec2 q = xz / kaputCloudScale;
    float sum = 0.0, amp = 0.5, norm = 0.0, period = kaputCloudPeriod;
    for (int o = 0; o < 4; ++o) {
        if (o >= octaves) break;
        sum += kaputNoise2(q + vec2(o * 17.0, o * 31.0), period) * amp;
        norm += amp;
        amp *= 0.5;
        q *= 2.0;
        period *= 2.0;
    }
    return sum / norm;
}
float kaputCloudThreshold() { return mix(0.78, 0.22, frame.cloudParams.x); } // szum pogody <= prog = bez chmur

// Zachmurzenie 0..1 w punkcie (wspolrzedne chmur xz w m). octaves: 1..4.
float kaputCloudCoverage(vec2 xz, int octaves) {
    return clamp((kaputCloudWeather(xz, octaves) - kaputCloudThreshold()) * 3.2, 0.0, 1.0);
}

// Gestosc chmury (0..1) przy znanym zachmurzeniu c. Wczesne wyjscia sa scisle: reszta szumu nie moze juz dac > 0.
float kaputCloudDensityAt(vec3 p, float c, int detail) {
    float h = (p.y - kaputCloudBottom) / (kaputCloudTop - kaputCloudBottom);
    if (h <= 0.0 || h >= 1.0 || c <= 0.0) return 0.0;
    // Kumulusy: plaska podstawa, zaokraglone wierzcholki - gestsze komorki siegaja wyzej.
    float base = c * smoothstep(0.0, 0.1, h) * (1.0 - smoothstep(0.25 + 0.7 * c, 1.0, h));
    if (detail <= 0) return base;
    // Okresy szumu 3D dziela okres chmur (1024 km): 1000 m -> 1024 komorki, 250 m -> 4096.
    if (base <= (detail > 1 ? 0.0 : 0.105)) return 0.0; // 0.105 = (1 - 0.65 - 0.175) * 0.6
    float n = kaputNoise3(p / 1000.0, 1024.0) * 0.65;
    if (base <= (0.65 - n) * 0.6) return 0.0; // drobny szum daje najwyzej 0.35
    if (detail > 1) n += kaputNoise3(p / 250.0 + vec3(0.0, frame.time.x * 0.004, 0.0), 4096.0) * 0.35;
    else n += 0.175;
    return clamp((base - (1.0 - n) * 0.6) * 2.5, 0.0, 1.0);
}

// Gestosc chmury (0..1) w punkcie (wspolrzedne chmur, y = wysokosc n.p.m.). detail = oktawy szumu 3D (0..2).
float kaputCloudDensity(vec3 p, int weatherOctaves, int detail) {
    if (p.y <= kaputCloudBottom || p.y >= kaputCloudTop) return 0.0;
    return kaputCloudDensityAt(p, kaputCloudCoverage(p.xz, weatherOctaves), detail);
}

float kaputHg(float c, float g) { return (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * c, 1.5) * 0.25; }

// Swiatlo chmury: slonce (przez warstwe w strone slonca) + otoczenie z nieba.
vec3 kaputCloudAmbient(float h) {
    vec3 sky = toLinear(frame.skyFog.rgb);
    float day = smoothstep(-0.1, 0.25, normalize(frame.sunDir.xyz).y);
    return mix(sky * 0.45, sky * 1.05, h) * (0.25 + 0.75 * day) * (0.6 + frame.sunDir.w);
}

// Chmury w kierunku dir od punktu renderPos: rgb = swiatlo chmur (liniowe), a = przepuszczalnosc (1 = brak chmur).
// steps = liczba krokow (0 = plaska warstwa, tania - np. do odbic). jitter 0..1 (rozmycie schodkow).
vec4 kaputClouds(vec3 renderPos, vec3 dir, int steps, float jitter) {
    if (frame.cloudParams.x <= 0.001) return vec4(0.0, 0.0, 0.0, 1.0);
    dir = normalize(dir);
    vec3 ro = renderPos + frame.cloudOrigin.xyz;
    vec3 sun = normalize(frame.sunDir.xyz);
    vec3 sunLin = toLinear(sunColor()) * 2.2;
    float cosT = dot(dir, sun);
    float phase = mix(kaputHg(cosT, 0.65), kaputHg(cosT, -0.25), 0.35) * 4.0 + 0.35;

    if (steps <= 0) {
        // Plaska warstwa na wysokosci srodka.
        float mid = (kaputCloudBottom + kaputCloudTop) * 0.5;
        if (abs(dir.y) < 1e-3 || (mid - ro.y) / dir.y <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
        float t = (mid - ro.y) / dir.y;
        vec3 p = ro + dir * t;
        float c = kaputCloudCoverage(p.xz, 3);
        float toward = kaputCloudCoverage(p.xz + sun.xz / max(sun.y, 0.15) * 300.0, 2);
        float alpha = smoothstep(0.0, 0.5, c) * (1.0 - smoothstep(20000.0, 60000.0, t));
        vec3 col = sunLin * exp(-toward * 3.0) * phase * 0.6 + kaputCloudAmbient(0.6);
        return vec4(col * alpha, 1.0 - alpha);
    }

    // Odcinek promienia w warstwie chmur.
    float tA, tB;
    if (abs(dir.y) < 1e-4) {
        if (ro.y < kaputCloudBottom || ro.y > kaputCloudTop) return vec4(0.0, 0.0, 0.0, 1.0);
        tA = 0.0;
        tB = 40000.0;
    } else {
        float t0 = (kaputCloudBottom - ro.y) / dir.y, t1 = (kaputCloudTop - ro.y) / dir.y;
        tA = max(min(t0, t1), 0.0);
        tB = max(t0, t1);
    }
    if (tB <= 0.0 || tA > 60000.0) return vec4(0.0, 0.0, 0.0, 1.0);
    tB = min(tB, tA + 12000.0);
    // Przy horyzoncie promien biegnie dlugo przez warstwe - wiecej krokow.
    int n = int(float(steps) * (1.0 + 1.5 * (1.0 - smoothstep(0.05, 0.4, abs(dir.y)))));
    float dt = (tB - tA) / float(n);
    float t = tA + dt * jitter;
    vec3 light = vec3(0.0);
    float trans = 1.0;
    const float sigma = 0.012; // tlumienie na metr przy gestosci 1
    // Puste niebo: szum pogody (3 oktawy) zmienia sie najwyzej o kSlope na metr w poziomie (szum wartosci: 1.5 / komorke
    // na os), wiec z zapasu do progu wiadomo, ile nastepnych krokow na pewno nie trafi w chmure. Pozycje probek bez zmian.
    const float kSlope = 1.5 * 1.4143 * (0.5 + 0.25 * 2.0 + 0.125 * 4.0) / 0.875 / kaputCloudScale;
    float slopePerStep = max(kSlope * length(dir.xz) * dt, 1e-6);
    float threshold = kaputCloudThreshold();
    for (int i = 0; i < 320; ++i) {
        if (i >= n || trans < 0.03) break;
        vec3 p = ro + dir * t;
        float weather = kaputCloudWeather(p.xz, 3) - threshold;
        if (weather <= 0.0) {
            int skip = int(min(-weather / slopePerStep, 320.0));
            i += skip;
            t += dt * float(skip + 1);
            continue;
        }
        float d = kaputCloudDensityAt(p, min(weather * 3.2, 1.0), 2);
        if (d > 0.0) {
            // Cien w chmurze: kilka probek w strone slonca.
            float od = 0.0;
            float ls = 90.0;
            vec3 lp = p;
            for (int j = 0; j < 4; ++j) {
                lp += sun * ls;
                od += kaputCloudDensity(lp, 2, 1) * ls;
                ls *= 1.9;
                if (sigma * od > 7.0) break; // slonce i tak nie dochodzi (exp(-7) < 0.1%)
            }
            float h = (p.y - kaputCloudBottom) / (kaputCloudTop - kaputCloudBottom);
            float beer = exp(-sigma * od);
            float powder = 1.0 - exp(-sigma * od * 2.0 - d * 0.6);
            vec3 s = sunLin * beer * phase * mix(1.0, powder, 0.5) + kaputCloudAmbient(h);
            float ext = exp(-sigma * d * dt);
            light += trans * s * (1.0 - ext);
            trans *= ext;
        }
        t += dt;
    }
    // Perspektywa powietrzna: daleko chmury rozplywaja sie w kolorze horyzontu.
    float haze = 1.0 - exp(-tA / 30000.0);
    float a = 1.0 - trans;
    light = mix(light, toLinear(frame.skyFog.rgb) * a, haze * 0.8);
    trans = mix(trans, 1.0, haze * haze * 0.6);
    return vec4(light * mix(1.0, 0.4, haze * haze * 0.6), trans);
}

// Cien chmur na ziemi: 1 = slonce, mniej = chmura miedzy punktem a sloncem. Tanie (2D).
float cloudShadow(vec3 renderPos) {
    if (frame.cloudParams.x <= 0.001) return 1.0;
    vec3 sun = normalize(frame.sunDir.xyz);
    if (sun.y < 0.03) return 1.0;
    vec3 p = renderPos + frame.cloudOrigin.xyz;
    float mid = (kaputCloudBottom + kaputCloudTop) * 0.5;
    vec2 q = p.xz + sun.xz * ((mid - p.y) / sun.y);
    float c = kaputCloudCoverage(q, 3);
    return 1.0 - smoothstep(0.0, 0.55, c) * 0.8 * frame.cloudOrigin.w;
}

// Cien z mapy cieni slonca (bez chmur). Uzywaj shadowFactor.
// towardSunTexels: dodatkowe przesuniecie probki ku sloncu (w tekselach kaskady) - dla obiektow, ktore w mapie
// cieni sa zgrubniejsze niz na ekranie (drzewa z hierarchii klastrow: frame.foliageParams.x), inaczej rzucaja cien
// same na siebie.
float kaputPagedShadow(vec3 renderPos, vec3 n, float ndl, float towardSunTexels, float d) {
    // Strona wg polozenia bez przesuniec; probki (normalna + PCF) mieszcza sie w jej obwodce. Brak strony (dopiero
    // odsloniete miejsce): najpierw drobniejszy poziom (piksel wlasnie przeszedl na grubszy, a zadania stron sa z poprzedniej
    // klatki), potem coraz grubsze - strony najgrubszego wokol kamery sa zawsze (poza ruchem slonca).
    uint wanted = kaputShadowLevel(d);
    for (uint i = 0u; i <= kShadowLevels; ++i) {
        uint k = i == 0u ? wanted : (i == 1u ? wanted - 1u : wanted + i - 1u);
        if (k >= kShadowLevels) continue; // takze wanted - 1 dla 0
        KaputShadowLevel level = kaputPages.levels[k];
        vec2 page = floor(vec2(dot(level.x.xyz, renderPos) + level.x.w, dot(level.y.xyz, renderPos) + level.y.w) /
                          float(kShadowPageContent));
        if (any(lessThan(page, vec2(0.0))) || any(greaterThanEqual(page, vec2(kShadowWindow)))) continue;
        uint entry = kaputPages.table[kaputShadowSlot(k, ivec2(page) + level.origin.xy)];
        if ((entry & kShadowPageMask) == 0u || (entry & kShadowPageHole) != 0u) continue;
        entry &= kShadowPageMask;
        float texel = kaputPages.params.y * float(1u << k);
        // Grube strony (1.12b): las rzuca cien z kolumn 2 / 4 / 8 m, wiec przesuniecia w metrach wg ich szerokosci - liczone
        // w tekselach bylyby wyzsze od drzew (las nie zacienialby sam siebie, a cienie na ziemi bylyby skrocone).
        float along = texel * towardSunTexels, off = texel * (1.0 + 2.0 * (1.0 - ndl));
        float first = kaputPages.prevCamera.w;
        if (float(k) >= first) {
            if (towardSunTexels > 0.0) along = texel + 1.5 * exp2(min(float(k) - first, 2.0) + 1.0);
            off = min(off, texel + 1.0);
        }
        vec3 p = renderPos + n * off + normalize(frame.sunDir.xyz) * along;
        vec2 inside = vec2(dot(level.x.xyz, p) + level.x.w, dot(level.y.xyz, p) + level.y.w) -
                      page * float(kShadowPageContent) + float(kShadowPageBorder);
        inside = clamp(inside, vec2(2.0), vec2(float(kShadowPageSize) - 2.0));
        uvec2 tile = uvec2((entry - 1u) % kaputPages.pool.y, (entry - 1u) / kaputPages.pool.y);
        vec2 scale = 1.0 / vec2(kaputPages.pool.zw);
        vec2 uv = (vec2(tile * kShadowPageSize) + inside) * scale;
        float depth = clamp(dot(kaputPages.depthRow.xyz, p) + kaputPages.depthRow.w, 0.0, 1.0);
        float sum = 0.0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) sum += texture(kaputShadowMap, vec4(uv + vec2(x, y) * scale, 0.0, depth));
        return sum / 9.0;
    }
    return 1.0;
}

float kaputSunShadowOffset(vec3 renderPos, vec3 normal, float towardSunTexels) {
    if (frame.shadowParams.x < 0.5) return 1.0;
    float d = length(renderPos - frame.cameraPos.xyz);
    if (d >= frame.shadowParams.z) return 1.0;
    float fade = smoothstep(0.8, 1.0, d / frame.shadowParams.z);
    if (frame.shadowParams.x > 1.5) {
        vec3 pn = normalize(normal);
        float lit = kaputPagedShadow(renderPos, pn, clamp(dot(pn, normalize(frame.sunDir.xyz)), 0.0, 1.0), towardSunTexels, d);
        return mix(1.0, mix(lit, 1.0, fade), frame.shadowParams.w);
    }
    int c = 3;
    for (int i = 0; i < 4; ++i) {
        if (d < frame.cascadeSplits[i]) { c = i; break; }
    }
    vec3 n = normalize(normal);
    float ndl = clamp(dot(n, normalize(frame.sunDir.xyz)), 0.0, 1.0);
    // Przesuniecie wzdluz normalnej (o teksele) usuwa "tradzik cieni" bez odklejania cienia od obiektu.
    vec3 p = renderPos + n * frame.cascadeTexel[c] * (1.0 + 2.0 * (1.0 - ndl)) +
             normalize(frame.sunDir.xyz) * (frame.cascadeTexel[c] * towardSunTexels);
    vec4 s = frame.shadowMatrices[c] * vec4(p, 1.0);
    vec2 uv = s.xy * 0.5 + 0.5;
    float ts = frame.shadowParams.y;
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            sum += texture(kaputShadowMap, vec4(uv + vec2(x, y) * ts, float(c), s.z));
    float lit = sum / 9.0;
    return mix(1.0, mix(lit, 1.0, fade), frame.shadowParams.w);
}

float kaputSunShadow(vec3 renderPos, vec3 normal) { return kaputSunShadowOffset(renderPos, normal, 0.0); }

// 1 = w pelnym sloncu, 0 = w cieniu (mapa cieni + cienie chmur). renderPos = pozycja renderowania, normal = normalna.
float shadowFactor(vec3 renderPos, vec3 normal) { return kaputSunShadow(renderPos, normal) * cloudShadow(renderPos); }

// BRDF (GGX + Lambert) dla swiatla z kierunku l: (rozproszone + odbite) * cos. Wartosci liniowe.
vec3 kaputBrdf(vec3 n, vec3 v, vec3 l, vec3 base, float r, float m, vec3 f0) {
    float ndl = max(dot(n, l), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 h = normalize(l + v);
    float ndv = max(dot(n, v), 1e-4);
    float ndh = max(dot(n, h), 0.0);
    float vdh = max(dot(v, h), 0.0);
    float a = r * r;
    float a2 = a * a;
    float dd = ndh * ndh * (a2 - 1.0) + 1.0;
    float D = a2 / (KAPUT_PI * dd * dd);
    float k = (r + 1.0) * (r + 1.0) / 8.0;
    float G = (ndl / (ndl * (1.0 - k) + k)) * (ndv / (ndv * (1.0 - k) + k));
    vec3 F = f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
    vec3 specular = D * G * F / (4.0 * ndl * ndv + 1e-4);
    vec3 kd = (1.0 - F) * (1.0 - m);
    return (kd * base + specular * KAPUT_PI) * ndl;
}

// Indeks klastra swiatel dla pozycji (tak samo jak LightClusterGrid::cellOf po stronie CPU).
uint kaputClusterIndex(vec3 renderPos) {
    vec4 clip = frame.viewProj * vec4(renderPos, 1.0);
    vec2 ndc = clip.xy / max(clip.w, 1e-5);
    vec2 tile = clamp(floor((ndc * 0.5 + 0.5) * frame.clusterGrid.xy), vec2(0.0), frame.clusterGrid.xy - 1.0);
    float depth = dot(renderPos - frame.cameraPos.xyz, frame.cameraForward.xyz);
    float slice = clamp(floor(log(max(depth, 1e-4)) * frame.clusterDepth.x + frame.clusterDepth.y), 0.0,
                        frame.clusterGrid.z - 1.0);
    return uint(tile.x) + uint(tile.y) * uint(frame.clusterGrid.x) +
           uint(slice) * uint(frame.clusterGrid.x) * uint(frame.clusterGrid.y);
}

// Swiatlo z lamp (punktowe i reflektory) w punkcie - liniowe. Spadek jak w UE: odwrotnosc kwadratu
// odleglosci, wygaszona gladko do zera na granicy zasiegu.
vec3 kaputPointLights(vec3 renderPos, vec3 n, vec3 v, vec3 base, float r, float m, vec3 f0) {
    if (frame.clusterGrid.w < 0.5) return vec3(0.0);
    float depth = dot(renderPos - frame.cameraPos.xyz, frame.cameraForward.xyz);
    if (depth > frame.clusterDepth.w || depth < 0.0) return vec3(0.0);
    uvec2 cell = kaputClusters[kaputClusterIndex(renderPos)];
    vec3 sum = vec3(0.0);
    for (uint i = 0u; i < cell.y; ++i) {
        KaputLight light = kaputLights[kaputLightIndices[cell.x + i]];
        vec3 d = light.positionRange.xyz - renderPos;
        float dist2 = dot(d, d);
        float range2 = light.positionRange.w * light.positionRange.w;
        if (dist2 >= range2) continue;
        vec3 l = d * inversesqrt(max(dist2, 1e-8));
        float w = clamp(1.0 - (dist2 / range2) * (dist2 / range2), 0.0, 1.0);
        float falloff = w * w / (dist2 + 1.0);
        if (light.directionOuter.w > -1.5)
            falloff *= smoothstep(light.directionOuter.w, light.colorInner.w, dot(-l, light.directionOuter.xyz));
        sum += kaputBrdf(n, v, l, base, r, m, f0) * light.colorInner.rgb * falloff;
    }
    return sum;
}

// Oswietlenie PBR (GGX): slonce z cieniem + lampy (punktowe/reflektory) + swiatlo otoczenia z nieba + odbicie nieba.
// albedo w kolorach jak na ekranie (gamma), wynik tez (moze byc > 1 - HDR) - gotowy do applyFog.
// sunVisibility: cien slonca (0..1) policzony przez wolajacego (shade() - z mapy cieni i chmur).
vec3 shadeShadowed(vec3 albedo, vec3 normal, vec3 renderPos, float roughness, float metallic, float sunVisibility) {
    vec3 n = normalize(normal);
    vec3 v = normalize(frame.cameraPos.xyz - renderPos);
    vec3 l = normalize(frame.sunDir.xyz);
    vec3 base = toLinear(albedo);
    float r = clamp(roughness, 0.04, 1.0);
    float m = clamp(metallic, 0.0, 1.0);
    float ndl = max(dot(n, l), 0.0);
    float ndv = max(dot(n, v), 1e-4);
    vec3 f0 = mix(vec3(0.04), base, m);

    float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
    float shadow = ndl > 0.0 ? sunVisibility : 0.0;
    vec3 sunLight = toLinear(sunColor()) * (1.0 - ambient) * shadow;

    vec3 sky = toLinear(frame.skyFog.rgb);
    vec3 ambientLight;
    vec3 envSpec;
    vec3 kdEnv;
    if (environmentAvailable()) {
        // IBL: swiatlo otoczenia z nieba i chmur (kolor, kierunek, ziemia ponizej), skalowane tak, by
        // "Swiatlo otoczenia" ze sceny dalej decydowalo o jasnosci cieni.
        float skyLum = max(dot(sky, vec3(0.2126, 0.7152, 0.0722)), 0.05);
        ambientLight = kaputEnvDiffuse(n) * (ambient / skyLum);
        vec3 brdf = kaputEnvBrdf(f0, r, ndv);
        envSpec = kaputEnvironment(reflect(-v, n), r) * brdf * mix(0.6, 1.0, shadow);
        kdEnv = (1.0 - brdf) * (1.0 - m);
    } else {
        vec3 skyTint = clamp(sky / max(dot(sky, vec3(0.2126, 0.7152, 0.0722)), 0.05), 0.4, 1.6);
        ambientLight = ambient * mix(vec3(0.75, 0.72, 0.68), skyTint, n.y * 0.5 + 0.5);
        vec3 fEnv = f0 + (max(vec3(1.0 - r), f0) - f0) * pow(1.0 - ndv, 5.0);
        // Odbicie otoczenia: gladkie - niebo w kierunku odbicia, chropowate - usrednione swiatlo nieba.
        vec3 reflected = toLinear(kaputSky(reflect(-v, n), 1.0 - r));
        vec3 diffuseSky = sky * mix(0.55, 1.0, n.y * 0.5 + 0.5);
        envSpec = mix(reflected, diffuseSky, r * r) * fEnv * mix(0.6, 1.0, shadow);
        kdEnv = (1.0 - fEnv) * (1.0 - m);
    }
    vec3 color = kdEnv * base * ambientLight + kaputBrdf(n, v, l, base, r, m, f0) * sunLight + envSpec +
                 kaputPointLights(renderPos, n, v, base, r, m, f0);
    return toGamma(color);
}
vec3 shade(vec3 albedo, vec3 normal, vec3 renderPos, float roughness, float metallic) {
    float sunVisibility = dot(normal, frame.sunDir.xyz) > 0.0 ? shadowFactor(renderPos, normalize(normal)) : 0.0;
    return shadeShadowed(albedo, normal, renderPos, roughness, metallic, sunVisibility);
}

// Proste oswietlenie (bez cieni i odbic) - zostawione dla zgodnosci starych shaderow.
vec3 applyLighting(vec3 albedo, vec3 normal) {
    float ambient = frame.sunDir.w;
    float diffuse = max(dot(normalize(normal), normalize(frame.sunDir.xyz)), 0.0);
    return albedo * (ambient + (1.0 - ambient) * diffuse);
}

// Oswietlenie silnika z cieniami (matowa powierzchnia): shade(albedo, normal, renderPos, 0.8, 0.0).
vec3 applyLighting(vec3 albedo, vec3 normal, vec3 renderPos) {
    return shade(albedo, normal, renderPos, 0.8, 0.0);
}

vec3 applyFog(vec3 color, vec3 renderPos) {
    float d = length(renderPos - frame.cameraPos.xyz);
    float fog = 1.0 - exp(-pow(d * frame.skyFog.a, 2.0));
    vec3 dir = renderPos - frame.cameraPos.xyz;
    // Mgla w kolorze nieba w tym kierunku (pod horyzontem: horyzont) - plynne przejscie w niebo.
    vec3 fogColor = kaputSky(vec3(dir.x, max(dir.y, 0.0), dir.z), 0.0);
    return mix(color, fogColor, clamp(fog, 0.0, 1.0));
}

// --- Kopia sceny (do wody, szkla, refrakcji). uv: (0,0) = lewy gorny rog obrazu.
bool sceneAvailable() { return frame.sceneParams.x > 0.5; }

// Punkt w przestrzeni renderowania -> uv na ekranie (xy) i glebia reverse-Z (z).
vec3 kaputProject(vec3 renderPos) {
    vec4 clip = frame.viewProj * vec4(renderPos, 1.0);
    vec3 ndc = clip.xyz / max(clip.w, 1e-6);
    return vec3(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5, ndc.z);
}
vec2 screenUv(vec3 renderPos) { return kaputProject(renderPos).xy; }

// Pozycja (przestrzen renderowania) z uv i glebi reverse-Z.
vec3 kaputUnproject(vec2 uv, float depth) {
    vec4 p = frame.invViewProj * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, max(depth, 1e-7), 1.0);
    return p.xyz / p.w;
}
float kaputSceneRawDepth(vec2 uv) { return textureLod(kaputSceneDepth, uv, 0.0).r; }
// Promien kamery przez punkt ekranu (kierunek nienormowany, cameraPos + ray * t): z dalekiego punktu (~3 km), nie
// z bliskiej plaszczyzny - ta jest 0,1 m od kamery i daleko od poczatku ukladu (do 2 km, FloatingOrigin) dokladnosc
// float przesuwala promien o kilka pikseli.
vec3 kaputViewRay(vec2 uv) { return kaputUnproject(uv, 3e-5) - frame.cameraPos.xyz; }
vec3 scenePosition(vec2 uv) { return kaputUnproject(uv, kaputSceneRawDepth(uv)); }
// Odleglosc (m) od kamery do nieprzezroczystej powierzchni w uv; niebo = 1e7.
float sceneDepth(vec2 uv) {
    float d = kaputSceneRawDepth(uv);
    return d <= 0.0 ? 1e7 : length(kaputUnproject(uv, d) - frame.cameraPos.xyz);
}
// Kolor sceny (liniowy HDR); blur 0 = ostry, 1 = najmocniej rozmyty (mipy).
vec3 kaputSceneColorLinear(vec2 uv, float blur) {
    return textureLod(kaputSceneColor, uv, clamp(blur, 0.0, 1.0) * max(frame.sceneParams.y - 1.0, 0.0)).rgb;
}
// Kolor sceny "jak na ekranie" (jak inne kolory w shaderach, moze przekraczac 1).
vec3 sceneColor(vec2 uv, float blur) { return toGamma(kaputSceneColorLinear(uv, blur)); }
vec3 sceneColor(vec2 uv) { return sceneColor(uv, 0.0); }

// Odbicie w przestrzeni ekranu (SSR): marsz promienia po glebi sceny. Zwraca rgb (liniowe) i a = pewnosc
// trafienia (0 = uzyj nieba). Dziala tylko po kopii sceny (woda, przezroczyste).
vec4 kaputScreenReflection(vec3 renderPos, vec3 dir, float jitter) {
    if (frame.sceneParams.x < 0.5 || frame.sceneParams.z < 0.5) return vec4(0.0);
    float dist = length(renderPos - frame.cameraPos.xyz);
    float stepLen = clamp(dist * 0.06, 0.4, 40.0);
    vec3 p = renderPos + dir * stepLen * jitter;
    for (int i = 0; i < 28; ++i) {
        p += dir * stepLen;
        stepLen *= 1.12;
        vec3 s = kaputProject(p);
        if (s.x < 0.0 || s.x > 1.0 || s.y < 0.0 || s.y > 1.0 || s.z <= 0.0) break;
        float sceneD = kaputSceneRawDepth(s.xy);
        if (sceneD <= 0.0) continue; // niebo
        vec3 hit = kaputUnproject(s.xy, sceneD);
        float rayDist = length(p - frame.cameraPos.xyz);
        float hitDist = length(hit - frame.cameraPos.xyz);
        float diff = rayDist - hitDist;
        if (diff > 0.0 && diff < stepLen * 2.5) {
            vec2 edge = smoothstep(vec2(0.0), vec2(0.08), s.xy) * smoothstep(vec2(0.0), vec2(0.08), 1.0 - s.xy);
            float conf = edge.x * edge.y * (1.0 - float(i) / 28.0);
            return vec4(kaputSceneColorLinear(s.xy, 0.0), conf);
        }
    }
    return vec4(0.0);
}

// Zapis do obrazu sceny: kolory w shaderach sa "jak na ekranie" (gamma, moga przekraczac 1), a obraz sceny
// jest liniowy HDR (ekspozycja i tonemapping na koncu klatki). Wbudowane shadery i szablon materialow
// zapisuja wynik przez te funkcje.
vec4 kaputOutput(vec3 color, float alpha) { return vec4(toLinear(color), alpha); }
