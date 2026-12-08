#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// Wektory ruchu Partow, ktore poruszyly sie od poprzedniej klatki (TAA): model teraz i poprzednio.

layout(location = 0) in vec3 aPosition;

layout(push_constant) uniform Push {
    mat4 model;     // wzgledem floating origin
    mat4 prevModel; // poprzednia klatka, w tej samej (biezacej) przestrzeni renderowania
} pc;

layout(location = 0) out vec4 vCur;
layout(location = 1) out vec4 vPrev;

void main() {
    vCur = frame.viewProj * (pc.model * vec4(aPosition, 1.0));
    vPrev = frame.prevViewProj * (pc.prevModel * vec4(aPosition, 1.0));
    gl_Position = vCur;
}
