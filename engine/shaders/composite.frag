#version 450
// Koniec klatki: [wyostrzanie po upscalingu TAA] + HDR sceny + bloom -> ekspozycja -> balans bieli -> tonemapping ACES -> kontrast, nasycenie,
// winieta -> gamma (swapchain UNORM) + dithering (bez pasow na gradientach nieba).
layout(set = 0, binding = 0) uniform sampler2D hdr;
layout(set = 0, binding = 1) uniform sampler2D bloomTex;
layout(set = 0, binding = 2) readonly buffer Exposure {
    float exposure;
    float avgLum;
    float target;
    float pad;
} ex;

layout(push_constant) uniform Push {
    vec4 a; // x = sila bloomu, y = kontrast, z = nasycenie, w = temperatura (-1 zimno .. 1 cieplo)
    vec4 b; // x = winieta, y = czas (dithering), z = tonemapping (0 = ACES, 1 = brak), w = 1 / liczba poziomow bloomu
    vec4 c; // x = sila wyostrzania (0 = brak)
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

// ACES (dopasowanie RRT+ODT, Stephen Hill).
vec3 acesFitted(vec3 c) {
    const mat3 inM = mat3(0.59719, 0.07600, 0.02840, 0.35458, 0.90834, 0.13383, 0.04823, 0.01566, 0.83777);
    const mat3 outM = mat3(1.60475, -0.10208, -0.00327, -0.53108, 1.10813, -0.07276, -0.07367, -0.00605, 1.07602);
    c = inM * c;
    c = (c * (c + 0.0245786) - 0.000090537) / (c * (0.983729 * c + 0.4329510) + 0.238081);
    return clamp(outM * c, 0.0, 1.0);
}

float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }

void main() {
    vec3 c = texture(hdr, vUv).rgb;
    if (pc.c.x > 0.0) {
        // Wyostrzanie ograniczone do zakresu sasiadow (bez obwodek i przestrzeliwania jasnych miejsc).
        vec2 t = 1.0 / vec2(textureSize(hdr, 0));
        vec3 n = texture(hdr, vUv + vec2(0.0, -t.y)).rgb, s = texture(hdr, vUv + vec2(0.0, t.y)).rgb;
        vec3 e = texture(hdr, vUv + vec2(t.x, 0.0)).rgb, w = texture(hdr, vUv + vec2(-t.x, 0.0)).rgb;
        vec3 lo = min(c, min(min(n, s), min(e, w))), hi = max(c, max(max(n, s), max(e, w)));
        vec3 sharp = c + (c - (n + s + e + w) * 0.25) * pc.c.x * 2.0;
        c = clamp(sharp, lo, hi);
    }
    if (pc.a.x > 0.0) c = mix(c, texture(bloomTex, vUv).rgb * pc.b.w, pc.a.x);
    c *= ex.exposure;
    float t = pc.a.w;
    c *= vec3(1.0 + 0.12 * t, 1.0, 1.0 - 0.12 * t);
    c = pc.b.z < 0.5 ? acesFitted(c) : clamp(c, 0.0, 1.0);
    c = pow(c, vec3(1.0 / 2.2));
    float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(luma), c, pc.a.z);
    c = clamp((c - 0.5) * pc.a.y + 0.5, 0.0, 1.0);
    vec2 d = vUv - 0.5;
    c *= 1.0 - pc.b.x * smoothstep(0.25, 0.75, dot(d, d) * 2.0);
    c += (hash(gl_FragCoord.xy + fract(pc.b.y) * 61.0) - 0.5) / 255.0;
    outColor = vec4(c, 1.0);
}
