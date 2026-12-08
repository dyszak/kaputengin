#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"
#include "common/ocean.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) centroid in vec2 vTile; // centroid: przy MSAA probka zawsze w trojkacie (test dziury LOD)
layout(location = 2) in float vHeight;
layout(location = 3) flat in vec3 vHole;

layout(push_constant) uniform Push {
    vec4 origin;
    vec4 params; // x = poziom wody, y = stan morza, z = kat wiatru, w = zasieg
    vec4 color;
} pc;

layout(location = 0) out vec4 outColor;

// Hash bez sin() - stabilny takze dla duzych wspolrzednych (tysiace metrow).
float h2(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(h2(i), h2(i + vec2(1, 0)), u.x), mix(h2(i + vec2(0, 1)), h2(i + vec2(1, 1)), u.x), u.y);
}
// Piana: komorkowy wzor (babelki i smugi), plynie powoli.
float foamPattern(vec2 p, float t) {
    float a = vnoise(p * 1.7 + vec2(t * 0.15, -t * 0.11));
    float b = vnoise(mat2(0.8, -0.6, 0.6, 0.8) * p * 4.3 - vec2(t * 0.21, t * 0.17));
    float c = vnoise(mat2(0.8, 0.6, -0.6, 0.8) * p * 9.7 + vec2(t * 0.3, t * 0.1));
    return a * 0.55 + b * 0.3 + c * 0.15;
}
// Koronka piany: siec jasnych nitek (grzbiety szumu), im wiekszy coverage, tym gesciej, przy 1 - pelna piana.
float foamLace(vec2 p, float t, float coverage) {
    float r1 = 1.0 - abs(vnoise(p * 2.3 + vec2(t * 0.12, -t * 0.09)) * 2.0 - 1.0);
    float r2 = 1.0 - abs(vnoise(mat2(0.8, -0.6, 0.6, 0.8) * p * 5.9 - vec2(t * 0.2, t * 0.14)) * 2.0 - 1.0);
    float lace = r1 * 0.6 + r2 * 0.4 + vnoise(p * 13.0) * 0.15;
    float c = clamp(coverage, 0.0, 1.0);
    return smoothstep(1.05 - c * 0.95, 1.2 - c * 0.85, lace) * smoothstep(0.0, 0.15, c);
}

