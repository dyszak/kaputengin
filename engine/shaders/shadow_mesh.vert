#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// Mapa cieni dla Partow: tylko pozycja (deformacje vertex() materialow nie rzucaja cienia).
layout(location = 0) in vec3 aPosition;

layout(push_constant) uniform Push {
    mat4 model; // wzgledem floating origin
    vec4 color; // x = numer kaskady
} pc;

void main() {
    gl_Position = frame.shadowMatrices[int(pc.color.x)] * (pc.model * vec4(aPosition, 1.0));
}
