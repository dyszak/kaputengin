#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_VERTEX
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Drzewa do mapy cieni (kaskada pc.params.y): uproszczona siatka z wiatrem, liscie z alpha testem (tree_shadow.frag).

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inWind;

layout(location = 0) out vec2 vUv;
layout(location = 1) flat out vec2 vLeaf; // x: rodzaj powierzchni, y: ziarno lisci

void main() {
    TreeDraw d = treeDraw();
    vec3 pos = treeVertex(inPosition, inWind, d, frame.time.x);
    vUv = inUv;
    vLeaf = vec2(floor(inWind.w + 0.001), treeSeed(inWind, d));
    gl_Position = frame.shadowMatrices[int(pc.params.y)] * vec4(pos, 1.0);
}
