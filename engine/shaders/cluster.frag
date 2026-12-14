#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_NO_PUSH
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Klastry: material drzew (vExtra = TreeVertex::wind: kora / karty lisci z alpha testem) albo matowy
// (vExtra.w < 0). Tryb podgladu (push params.z): 1 = kolor klastra, 2 = kolor poziomu hierarchii.

#include "common/cluster_draw.glsl"
#include "common/cluster_shade.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec4 vExtra;
layout(location = 4) flat in vec4 vInfo;

layout(location = 0) out vec4 outColor;

void main() {
    float surface = clusterSurface(vExtra);
    float leaf;
    if (treeAlphaTested(surface) && treeLeafMask(vUv, surface, vInfo.z, leaf) < 0.0) discard;
    vec3 n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
    outColor = clusterShade(vPos, n, vUv, vExtra, vInfo, pc.params.z);
}
