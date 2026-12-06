#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in float vHeight;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 n = normalize(vNormal);
    float slope = 1.0 - n.y;

    const vec3 water = vec3(0.10, 0.28, 0.45);
    const vec3 sand  = vec3(0.76, 0.70, 0.50);
    const vec3 grass = vec3(0.25, 0.45, 0.18);
    const vec3 rock  = vec3(0.42, 0.40, 0.38);
    const vec3 snow  = vec3(0.92, 0.94, 0.97);

    vec3 c;
    if (vHeight < 0.0) {
        c = mix(water, water * 0.5, clamp(-vHeight / 80.0, 0.0, 1.0));
    } else {
        c = mix(sand, grass, smoothstep(2.0, 10.0, vHeight));
        c = mix(c, rock, smoothstep(0.25, 0.45, slope));
        c = mix(c, snow, smoothstep(170.0, 230.0, vHeight) * (1.0 - smoothstep(0.35, 0.6, slope)));
    }

    outColor = vec4(applyFog(applyLighting(c, n), vPos), 1.0);
}
