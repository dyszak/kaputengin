#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// Wektor ruchu piksela (TAA): gdzie ten punkt byl w poprzedniej klatce, w UV ekranu (bez jittera).
// Bez wlasnej glebi: rysujemy tylko tam, gdzie obiekt jest widoczny wg koncowej glebi sceny (kaputSceneDepth).

layout(location = 0) in vec4 vCur;
layout(location = 1) in vec4 vPrev;
layout(location = 0) out vec2 outVelocity;

void main() {
    float scene = texelFetch(kaputSceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    if (gl_FragCoord.z < scene * 0.997 - 1e-7) discard; // zasloniety (reverse-Z: blizej = wieksza glebia)
    if (vPrev.w <= 0.0) { outVelocity = vec2(9.0); return; } // za kamera - historia niewazna
    vec2 jitterUv = vec2(frame.taaParams.x, -frame.taaParams.y) * 0.5;
    vec2 cur = vec2(vCur.x / vCur.w * 0.5 + 0.5, 0.5 - vCur.y / vCur.w * 0.5) - jitterUv;
    vec2 prev = vec2(vPrev.x / vPrev.w * 0.5 + 0.5, 0.5 - vPrev.y / vPrev.w * 0.5);
    outVelocity = prev - cur;
}
