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
    vec4 shadowParams;      // x = wlaczone, y = 1 / rozmiar mapy, z = zasieg (m), w = sila
} frame;

// Mapa cieni slonca (warstwa = kaskada). Uzywaj przez shadowFactor().
layout(set = 0, binding = 1) uniform sampler2DArrayShadow kaputShadowMap;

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
    c += sc * smoothstep(0.99955, 0.9998, sd) * 3.0 * sunDisk; // tarcza
    return c;
}
vec3 skyColor(vec3 dir) { return kaputSky(dir, 1.0); }

// 1 = w pelnym sloncu, 0 = w cieniu. renderPos = pozycja w przestrzeni renderowania, normal = normalna.
float shadowFactor(vec3 renderPos, vec3 normal) {
    if (frame.shadowParams.x < 0.5) return 1.0;
    float d = length(renderPos - frame.cameraPos.xyz);
    if (d >= frame.shadowParams.z) return 1.0;
    int c = 3;
    for (int i = 0; i < 4; ++i) {
        if (d < frame.cascadeSplits[i]) { c = i; break; }
    }
    vec3 n = normalize(normal);
    float ndl = clamp(dot(n, normalize(frame.sunDir.xyz)), 0.0, 1.0);
    // Przesuniecie wzdluz normalnej (o teksele) usuwa "tradzik cieni" bez odklejania cienia od obiektu.
    vec3 p = renderPos + n * frame.cascadeTexel[c] * (1.0 + 2.0 * (1.0 - ndl));
    vec4 s = frame.shadowMatrices[c] * vec4(p, 1.0);
    vec2 uv = s.xy * 0.5 + 0.5;
    float ts = frame.shadowParams.y;
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            sum += texture(kaputShadowMap, vec4(uv + vec2(x, y) * ts, float(c), s.z));
    float lit = sum / 9.0;
    float fade = smoothstep(0.8, 1.0, d / frame.shadowParams.z);
    return mix(1.0, mix(lit, 1.0, fade), frame.shadowParams.w);
}

// Oswietlenie PBR (GGX): slonce z cieniem + swiatlo otoczenia z nieba + odbicie nieba.
// albedo w kolorach jak na ekranie (gamma), wynik tez - gotowy do applyFog.
vec3 shade(vec3 albedo, vec3 normal, vec3 renderPos, float roughness, float metallic) {
    vec3 n = normalize(normal);
    vec3 v = normalize(frame.cameraPos.xyz - renderPos);
    vec3 l = normalize(frame.sunDir.xyz);
    vec3 base = toLinear(albedo);
    float r = clamp(roughness, 0.04, 1.0);
    float m = clamp(metallic, 0.0, 1.0);
    float a = r * r;
    vec3 h = normalize(l + v);
    float ndl = max(dot(n, l), 0.0);
    float ndv = max(dot(n, v), 1e-4);
    float ndh = max(dot(n, h), 0.0);
    float vdh = max(dot(v, h), 0.0);
    vec3 f0 = mix(vec3(0.04), base, m);

    float a2 = a * a;
    float dd = ndh * ndh * (a2 - 1.0) + 1.0;
    float D = a2 / (KAPUT_PI * dd * dd);
    float k = (r + 1.0) * (r + 1.0) / 8.0;
    float G = (ndl / (ndl * (1.0 - k) + k)) * (ndv / (ndv * (1.0 - k) + k));
    vec3 F = f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
    vec3 specular = D * G * F / (4.0 * ndl * ndv + 1e-4);
    vec3 kd = (1.0 - F) * (1.0 - m);

    float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
    float shadow = ndl > 0.0 ? shadowFactor(renderPos, n) : 0.0;
    vec3 sunLight = toLinear(sunColor()) * (1.0 - ambient) * ndl * shadow;

    vec3 sky = toLinear(frame.skyFog.rgb);
    vec3 skyTint = clamp(sky / max(dot(sky, vec3(0.2126, 0.7152, 0.0722)), 0.05), 0.4, 1.6);
    vec3 ambientLight = ambient * mix(vec3(0.75, 0.72, 0.68), skyTint, n.y * 0.5 + 0.5);
    vec3 fEnv = f0 + (max(vec3(1.0 - r), f0) - f0) * pow(1.0 - ndv, 5.0);
    // Odbicie otoczenia: gladkie - niebo w kierunku odbicia, chropowate - usrednione swiatlo nieba.
    vec3 reflected = toLinear(kaputSky(reflect(-v, n), 1.0 - r));
    vec3 diffuseSky = sky * mix(0.55, 1.0, n.y * 0.5 + 0.5);
    vec3 envSpec = mix(reflected, diffuseSky, r * r) * fEnv * mix(0.6, 1.0, shadow);

    vec3 color = kd * base * (ambientLight + sunLight) + specular * sunLight * KAPUT_PI + envSpec;
    return toGamma(color);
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
