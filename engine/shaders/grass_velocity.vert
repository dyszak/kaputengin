#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/grass.glsl"

// Wektory ruchu trawy na wietrze (TAA): to samo zdzblo teraz i w poprzedniej klatce (czas - dt).

layout(location = 0) out vec4 vCur;
layout(location = 1) out vec4 vPrev;

void main() {
    Blade b = grassBlade();
    vec3 n, fn;
    float h, side;
    vec3 pos = grassVertex(b, frame.time.x, n, fn, h, side);
    vec3 prev = grassVertex(b, frame.time.x - frame.time.y, n, fn, h, side);
    vCur = frame.viewProj * vec4(pos, 1.0);
    vPrev = frame.prevViewProj * vec4(prev, 1.0);
    gl_Position = vCur;
}
