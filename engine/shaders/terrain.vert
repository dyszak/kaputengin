#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;

layout(push_constant) uniform Push {
    vec4 chunkOffset; // xyz: naroznik chunka wzgledem floating origin
} pc;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out float vHeight;

void main() {
    vec3 p = aPosition + pc.chunkOffset.xyz;
    vPos = p;
    vNormal = aNormal;
    vHeight = aPosition.y;
    gl_Position = frame.viewProj * vec4(p, 1.0);
}
