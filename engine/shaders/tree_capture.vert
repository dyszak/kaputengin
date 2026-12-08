#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_NO_PUSH
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Impostory: siatka drzewa (bez wiatru, bez obrotu) widziana z jednego kierunku - do atlasu (TreeRenderer).

layout(push_constant) uniform Capture {
    mat4 viewProj; // widok ortograficzny z jednego z 8 kierunkow
    vec4 mode;     // x: 0 = kolor, 1 = normalne; y: gatunek
} pc;
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inWind;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out vec4 vWind;

void main() {
    vNormal = inNormal;
    vUv = inUv;
    vWind = inWind;
    gl_Position = pc.viewProj * vec4(inPosition, 1.0);
}
