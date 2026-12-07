#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec2 vNdc;

layout(push_constant) uniform Push {
    mat4 invViewProj;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 p = pc.invViewProj * vec4(vNdc, 1.0, 1.0); // reverse-Z: z = 1 to bliska plaszczyzna
    vec3 dir = p.xyz / p.w - frame.cameraPos.xyz;
    outColor = kaputOutput(skyColor(dir), 1.0);
}
