#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec2 vTile;

layout(push_constant) uniform Push {
    vec4 center;
    vec4 tile;
    vec4 color;
} pc;

layout(location = 0) out vec4 outColor;

float h2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(h2(i), h2(i + vec2(1, 0)), u.x), mix(h2(i + vec2(0, 1)), h2(i + vec2(1, 1)), u.x), u.y);
}
// Wysokosc drobnych fal (do normalnej) - kilka przesuwajacych sie warstw szumu.
float ripples(vec2 p, float t) {
    return vnoise(p * 0.35 + vec2(t * 0.30, t * 0.17)) * 0.5 + vnoise(p * 0.9 - vec2(t * 0.21, t * 0.42)) * 0.25 +
           vnoise(p * 2.3 + vec2(t * 0.55, -t * 0.31)) * 0.12;
}

void main() {
    float t = frame.time.x;
    float dist = length(vPos - frame.cameraPos.xyz);
    // Daleko (i gdy piksel obejmuje duzo fal) woda jest gladsza - bez migotania drobnych odblaskow.
    float footprint = length(fwidth(vTile));
    float detail = (1.0 - smoothstep(25.0, 300.0, dist)) / (1.0 + footprint * 6.0);
    float e = 0.15;
    float hx = ripples(vTile + vec2(e, 0.0), t) - ripples(vTile - vec2(e, 0.0), t);
    float hz = ripples(vTile + vec2(0.0, e), t) - ripples(vTile - vec2(0.0, e), t);
    vec3 n = normalize(vec3(-hx * 0.9 * detail, 2.0 * e, -hz * 0.9 * detail));

    vec3 v = normalize(frame.cameraPos.xyz - vPos);
    vec3 l = normalize(frame.sunDir.xyz);
    float ndv = max(dot(n, v), 0.0);
    float fresnel = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);

    vec3 reflection = toLinear(skyColor(reflect(-v, n)));
    float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
    float shadow = shadowFactor(vPos, vec3(0.0, 1.0, 0.0));
    vec3 sun = toLinear(sunColor());
    vec3 deep = toLinear(pc.color.rgb) * (ambient + (1.0 - ambient) * max(l.y, 0.0) * mix(0.4, 1.0, shadow));
    vec3 h = normalize(l + v);
    float power = mix(60.0, 400.0, detail); // gladka daleko = szerszy, slabszy odblask
    float spec = pow(max(dot(n, h), 0.0), power) * (power / 400.0) * 5.0 * shadow;

    vec3 c = mix(deep, reflection, fresnel) + sun * spec;
    float alpha = clamp(mix(pc.color.a, 1.0, fresnel) + spec, 0.0, 1.0);
    outColor = kaputOutput(applyFog(toGamma(c), vPos), alpha);
}
