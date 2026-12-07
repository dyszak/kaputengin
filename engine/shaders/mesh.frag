#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;

layout(push_constant) uniform Push {
    mat4 model;
    vec4 color;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    if (pc.color.a > 1.5) {
        outColor = kaputOutput(pc.color.rgb, 1.0); // obrys zaznaczenia
        return;
    }
    outColor = kaputOutput(applyFog(shade(pc.color.rgb, vNormal, vPos, 0.8, 0.0), vPos), 1.0);
}
