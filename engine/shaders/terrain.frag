#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in float vHeight;
layout(location = 3) in vec2 vTile;

layout(push_constant) uniform Push {
    vec4 chunkOffset;
    vec4 tile;
    vec4 layers;
} pc;

// Warstwy terenu (assets/textures/terrain/*.png) - mieszane wg wysokosci i nachylenia (splatting).
layout(set = 1, binding = 0) uniform sampler2D texGrass;
layout(set = 1, binding = 1) uniform sampler2D texRock;
layout(set = 1, binding = 2) uniform sampler2D texSand;
layout(set = 1, binding = 3) uniform sampler2D texSnow;

layout(location = 0) out vec4 outColor;

// vTile jest liczone modulo 2952 m (TerrainRenderer: kTilePeriod) - wszystkie skale tekstur i szumu musza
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

// Skala na stokach: rzut z trzech osi (bez rozciagania na stromych scianach).
vec3 rockLayer(vec3 p, vec3 n) {
    vec3 w = pow(abs(n), vec3(4.0));
    w /= (w.x + w.y + w.z);
    vec3 x = texture(texRock, p.zy / 9.0).rgb;
    vec3 y = texture(texRock, p.xz / 9.0).rgb;
    vec3 z = texture(texRock, p.xy / 9.0).rgb;
    return x * w.x + y * w.y + z * w.z;
}

// Mieszanie warstw z uwzglednieniem ich "wysokosci" (jasnosci tekstury): wyzsze ziarna wystaja pierwsze,
// wiec granica piasek/trawa/skala jest nieregularna, a nie rozmytym gradientem.
float heightBlend(float f, float ha, float hb) {
    const float depth = 0.3;
    float a = ha + (1.0 - f), b = hb + f;
    float m = max(a, b) - depth;
    float wa = max(a - m, 0.0), wb = max(b - m, 0.0);
    return wb / max(wa + wb, 1e-4);
}

// Normalna z mapy wysokosci liczonej w pikselu (bump mapping bez tangentow, Mikkelsen 2010).
vec3 bump(vec3 pos, vec3 n, float height) {
    vec3 dpdx = dFdx(pos), dpdy = dFdy(pos);
    float dhdx = dFdx(height), dhdy = dFdy(height);
    vec3 r1 = cross(dpdy, n), r2 = cross(n, dpdx);
    float det = dot(dpdx, r1);
    vec3 grad = sign(det) * (dhdx * r1 + dhdy * r2);
    return normalize(abs(det) * n - grad);
}

// Kaustyki: jasne, falujace linie swiatla zalamanego przez fale na dnie.
float caustics(vec2 p, float t) {
    float a = wnoise(p + vec2(t * 0.35, t * 0.21), 3.0);
    float b = wnoise(p.yx * vec2(1.0, -1.0) + vec2(-t * 0.27, t * 0.31), 3.0);
    return pow(1.0 - abs(a + b - 1.0), 10.0);
}

void main() {
    vec3 n0 = normalize(vNormal);
    float slope = 1.0 - n0.y;
    bool water = pc.tile.z > 0.5;

    const vec3 sand  = vec3(0.76, 0.70, 0.50);
    const vec3 grass = vec3(0.25, 0.45, 0.18);
    const vec3 rock  = vec3(0.42, 0.40, 0.38);
    const vec3 snow  = vec3(0.92, 0.94, 0.97);

    // Warstwy (zawsze liczone - pochodne ekranowe nizej wymagaja jednolitego przeplywu).
    vec3 cSand = pc.layers.z > 0.5 ? untiled(texSand, vTile, 6.0, 9.0) : sand;
    vec3 cGrass = pc.layers.x > 0.5 ? mix(untiled(texGrass, vTile, 6.0, 9.0), texture(texGrass, vTile / 41.0).rgb, 0.35)
                                    : grass;
    vec3 cRock = pc.layers.y > 0.5 ? rockLayer(vec3(vTile.x, vHeight, vTile.y), n0) : rock;
    vec3 cSnow = pc.layers.w > 0.5 ? untiled(texSnow, vTile, 8.0, 12.0) : snow;

    // Zmiennosc w duzej skali: jasniejsze/ciemniejsze laty, suchsza trawa - teren nie wyglada jak jedna tekstura.
    float macro = wnoise(vTile, 72.0) * 0.6 + wnoise(vTile, 246.0) * 0.4;
    float dry = smoothstep(0.45, 0.8, wnoise(vTile, 41.0) * 0.5 + macro * 0.5);
    cGrass *= mix(vec3(1.0), vec3(1.25, 1.12, 0.62), dry * 0.55);
    cGrass *= mix(0.82, 1.12, macro);
    cSand *= mix(0.9, 1.08, wnoise(vTile, 18.0));
    float edge = (wnoise(vTile, 12.0) - 0.5) * 5.0 + (wnoise(vTile, 3.0) - 0.5) * 1.5; // nieregularne granice

    vec3 c;
    float roughness = 0.9;
    float h = 0.5;
    if (vHeight < 0.0 && !water) { // bez wody: dno zaznaczone kolorem wody (jak dawniej)
        const vec3 deep = vec3(0.10, 0.28, 0.45);
        c = mix(deep, deep * 0.5, clamp(-vHeight / 80.0, 0.0, 1.0));
    } else {
        float fGrass = heightBlend(smoothstep(2.0, 10.0, vHeight + edge), luma(cSand), luma(cGrass) * 1.2);
        c = mix(cSand, cGrass, fGrass);
        h = mix(luma(cSand), luma(cGrass), fGrass);
        float fRock = heightBlend(smoothstep(0.25, 0.45, slope + edge * 0.02), h, luma(cRock) + 0.15);
        c = mix(c, cRock, fRock);
        h = mix(h, luma(cRock) * 1.6, fRock);
        float fSnow = smoothstep(170.0, 230.0, vHeight + edge * 6.0) * (1.0 - smoothstep(0.35, 0.6, slope));
        c = mix(c, cSnow, fSnow);
        roughness = mix(0.95, 0.55, fSnow); // snieg lekko blyszczy
        if (water) {
            // Mokry piasek przy linii wody: ciemniejszy i gladszy (odbija niebo).
            float wet = 1.0 - smoothstep(0.05, 0.45, vHeight + (wnoise(vTile, 3.0) - 0.5) * 0.15);
            c *= mix(1.0, 0.62, wet);
            roughness = mix(roughness, 0.3, wet);
        }
    }

    // Detal: wypuklosci z jasnosci tekstur (drobny relief) - wygasa z odlegloscia razem z mipami.
    float dist = length(vPos - frame.cameraPos.xyz);
    float bumpScale = mix(0.06, 0.0, smoothstep(40.0, 250.0, dist));
    vec3 n = bump(vPos, n0, h * bumpScale);

    vec3 lit = toLinear(shade(c, n, vPos, roughness, 0.0));
    if (water && vHeight < 0.0) {
        float depth = -vHeight;
        float fade = exp(-depth * 0.25) * (1.0 - exp(-depth * 3.0));
        vec3 l = normalize(frame.sunDir.xyz);
        float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
        float sunAmount = (1.0 - ambient) * max(l.y, 0.0) * shadowFactor(vPos, n0);
        lit += toLinear(c) * toLinear(sunColor()) * sunAmount * caustics(vTile, frame.time.x) * 1.6 * fade;
    }
    outColor = kaputOutput(applyFog(toGamma(lit), vPos), 1.0);
}
