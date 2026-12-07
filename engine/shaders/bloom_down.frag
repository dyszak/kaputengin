#version 450
// Bloom: zmniejszenie o polowe filtrem 13 probek (jak w "Next Generation Post Processing in Call of Duty").
// Pierwszy krok (z obrazu HDR) usrednia grupy wazone 1/(1+jasnosc) - pojedyncze bardzo jasne piksele
// (odblaski) nie migocza ("fireflies").
layout(set = 0, binding = 0) uniform sampler2D src;

layout(push_constant) uniform Push {
    vec4 params; // xy = rozmiar teksela zrodla, z = 1: srednia Karisa (pierwszy krok)
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 karis(vec3 a, vec3 b, vec3 c, vec3 d) {
    float wa = 1.0 / (1.0 + luma(a)), wb = 1.0 / (1.0 + luma(b)), wc = 1.0 / (1.0 + luma(c)), wd = 1.0 / (1.0 + luma(d));
    return (a * wa + b * wb + c * wc + d * wd) / (wa + wb + wc + wd);
}

void main() {
    vec2 t = pc.params.xy;
    vec3 a = texture(src, vUv + t * vec2(-2, -2)).rgb;
    vec3 b = texture(src, vUv + t * vec2(0, -2)).rgb;
    vec3 c = texture(src, vUv + t * vec2(2, -2)).rgb;
    vec3 d = texture(src, vUv + t * vec2(-2, 0)).rgb;
    vec3 e = texture(src, vUv).rgb;
    vec3 f = texture(src, vUv + t * vec2(2, 0)).rgb;
    vec3 g = texture(src, vUv + t * vec2(-2, 2)).rgb;
    vec3 h = texture(src, vUv + t * vec2(0, 2)).rgb;
    vec3 i = texture(src, vUv + t * vec2(2, 2)).rgb;
    vec3 j = texture(src, vUv + t * vec2(-1, -1)).rgb;
    vec3 k = texture(src, vUv + t * vec2(1, -1)).rgb;
    vec3 l = texture(src, vUv + t * vec2(-1, 1)).rgb;
    vec3 m = texture(src, vUv + t * vec2(1, 1)).rgb;
    vec3 r;
    if (pc.params.z > 0.5) {
        r = karis(j, k, l, m) * 0.5 + (karis(a, b, d, e) + karis(b, c, e, f) + karis(d, e, g, h) + karis(e, f, h, i)) * 0.125;
    } else {
        r = (j + k + l + m) * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + e * 0.125;
    }
    outColor = vec4(max(r, vec3(0.0)), 1.0);
}
