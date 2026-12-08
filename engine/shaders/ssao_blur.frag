#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// Rozmycie AO z zachowaniem krawedzi (wagi wg roznicy glebokosci) - usuwa szum z losowego obrotu probek.
layout(set = 1, binding = 0) uniform sampler2D aoRaw;

layout(location = 0) out float outAo;

float linearDepth(ivec2 px) {
    float d = texelFetch(kaputSceneDepth, px, 0).r;
    return d <= 0.0 ? 1e7 : 1.0 / d; // reverse-Z: odleglosc ~ 1 / glebia (wystarczy do porownan wzglednych)
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    ivec2 size = ivec2(frame.viewport.xy);
    float center = linearDepth(px);
    float sum = 0.0, weight = 0.0;
    for (int y = -2; y <= 1; ++y)
        for (int x = -2; x <= 1; ++x) {
            ivec2 q = clamp(px + ivec2(x, y), ivec2(0), size - 1);
            float w = 1.0 / (1.0 + abs(linearDepth(q) - center) / (center * 0.02));
            sum += texelFetch(aoRaw, q, 0).r * w;
            weight += w;
        }
    outAo = sum / max(weight, 1e-4);
}
