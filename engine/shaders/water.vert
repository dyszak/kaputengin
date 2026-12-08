#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"
#include "common/ocean.glsl"

// Woda: pierscienie LOD (clipmapa) wokol kamery, jedna instancja = jeden poziom.
// Wierzcholki leza na stalej siatce w swiecie (poziom l: oczko cell0 * 2^l, srodek przesuwany co 2 oczka),
// wiec przy ruchu kamery nic nie "plywa" ani nie przeskakuje; na zewnetrznym brzegu poziomu nieparzyste
// wierzcholki plynnie przechodza na siatke poziomu grubszego (brak szczelin).
layout(location = 0) in vec2 aGrid; // calkowite -kHalf..kHalf

layout(push_constant) uniform Push {
    vec4 origin; // xy = kamera (x, z) w swiecie modulo okres fal, z = oczko poziomu 0 (m), w = liczba poziomow
    vec4 params; // x = poziom wody wzgledem floating origin, y = stan morza 0..1, z = kat wiatru, w = zasieg (m)
    vec4 color;  // rgb = kolor glebi, a = metnosc
} pc;

layout(location = 0) out vec3 vPos;
layout(location = 1) centroid out vec2 vTile;
layout(location = 2) out float vHeight;
layout(location = 3) flat out vec3 vHole; // xy = srodek dziury (poziom drobniejszy), z = polowa rozmiaru (0 = brak)

const float kHalf = 32.0; // oczek od srodka do brzegu poziomu

vec2 levelCenter(float cell) { return floor(pc.origin.xy / (2.0 * cell)) * (2.0 * cell); }

void main() {
    int level = gl_InstanceIndex;
    float cell = pc.origin.z * exp2(float(level));
    vec2 center = levelCenter(cell);
    float extent = kHalf * cell;
    vec2 cam = pc.origin.xy;

    // Plynne przejscie na grubsza siatke przy zewnetrznym brzegu (wg odleglosci od kamery - ciagle w czasie).
    vec2 g = floor(center / cell + 0.5) + aGrid; // indeks na siatce swiata
    vec2 base = g * cell;
    float cheb = max(abs(base.x - cam.x), abs(base.y - cam.y));
    float morph = clamp((cheb / extent - 0.6) / 0.3, 0.0, 1.0);
    vec2 odd = g - 2.0 * floor(g * 0.5); // 1 dla nieparzystych
    base -= odd * cell * morph;
    vTile = base;

    vHole = vec3(0.0);
    if (level > 0) vHole = vec3(levelCenter(cell * 0.5), kHalf * cell * 0.5);

    vec3 p = vec3(base.x - cam.x + frame.cameraPos.x, pc.params.x, base.y - cam.y + frame.cameraPos.z);
    float dist = max(length(p - frame.cameraPos.xyz), 12.0);
    float t = frame.time.x;
    vec3 offset = vec3(0.0);
    for (int i = 0; i < kOceanWaves; ++i) {
        OceanWave w = oceanWave(i, pc.params.y, pc.params.z);
        // Fale zbyt krotkie dla oczka siatki w tej odleglosci zostaja tylko w normalnych (fragment shader).
        float fade = smoothstep(0.07, 0.16, w.lambda / dist);
        if (fade <= 0.0) continue;
        float ph = oceanPhase(w, base, t, i);
        float c = cos(ph), s = sin(ph);
        float horiz = 0.8 * w.chop / w.k; // nieco lagodniej niz w normalnych (mniej zawinietych trojkatow)
        offset += fade * vec3(horiz * w.dir.x * c, w.amp * s, horiz * w.dir.y * c);
    }
    // Daleko za zasiegiem: woda plaska (horyzont).
    offset *= 1.0 - smoothstep(0.7, 1.0, length(base - cam) / max(pc.params.w, 1.0));
    vHeight = offset.y;
    p += offset;
    vPos = p;
    gl_Position = frame.viewProj * vec4(p, 1.0);
}
