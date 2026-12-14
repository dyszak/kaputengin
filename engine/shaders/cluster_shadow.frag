#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_NO_PUSH
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Cien klastra: karty lisci z alpha testem (jak tree_shadow.frag).

layout(location = 2) in vec2 vUv;
layout(location = 3) in vec4 vExtra;
layout(location = 4) flat in vec4 vInfo;

void main() {
    float leaf;
    float surface = vExtra.w < 0.0 ? -1.0 : floor(vExtra.w + 0.001);
    if (surface >= 1.0 && treeLeafMask(vUv, surface, vInfo.z, leaf) < 0.0) discard;
}
