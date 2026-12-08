#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// SSAO (przyslanianie otoczenia w przestrzeni ekranu) z glebi sceny (kopia przed przezroczystymi).
// Normalna z sasiednich pikseli, probki w polkuli wokol normalnej, porownanie z glebia sceny.
layout(push_constant) uniform Push {
    vec4 a; // x = numer klatki, y = promien (m), z = sila, w = liczba probek
    vec4 b;
} pc;

layout(location = 0) out float outAo;

vec3 positionAt(ivec2 px) {
    float d = texelFetch(kaputSceneDepth, px, 0).r;
    vec2 uv = (vec2(px) + 0.5) * frame.viewport.zw;
    return kaputUnproject(uv, max(d, 1e-7));
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    ivec2 size = ivec2(frame.viewport.xy);
    float d = texelFetch(kaputSceneDepth, px, 0).r;
    if (d <= 0.0) { outAo = 1.0; return; } // niebo
    vec3 p = positionAt(px);
    vec3 cam = frame.cameraPos.xyz;
    float viewDist = length(p - cam);
    float fade = 1.0 - smoothstep(60.0, 160.0, viewDist);
    if (fade <= 0.0) { outAo = 1.0; return; }

    // Normalna: z tej strony, gdzie sasiad blizej (brak bledow na krawedziach obiektow).
    vec3 l = positionAt(clamp(px - ivec2(1, 0), ivec2(0), size - 1)), r = positionAt(clamp(px + ivec2(1, 0), ivec2(0), size - 1));
    vec3 u = positionAt(clamp(px - ivec2(0, 1), ivec2(0), size - 1)), w = positionAt(clamp(px + ivec2(0, 1), ivec2(0), size - 1));
    vec3 dx = length(r - p) < length(p - l) ? r - p : p - l;
    vec3 dy = length(w - p) < length(p - u) ? w - p : p - u;
    vec3 n = normalize(cross(dx, dy));
    if (dot(n, cam - p) < 0.0) n = -n;

    // Losowy obrot zestawu probek: wzor 4x4 + numer klatki (TAA usrednia w czasie).
    float rnd = fract(52.9829189 * fract(dot(vec2(px) + pc.a.x * vec2(5.588238, 5.588238), vec2(0.06711056, 0.00583715))));
    float angle = rnd * 6.2831853;
    vec3 t = normalize(abs(n.y) < 0.99 ? cross(n, vec3(0.0, 1.0, 0.0)) : cross(n, vec3(1.0, 0.0, 0.0)));
    vec3 bt = cross(n, t);
    float radius = pc.a.y * (1.0 + viewDist * 0.01);
    int count = int(pc.a.w);
    vec3 fwd = frame.cameraForward.xyz;
    float occlusion = 0.0;
    for (int i = 0; i < 16; ++i) {
        if (i >= count) break;
        float fi = (float(i) + 0.5) / float(count);
        // Spirala w polkuli, gestsza blisko punktu.
        float phi = angle + float(i) * 2.39996;
        float cosT = sqrt(1.0 - fi * 0.85);
        float sinT = sqrt(1.0 - cosT * cosT);
        vec3 dir = t * (cos(phi) * sinT) + bt * (sin(phi) * sinT) + n * cosT;
        float scale = mix(0.15, 1.0, fract(fi * 7.31 + rnd) * fract(fi * 7.31 + rnd));
        vec3 s = p + n * 0.03 * radius + dir * radius * scale;
        vec4 clip = frame.viewProj * vec4(s, 1.0);
        if (clip.w <= 0.0) continue;
        vec2 suv = vec2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
        if (any(lessThan(suv, vec2(0.0))) || any(greaterThan(suv, vec2(1.0)))) continue;
        float sd = texelFetch(kaputSceneDepth, ivec2(suv * frame.viewport.xy), 0).r;
        if (sd <= 0.0) continue;
        vec3 q = kaputUnproject(suv, sd);
        float sampleDepth = dot(s - cam, fwd);
        float sceneDepth = dot(q - cam, fwd);
        float diff = sampleDepth - sceneDepth;
        float range = smoothstep(0.0, 1.0, radius / max(abs(dot(p - cam, fwd) - sceneDepth), 1e-3));
        occlusion += step(0.02 * radius, diff) * range;
    }
    float ao = 1.0 - occlusion / float(max(count, 1)) * pc.a.z * fade;
    outAo = clamp(ao, 0.0, 1.0);
}
