#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_VERTEX
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Drzewa: siatka (pelna lub uproszczona) jednego rodzaju, instancje z tree_cull.comp.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inWind;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec2 vUv;
layout(location = 3) out vec4 vWind;
layout(location = 4) flat out vec4 vInfo; // x: gatunek, y: odcien, z: przejscie LOD, w: ziarno lisci

void main() {
    TreeDraw d = treeDraw();
    TreeKind k = treeKind(uint(d.info.y));
    vec3 pos = treeVertex(inPosition, inWind, d, frame.time.x);
    vPos = pos;
    vNormal = treeRotate(inNormal, d.info.x);
    vUv = inUv;
    vWind = inWind;
    vInfo = vec4(k.info.x, d.info.z, d.info.w, treeSeed(inWind, d));
    gl_Position = frame.viewProj * vec4(pos, 1.0);
}
