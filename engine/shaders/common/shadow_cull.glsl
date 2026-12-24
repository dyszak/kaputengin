// Odrzucanie rzucajacych cien (1.11b) - jak kaput::shadowReceiverMask (math/ShadowCascades.cpp, test shadowReceivers):
// mapa kaskady obejmuje kule wokol kawalka widoku, czyli kilka razy wiekszy obszar niz kadr. Obiekt, ktorego cien
// (odcinek od obiektu wzdluz -slonce) nie trafia w kadr ani w zakres odleglosci kaskady, nie zmieni obrazu.
// Test zachowawczy, z danych tej klatki. Wymaga: frame.glsl.
#ifndef KAPUT_SHADOW_CULL_GLSL
#define KAPUT_SHADOW_CULL_GLSL

const uint kShadowCascades = 4u;
const float kFoliageShadowReach = 40.0; // m w pionie: cien drzewa przy pomijaniu dalszych kaskad (blizsze i tak go maja)
const float kShadowReach = 4000.0;      // m wzdluz promienia: kadr i odleglosc - cien dowolnie daleki (stoki, niskie slonce)
const float kShadowSampleTexels = 6.0;  // najdalsza probka cienia od piksela (przesuniecie po normalnej + PCF)

// Najmniejsza i najwieksza odleglosc punktu p od odcinka a-b.
vec2 shadowSegmentDistances(vec3 p, vec3 a, vec3 b) {
    vec3 ab = b - a;
    float t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
    return vec2(length(a + ab * t - p), max(length(a - p), length(b - p)));
}

// Maska kaskad, w ktorych cien kuli (c, r) moze byc widoczny.
uint shadowReceiverMask(vec3 c, float r, bool foliage) {
    vec3 sun = normalize(frame.sunDir.xyz);
    float slant = 1.0 / max(sun.y, 0.1);
    vec3 end = c - sun * kShadowReach;
    mat4 m = frame.viewProj;
    vec4 r0 = vec4(m[0][0], m[1][0], m[2][0], m[3][0]);
    vec4 r1 = vec4(m[0][1], m[1][1], m[2][1], m[3][1]);
    vec4 r3 = vec4(m[0][3], m[1][3], m[2][3], m[3][3]);
    vec4 planes[5] = vec4[5](r3 + r0, r3 - r0, r3 + r1, r3 - r1, r3);
    float wide = r + frame.cascadeTexel[3] * kShadowSampleTexels;
    for (int i = 0; i < 5; ++i)
        if (max(dot(planes[i].xyz, c), dot(planes[i].xyz, end)) + planes[i].w < -wide * length(planes[i].xyz)) return 0u;
    vec3 cam = frame.cameraPos.xyz;
    float nearest = shadowSegmentDistances(cam, c, end).x;
    float farthest = foliage ? max(length(c - cam), length(c - sun * (kFoliageShadowReach * slant) - cam)) : 1e30;
    uint mask = 0u;
    for (uint k = 0u; k < kShadowCascades; ++k) {
        float pad = r + frame.cascadeTexel[k] * kShadowSampleTexels;
        if (nearest - pad > frame.cascadeSplits[k]) continue;              // caly cien dalej niz kaskada
        if (k > 0u && farthest + r < frame.cascadeSplits[k - 1u]) continue; // caly cien w blizszych kaskadach
        mat4 sm = frame.shadowMatrices[k];
        vec4 s = sm * vec4(c, 1.0);
        float rr = r * length(vec3(sm[0][0], sm[1][0], sm[2][0]));
        if (abs(s.x) <= 1.0 + rr && abs(s.y) <= 1.0 + rr) mask |= 1u << k;
    }
    return mask;
}

#endif
