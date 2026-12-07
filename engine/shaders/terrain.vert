#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;

layout(push_constant) uniform Push {
    vec4 chunkOffset; // xyz: naroznik chunka wzgledem floating origin
    vec4 tile;        // xy: pozycja naroznika chunka w swiecie modulo okres tekstur (dokladna), z = woda wlaczona
    vec4 layers;      // 1 = tekstura warstwy wczytana (trawa, skala, piasek, snieg)
} pc;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out float vHeight;
layout(location = 3) out vec2 vTile;

void main() {
    vec3 p = aPosition + pc.chunkOffset.xyz;
    vPos = p;
    vNormal = aNormal;
    vHeight = aPosition.y;
    vTile = aPosition.xz + pc.tile.xy;
    gl_Position = frame.viewProj * vec4(p, 1.0);
}
