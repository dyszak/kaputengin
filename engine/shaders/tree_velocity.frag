#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Jak velocity.frag, ale z ksztaltem lisci i ditherem LOD (te same piksele, co w przebiegu sceny).

layout(location = 0) in vec4 vCur;
layout(location = 1) in vec4 vPrev;
layout(location = 2) in vec2 vUv;
layout(location = 3) flat in vec3 vLeaf;
layout(location = 0) out vec2 outVelocity;

void main() {
    if (treeFadeDiscard(vLeaf.z, gl_FragCoord.xy)) discard;
    float leaf;
    if (vLeaf.x >= 1.0 && treeLeafMask(vUv, vLeaf.x, vLeaf.y, leaf) < 0.0) discard;
    float scene = texelFetch(kaputSceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    if (gl_FragCoord.z < scene * 0.997 - 1e-7) discard; // zasloniety (reverse-Z)
    if (vPrev.w <= 0.0) { outVelocity = vec2(9.0); return; }
    vec2 jitterUv = vec2(frame.taaParams.x, -frame.taaParams.y) * 0.5;
    vec2 cur = vec2(vCur.x / vCur.w * 0.5 + 0.5, 0.5 - vCur.y / vCur.w * 0.5) - jitterUv;
    vec2 prev = vec2(vPrev.x / vPrev.w * 0.5 + 0.5, 0.5 - vPrev.y / vPrev.w * 0.5);
    outVelocity = prev - cur;
}
