#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;

layout(push_constant) uniform Push {
    mat4 model; // wzgledem floating origin
    vec4 color; // rgb; a > 1.5 = kolor bez oswietlenia (np. obrys zaznaczenia)
} pc;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;

void main() {
    vec4 p = pc.model * vec4(aPosition, 1.0);
    vPos = p.xyz;
    // Macierz normalnych - poprawne normalne takze przy niejednorodnej skali.
    vNormal = transpose(inverse(mat3(pc.model))) * aNormal;
    gl_Position = frame.viewProj * p;
}
