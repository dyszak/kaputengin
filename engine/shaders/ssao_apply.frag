#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// Nakladanie AO na nieprzezroczyste (mieszanie mnozace: cel = cel * AO), przed woda i przezroczystymi.
layout(set = 1, binding = 0) uniform sampler2D ao;

layout(location = 0) out vec4 outColor;

void main() {
    float a = texelFetch(ao, ivec2(gl_FragCoord.xy), 0).r;
    outColor = vec4(vec3(a), 1.0);
}
