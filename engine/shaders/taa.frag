#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// TAA: biezacy obraz (z przesunieciem subpikselowym) mieszany z historia przerzutowana z poprzedniej klatki.
// Historia ograniczona do zakresu kolorow sasiedztwa (bez smug), mieszanie wazone jasnoscia (bez migotania).
// Ruch: kamera (z glebi, FrameUniforms::prevViewProj) albo wektory ruchu obiektow (velocity - ruchome Party,
// trawa na wietrze). Upscaling (renderScale < 1): wynik i historia w rozdzielczosci okna, kazda probka
// biezacej klatki trafia tam, gdzie naprawde lezy (jitter) - z kolejnych klatek sklada sie pelna rozdzielczosc.
layout(set = 1, binding = 0) uniform sampler2D current;  // obraz sceny (rozdzielczosc renderowania)
layout(set = 1, binding = 1) uniform sampler2D history;  // poprzedni wynik (rozdzielczosc wyniku)
layout(set = 1, binding = 2) uniform sampler2D velocity; // UV poprzedniej klatki - UV teraz; x > 50 = brak

layout(push_constant) uniform Push {
    vec4 a; // x = 1: historia niewazna, y: waga biezacej klatki, z = 1: wektory ruchu wazne, w = 1: upscaling
    vec4 b; // xy: rozmiar wyniku (px), zw: 1 / rozmiar
} pc;

layout(location = 0) out vec4 outColor;

vec3 toYCoCg(vec3 c) {
    return vec3(dot(c, vec3(0.25, 0.5, 0.25)), dot(c, vec3(0.5, 0.0, -0.5)), dot(c, vec3(-0.25, 0.5, -0.25)));
}
vec3 fromYCoCg(vec3 c) { return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }

// Catmull-Rom z 5 probek dwuliniowych - ostrzejsza historia niz zwykle filtrowanie.
vec3 sampleHistory(vec2 uv) {
    vec2 size = pc.b.xy;
    vec2 pos = uv * size;
    vec2 c = floor(pos - 0.5) + 0.5;
    vec2 f = pos - c;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 t0 = (c - 1.0) / size, t3 = (c + 2.0) / size, t12 = (c + w2 / w12) / size;
    vec3 r = texture(history, vec2(t12.x, t0.y)).rgb * (w12.x * w0.y) + texture(history, vec2(t0.x, t12.y)).rgb * (w0.x * w12.y) +
             texture(history, t12).rgb * (w12.x * w12.y) + texture(history, vec2(t3.x, t12.y)).rgb * (w3.x * w12.y) +
             texture(history, vec2(t12.x, t3.y)).rgb * (w12.x * w3.y);
    float norm = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(r / norm, vec3(0.0));
}

