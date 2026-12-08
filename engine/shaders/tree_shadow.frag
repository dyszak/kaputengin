#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Cien drzewa: odrzucone piksele kart poza ksztaltem lisci (cien z przeswitami).

layout(location = 0) in vec2 vUv;
layout(location = 1) flat in vec2 vLeaf;

void main() {
    float leaf;
    if (vLeaf.x >= 1.0 && treeLeafMask(vUv, vLeaf.x, vLeaf.y, leaf) < 0.0) discard;
}
