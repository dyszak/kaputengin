#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_NO_PUSH
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Atlas impostorow: kolor (z przeslanianiem, alfa = pokrycie) albo normalna w przestrzeni drzewa
// (a: 1 = liscie, 0.5 = kora - przeswitywanie tylko lisci).

layout(push_constant) uniform Capture {
    mat4 viewProj; // widok ortograficzny z jednego z 8 kierunkow
    vec4 mode;     // x: 0 = kolor, 1 = normalne; y: gatunek
} pc;

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in vec4 vWind;
layout(location = 0) out vec4 outColor;

void main() {
    float surface = floor(vWind.w + 0.001);
    float ao = clamp(fract(vWind.w) / 0.9, 0.0, 1.0);
    float leaf = 0.0;
    float seed = vWind.z * 7.0 + 0.37;
    if (surface >= 1.0 && treeLeafMask(vUv, surface, seed, leaf) < 0.0) discard;
    vec3 n = normalize(vNormal);
    if (surface < 0.5 && !gl_FrontFacing) n = -n;
    if (pc.mode.x < 0.5) outColor = vec4(treeAlbedo(pc.mode.y, surface, vUv, 0.5, leaf) * ao, 1.0);
    else outColor = vec4(n * 0.5 + 0.5, surface >= 1.0 ? 1.0 : 0.5);
}
