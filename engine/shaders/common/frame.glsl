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
    vec4 viewport;          // xy = rozmiar obrazu sceny (px), zw = 1 / rozmiar
    vec4 clusterGrid;       // xyz = liczba klastrow swiatel (kafle X, Y, plastry), w = liczba swiatel
    vec4 clusterDepth;      // x, y = plaster = log(glebokosc) * x + y; z = near, w = far
    vec4 cameraForward;     // xyz = kierunek patrzenia kamery
    mat4 invViewProj;       // odwrotnosc viewProj (glebia ekranu -> pozycja)
    vec4 sceneParams;       // x = kopia sceny dostepna, y = liczba mipow koloru, z = odbicia SSR wlaczone
} frame;

// Mapa cieni slonca (warstwa = kaskada). Uzywaj przez shadowFactor().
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
vec3 shade(vec3 albedo, vec3 normal, vec3 renderPos, float roughness, float metallic) {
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
    float shadow = ndl > 0.0 ? shadowFactor(renderPos, n) : 0.0;
    vec3 sunLight = toLinear(sunColor()) * (1.0 - ambient) * shadow;

    vec3 sky = toLinear(frame.skyFog.rgb);
    vec3 skyTint = clamp(sky / max(dot(sky, vec3(0.2126, 0.7152, 0.0722)), 0.05), 0.4, 1.6);
    vec3 ambientLight = ambient * mix(vec3(0.75, 0.72, 0.68), skyTint, n.y * 0.5 + 0.5);
    vec3 fEnv = f0 + (max(vec3(1.0 - r), f0) - f0) * pow(1.0 - ndv, 5.0);
    // Odbicie otoczenia: gladkie - niebo w kierunku odbicia, chropowate - usrednione swiatlo nieba.
    vec3 reflected = toLinear(kaputSky(reflect(-v, n), 1.0 - r));
    vec3 diffuseSky = sky * mix(0.55, 1.0, n.y * 0.5 + 0.5);
    vec3 envSpec = mix(reflected, diffuseSky, r * r) * fEnv * mix(0.6, 1.0, shadow);

    vec3 kdEnv = (1.0 - fEnv) * (1.0 - m);
    vec3 color = kdEnv * base * ambientLight + kaputBrdf(n, v, l, base, r, m, f0) * sunLight + envSpec +
                 kaputPointLights(renderPos, n, v, base, r, m, f0);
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
