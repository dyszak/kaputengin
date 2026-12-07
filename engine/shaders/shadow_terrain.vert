#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 aPosition;

layout(push_constant) uniform Push {
    vec4 chunkOffset; // xyz: naroznik chunka wzgledem floating origin, w = numer kaskady
    vec4 tile;
    vec4 layers;
} pc;

void main() {
    gl_Position = frame.shadowMatrices[int(pc.chunkOffset.w)] * vec4(aPosition + pc.chunkOffset.xyz, 1.0);
}
