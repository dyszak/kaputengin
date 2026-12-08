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
    vec3 sky = toLinear(skyColor(dir));
    if (frame.cloudParams.x > 0.001) {
        vec3 j3 = fract(vec3(gl_FragCoord.xyx) * vec3(0.1031, 0.1030, 0.0973));
        j3 += dot(j3, j3.yzx + 33.33);
        float jitter = fract((j3.x + j3.y) * j3.z); // bialy szum: ziarno zamiast paskow
        vec4 clouds = kaputClouds(frame.cameraPos.xyz, dir, int(frame.cloudParams.y), jitter);
        sky = sky * clouds.a + clouds.rgb;
    }
    outColor = kaputOutput(toGamma(sky), 1.0);
}
