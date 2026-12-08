// Wspolny kod terenu (terrain.frag, grass.vert/frag): szum okresowy, kolor trawy, maska trawy.
// Bez zaleznosci (tez w compute, bez frame.glsl).
#ifndef KAPUT_TERRAIN_GLSL
#define KAPUT_TERRAIN_GLSL

// Wspolrzedne "tile" sa liczone modulo 2952 m (TerrainRenderer: kTilePeriod) - wszystkie skale tekstur i szumu musza
// dzielic ten okres (3, 6, 9, 12, 18, 41, 72, 246...), inaczej na granicy okresu bylby widoczny szew.
const float kPeriod = 2952.0;

float hash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
// Szum wartosci okresowy (okres = kPeriod / cell komorek), cell = rozmiar komorki w metrach.
float wnoise(vec2 p, float cell) {
    float period = kPeriod / cell;
    vec2 q = p / cell;
    vec2 i = floor(q), f = fract(q);
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec2 i0 = mod(i, period), i1 = mod(i + 1.0, period);
    return mix(mix(hash(i0), hash(vec2(i1.x, i0.y)), u.x), mix(hash(vec2(i0.x, i1.y)), hash(i1), u.x), u.y);
}
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

// Tekstura bez widocznego powtarzania: dwie probki (druga obrocona o 90 stopni, w innej skali) mieszane szumem.
vec3 untiled(sampler2D tex, vec2 p, float scale, float scale2) {
    vec3 a = texture(tex, p / scale).rgb;
    vec3 b = texture(tex, vec2(-p.y, p.x) / scale2).rgb;
    float m = smoothstep(0.35, 0.65, wnoise(p, 12.0));
    return mix(a, b, m);
}

// Zmiennosc w duzej skali (0..1): jasniejsze/ciemniejsze laty.
float terrainMacro(vec2 tile) { return wnoise(tile, 72.0) * 0.6 + wnoise(tile, 246.0) * 0.4; }
// Suchosc trawy (0..1).
float terrainDry(vec2 tile, float macro) { return smoothstep(0.45, 0.8, wnoise(tile, 41.0) * 0.5 + macro * 0.5); }
// Nieregularnosc granic warstw (m wysokosci).
float terrainEdge(vec2 tile) { return (wnoise(tile, 12.0) - 0.5) * 5.0 + (wnoise(tile, 3.0) - 0.5) * 1.5; }

// Kolor trawy terenu w punkcie (gamma), z teksturą (hasTexture) lub bez.
vec3 terrainGrassColor(sampler2D tex, bool hasTexture, vec2 tile) {
    vec3 c = hasTexture ? mix(untiled(tex, tile, 6.0, 9.0), texture(tex, tile / 41.0).rgb, 0.35) : vec3(0.25, 0.45, 0.18);
    float macro = terrainMacro(tile);
    c *= mix(vec3(1.0), vec3(1.25, 1.12, 0.62), terrainDry(tile, macro) * 0.55);
    c *= mix(0.82, 1.12, macro);
    return c;
}

// Laka (wspolne dla zdzbel i terenu, ktory w oddali "udaje" trawe - jak dalekie LOD w Ghost of Tsushima):
// latki odcienia w skali kilku-kilkunastu m i powiewy wiatru przesuwane z wiatrem (jasniejsze fale).
const vec2 kWindDir = vec2(0.8, 0.6);
float meadowTone(vec2 tile) { return wnoise(tile, 24.0) * 0.65 + wnoise(tile, 9.0) * 0.35; }
vec3 meadowTint(float tone) { return mix(vec3(0.88, 1.0, 0.9), vec3(1.14, 1.07, 0.8), tone); }
// Powiew (0..1) w chwili t: duze, wolne fale (bez szybkiego migotania przy silnym wietrze).
float meadowGust(vec2 tile, float t) {
    float g = wnoise(tile - kWindDir * (t * 3.5), 24.0) * 0.75 + wnoise(tile - kWindDir * (t * 5.0), 9.0) * 0.25;
    return smoothstep(0.25, 0.85, g);
}
// Mnoznik koloru laki widzianej z daleka: odcien latki, powiew (pochylone zdzbla pokazuja jasniejsza strone),
// pod katem patrzenia widac czubki (jasniej i cieplej). grazing = 1 - |dot(widok, normalna gruntu)|.
vec3 meadowLook(vec2 tile, float t, float wind, float grazing) {
    vec3 m = meadowTint(meadowTone(tile));
    m *= 1.0 + 0.2 * wind * meadowGust(tile, t);
    m *= mix(vec3(1.0), vec3(1.14, 1.12, 0.9), pow(grazing, 3.0) * 0.6);
    return m;
}

// Przyciemnienie gruntu pod trawa (mask = terrainGrassMask): blisko gestwina (0.5), daleko lekko (0.8).
float terrainGrassShade(float mask, float dist, float grassDistance) {
    return mix(1.0, mix(0.5, 0.8, smoothstep(grassDistance * 0.3, grassDistance * 0.95, dist)), mask);
}

// Ile trawy rosnie w punkcie (0..1) - przyblizenie warstw z terrain.frag bez tekstur: trawa powyzej plazy,
// nie na stromych stokach (skala) i nie w sniegu.
float terrainGrassMask(vec2 tile, float height, float slope) {
    float edge = terrainEdge(tile);
    float g = smoothstep(6.0, 10.0, height + edge);
    g *= 1.0 - smoothstep(0.2, 0.34, slope + edge * 0.02);
    g *= 1.0 - smoothstep(150.0, 190.0, height + edge * 6.0);
    return g;
}

#endif