void main() {
    // Ten fragment pokrywa juz poziom drobniejszy (pierscienie LOD).
    if (vHole.z > 0.0) {
        vec2 d = abs(vTile - vHole.xy);
        if (max(d.x, d.y) < vHole.z * 0.999) discard;
    }

    float t = frame.time.x;
    vec3 toCam = frame.cameraPos.xyz - vPos;
    float dist = length(toCam);
    vec3 v = toCam / max(dist, 1e-4);
    bool below = frame.cameraPos.y < vPos.y - 0.05; // kamera pod woda

    // Normalna i sciskanie powierzchni (jakobian) liczone w pikselu ze wszystkich fal - niezalezne od siatki.
    // Fale mniejsze niz kilka pikseli wygaszamy, a ich nachylenie przechodzi w szorstkosc (blysk slonca w oddali).
    // Rozmiar piksela na wodzie z odleglosci i kata (fwidth(vTile) jest staly w trojkacie - dawal schodki).
    float footprint = dist * frame.viewport.w * 1.4 / sqrt(max(abs(v.y), 0.05));
    vec3 n = vec3(0.0, 1.0, 0.0);
    float jxx = 1.0, jzz = 1.0, jxz = 0.0;
    float lostSlope = 0.0, ampSum = 0.0;
    for (int i = 0; i < kOceanWaves; ++i) {
        OceanWave w = oceanWave(i, pc.params.y, pc.params.z);
        ampSum += w.amp;
        float f = smoothstep(2.0, 6.0, w.lambda / footprint);
        float slope = w.amp * w.k;
        lostSlope += (1.0 - f) * 0.5 * slope * slope;
        if (f <= 0.0) continue;
        float ph = oceanPhase(w, vTile, t, i);
        float c = cos(ph), s = sin(ph);
        n.x -= f * w.dir.x * slope * c;
        n.z -= f * w.dir.y * slope * c;
        n.y -= f * w.chop * s;
        jxx -= f * w.chop * w.dir.x * w.dir.x * s;
        jzz -= f * w.chop * w.dir.y * w.dir.y * s;
        jxz -= f * w.chop * w.dir.x * w.dir.y * s;
    }
    n = normalize(n);
    float jacobian = jxx * jzz - jxz * jxz; // < 1: grzbiet sie zaciesnia, ~0: fala sie lamie
    if (below) n = -n;

    vec3 l = normalize(frame.sunDir.xyz);
    float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
    float shadow = shadowFactor(vPos, vec3(0.0, 1.0, 0.0));
    vec3 sun = toLinear(sunColor());
    vec3 skyLin = toLinear(frame.skyFog.rgb);
    vec3 tint = toLinear(pc.color.rgb);
    vec3 sunLight = sun * (1.0 - ambient) * shadow;
    // Swiatlo rozproszone w toni (kolor glebi): otoczenie + slonce wpadajace pod powierzchnie.
    vec3 deep = tint * (ambient * mix(vec3(1.0), skyLin / max(dot(skyLin, vec3(0.33)), 0.05), 0.3) +
                        (1.0 - ambient) * max(l.y, 0.0) * mix(0.35, 1.0, shadow) * sun);
    deep += kaputPointLights(vPos, vec3(0.0, 1.0, 0.0), v, tint, 1.0, 0.0, vec3(0.0)) * 0.3;
    // Przeswit przez grzbiety fal pod slonce (turkus w cienkiej wodzie).
    float crest = clamp(vHeight / max(ampSum * 0.6, 0.05), 0.0, 1.0);
    vec3 sssTint = mix(tint, vec3(0.08, 0.55, 0.45), 0.55);
    deep += sssTint * sunLight * (pow(max(dot(-v, l), 0.0), 3.0) * 1.6 + 0.15) * crest * crest;

    float ndv = clamp(abs(dot(n, v)), 0.0, 1.0);
    float fresnel = below ? 0.0 : 0.02 + 0.98 * pow(1.0 - ndv, 5.0);

    // Odbicie: niebo (bez tarczy slonca - robi ja odblask GGX), a gdzie sie da - scena (SSR).
    vec3 r = reflect(-v, n);
    r.y = abs(r.y);
    vec3 reflection;
    if (environmentAvailable()) {
        reflection = kaputEnvironment(r, 0.0); // niebo z chmurami wolumetrycznymi (IBL)
    } else {
        reflection = toLinear(kaputSky(r, 0.0));
        vec4 cloudRefl = kaputClouds(vPos, r, 0, 0.0); // plaska warstwa - tanio
        reflection = reflection * cloudRefl.a + cloudRefl.rgb;
    }
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec4 ssr = kaputScreenReflection(vPos, normalize(mix(r, reflect(-v, vec3(0.0, 1.0, 0.0)), 0.6)), jitter);
    reflection = mix(reflection, ssr.rgb, ssr.a);
    // Odblask slonca i lamp (GGX). Szorstkosc rosnie z wygaszonymi falami: w oddali szeroka sciezka blyskow.
    float alpha = sqrt(0.0036 + 2.0 * lostSlope);
    float rough = clamp(sqrt(alpha), 0.06, 0.6);
    vec3 specular = kaputBrdf(n, v, l, vec3(0.0), rough, 0.0, vec3(0.02)) * sunLight;
    specular += kaputPointLights(vPos, n, v, vec3(0.0), rough, 0.0, vec3(0.02));
    if (below) specular = vec3(0.0);

    // Metnosc -> wspolczynnik pochlaniania (na metr): czerwien znika najszybciej, kolor wody najwolniej.
    float murk = clamp(pc.color.a, 0.0, 1.0);
    float density = 0.01 + 0.45 * murk * murk;
    vec3 sigma = density * (vec3(1.12) - tint / max(max(tint.r, max(tint.g, tint.b)), 1e-3) * 0.95);

    vec3 color;
    float foam = 0.0;
    float shoreFade = 1.0;
    if (sceneAvailable()) {
        // Refrakcja: obraz za woda przesuniety zgodnie z falami, bardziej rozmyty im glebiej.
        vec2 uv = gl_FragCoord.xy * frame.viewport.zw;
        float rawD = kaputSceneRawDepth(uv);
        vec3 behind = rawD > 0.0 ? kaputUnproject(uv, rawD) : vPos - v * 1e5;
        float path = max(length(behind - vPos), 0.0);
        if (dot(behind - frame.cameraPos.xyz, -v) < dist) path = 0.0; // obiekt przed woda (krawedz MSAA)
        vec2 refrUv = uv + n.xz * (0.04 / (1.0 + dist * 0.03)) * clamp(path * 0.5, 0.0, 1.0);
        float rawD2 = kaputSceneRawDepth(refrUv);
        vec3 behind2 = rawD2 > 0.0 ? kaputUnproject(refrUv, rawD2) : vPos - v * 1e5;
        if (dot(behind2 - frame.cameraPos.xyz, -v) > dist) { // tylko to, co naprawde jest pod woda
            uv = refrUv;
            behind = behind2;
            path = length(behind - vPos);
        }
        float vertical = below ? 0.0 : max(vPos.y - behind.y, 0.0);
        vec3 transmit = exp(-sigma * (path + vertical));
        vec3 refracted = kaputSceneColorLinear(uv, clamp(path * 0.02, 0.0, 0.5));
        vec3 under = refracted * transmit + deep * (1.0 - transmit);
        color = mix(under, reflection, fresnel) + specular;

        // Piana przy brzegu: pasy naplywajace na lad + linia brzegu. Glebokosc dna liczona od spokojnego poziomu
        // morza (gladka), nie od pofalowanej siatki.
        if (!below && rawD > 0.0) {
            float seaDepth = max(pc.params.x - behind.y, 0.0);
            float shallow = 1.0 - smoothstep(0.0, 0.45 + ampSum * 0.25, seaDepth);
            float pattern = foamPattern(vTile, t);
            float bands = sin(seaDepth * 9.0 / (1.0 + ampSum) - t * 1.4 + foamPattern(vTile * 0.6, t) * 5.0) * 0.5 + 0.5;
            foam = shallow * shallow * smoothstep(0.62, 0.9, pattern * 0.55 + bands * 0.5);
            foam = max(foam, (1.0 - smoothstep(0.0, 0.06, vertical)) * smoothstep(0.35, 0.6, pattern) * 0.8);
            shoreFade = smoothstep(0.0, 1.5, seaDepth);
        }
    } else {
        // Bez kopii sceny: dawna woda polprzezroczysta.
        color = mix(deep, reflection, fresnel) + specular;
    }
    // Biale grzywy tam, gdzie fala sie zaciesnia (jakobian) - porwane wzorem piany, smugi wzdluz wiatru.
    vec2 wind = vec2(cos(pc.params.z), sin(pc.params.z));
    vec2 streak = vec2(dot(vTile, wind), dot(vTile, vec2(-wind.y, wind.x))) * vec2(0.35, 1.2);
    float breakup = foamPattern(streak, t);
    float cover = smoothstep(0.7, 0.05, jacobian + (breakup - 0.5) * 0.4);    // grzywa na lamiacym sie grzbiecie
    cover = max(cover, smoothstep(0.95, 0.5, jacobian) * 0.55 * breakup);      // rozlewajace sie resztki
    float whitecap = foamLace(streak, t, cover);
    foam = max(foam, whitecap * shoreFade);
    foam *= 1.0 - smoothstep(400.0, 1500.0, dist) * 0.6;
    vec3 foamLight = sun * (1.0 - ambient) * max(l.y, 0.0) * mix(0.4, 1.0, shadow) + skyLin * ambient * 1.2;
    color = mix(color, vec3(0.9) * foamLight, clamp(foam, 0.0, 1.0) * (below ? 0.0 : 1.0));

    float outAlpha = sceneAvailable() ? 1.0 : clamp(mix(murk, 1.0, fresnel) + dot(specular, vec3(0.33)), 0.0, 1.0);
    outColor = kaputOutput(applyFog(toGamma(color), vPos), outAlpha);
}