void main() {
    vec2 inSize = frame.viewport.xy;
    ivec2 isize = ivec2(inSize);
    bool upscale = pc.a.w > 0.5;
    vec2 uv = gl_FragCoord.xy * pc.b.zw; // srodek piksela wyniku (bez jittera)
    // Jitter przesuwa obraz o jitterUv: probka i (srodek i + 0.5) pokazuje to, co bez jittera lezy w i + 0.5 - jitter.
    vec2 jitterUv = vec2(frame.taaParams.x, -frame.taaParams.y) * 0.5;
    vec2 q = (uv + jitterUv) * inSize; // pozycja piksela wyniku we wspolrzednych probek
    ivec2 base = upscale ? ivec2(floor(q)) : ivec2(gl_FragCoord.xy);
    float outPerIn = pc.b.x / inSize.x; // pikseli wyniku na probke

    // Sasiedztwo 3x3 probek: srednia i rozrzut koloru, najblizsza glebia (krawedzie obiektow ida z obiektem),
    // przy upscalingu kolor biezacej klatki w pikselu wyniku (waga wg odleglosci probki w pikselach wyniku).
    vec3 m1 = vec3(0.0), m2 = vec3(0.0);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    float closest = 0.0;
    ivec2 closestPx = clamp(base, ivec2(0), isize - 1);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            ivec2 p = clamp(base + ivec2(x, y), ivec2(0), isize - 1);
            vec3 col = texelFetch(current, p, 0).rgb;
            vec3 c = toYCoCg(col);
            m1 += c;
            m2 += c * c;
            float d = texelFetch(kaputSceneDepth, p, 0).r;
            if (d > closest) { closest = d; closestPx = p; }
            if (upscale) {
                vec2 dist = (vec2(base + ivec2(x, y)) + 0.5 - q) * outPerIn;
                float w = exp(-1.5 * dot(dist, dist));
                sum += col * w;
                wsum += w;
            }
        }
    vec3 mean = m1 / 9.0;
    vec3 sigma = sqrt(max(m2 / 9.0 - mean * mean, vec3(0.0)));
    vec3 cur = upscale ? (wsum > 1e-4 ? sum / wsum : fromYCoCg(mean)) : texelFetch(current, base, 0).rgb;
    float confidence = upscale ? clamp(wsum, 0.0, 1.0) : 1.0; // czy w tej klatce jest probka blisko piksela

    // Gdzie ten punkt byl w poprzedniej klatce: wektor ruchu obiektu albo ruch kamery (niebo = sam kierunek).
    vec2 motion = vec2(0.0);
    bool valid = pc.a.x < 0.5;
    vec2 v = texelFetch(velocity, closestPx, 0).rg;
    if (pc.a.z > 0.5 && v.x < 50.0) {
        motion = v;
    } else {
        vec2 cuv = (vec2(closestPx) + 0.5) / inSize;
        vec4 world = frame.invViewProj * vec4(cuv.x * 2.0 - 1.0, 1.0 - cuv.y * 2.0, closest, 1.0);
        vec4 prev = frame.prevViewProj * world;
        valid = valid && prev.w > 0.0;
        motion = vec2(prev.x / prev.w * 0.5 + 0.5, 0.5 - prev.y / prev.w * 0.5) - (cuv - jitterUv);
    }
    vec2 prevUv = uv + motion;
    valid = valid && all(greaterThanEqual(prevUv, vec2(0.0))) && all(lessThanEqual(prevUv, vec2(1.0)));
    if (!valid) { outColor = vec4(cur, 1.0); return; }

    vec3 hist = toYCoCg(sampleHistory(prevUv));
    // Przyciecie historii do pudelka kolorow sasiedztwa (w strone sredniej). Piksele prawie nieruchome - szersze
    // pudelko: cienka geometria (galazki, liscie w oddali) raz trafia w probki 3x3, raz nie (jitter), a ciasne
    // pudelko przycinaloby historie co klatke w inna strone = miganie. Przy ruchu ciasne (bez smug).
    float still = 1.0 - clamp(length(motion * inSize) / 4.0, 0.0, 1.0);
    float gamma = mix(1.25, 3.0, still);
    vec3 lo = mean - sigma * gamma, hi = mean + sigma * gamma;
    vec3 center = (lo + hi) * 0.5, ext = max((hi - lo) * 0.5, vec3(1e-4));
    vec3 offs = hist - center;
    vec3 unit = abs(offs / ext);
    float m = max(unit.x, max(unit.y, unit.z));
    if (m > 1.0) hist = center + offs / m;
    hist = fromYCoCg(hist);

    // Ruch w pikselach: szybciej odswiezamy, mniej rozmycia. Upscaling: waga wg bliskosci probki.
    float moved = clamp(length(motion * inSize) / 16.0, 0.0, 1.0);
    float alpha = upscale ? clamp(pc.a.y * 2.0 * confidence, 0.02, 1.0) : pc.a.y;
    alpha = mix(alpha, max(alpha, 0.25 * max(confidence, 0.3)), moved);
    alpha *= mix(1.0, 0.5, still); // nieruchome: dluzsza historia (subpikselowe galazki usredniaja sie po jitterze)
    float wc = alpha / (1.0 + dot(cur, vec3(0.2126, 0.7152, 0.0722)));
    float wh = (1.0 - alpha) / (1.0 + dot(hist, vec3(0.2126, 0.7152, 0.0722)));
    outColor = vec4(max((cur * wc + hist * wh) / (wc + wh), vec3(0.0)), 1.0);
}
