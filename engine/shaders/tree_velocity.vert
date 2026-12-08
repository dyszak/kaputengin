#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_VERTEX
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Wektory ruchu drzew na wietrze (TAA): ten sam wierzcholek teraz i w poprzedniej klatce (czas - dt).

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inWind;

layout(location = 0) out vec4 vCur;
layout(location = 1) out vec4 vPrev;
layout(location = 2) out vec2 vUv;
layout(location = 3) flat out vec3 vLeaf; // x: rodzaj powierzchni, y: ziarno lisci, z: przejscie LOD

void main() {
    TreeDraw d = treeDraw();
    vec3 pos = treeVertex(inPosition, inWind, d, frame.time.x);
    vec3 prev = treeVertex(inPosition, inWind, d, frame.time.x - frame.time.y);
    vCur = frame.viewProj * vec4(pos, 1.0);
    vPrev = frame.prevViewProj * vec4(prev, 1.0);
    vUv = inUv;
    vLeaf = vec3(floor(inWind.w + 0.001), treeSeed(inWind, d), d.info.w);
    gl_Position = vCur;
}
