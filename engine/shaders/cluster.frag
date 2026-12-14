#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_NO_PUSH
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Klastry: material drzew (vExtra = TreeVertex::wind: kora / karty lisci z alpha testem) albo matowy
// (vExtra.w < 0). Tryb podgladu (push params.z): 1 = kolor klastra, 2 = kolor poziomu hierarchii.

layout(push_constant) uniform Push {
    uvec2 state;
    uvec2 instances;
    uvec2 clusters;
    uvec2 vertices;
    uvec2 indices;
    uvec2 triangles;
    uvec2 groups;
    uvec2 pad;   // vec4 wyrownany do 16 B
    vec4 params;
} pc;

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec4 vExtra;
layout(location = 4) flat in vec4 vInfo;

layout(location = 0) out vec4 outColor;

void main() {
    float surface = vExtra.w < 0.0 ? -1.0 : floor(vExtra.w + 0.001);
    float leaf = 0.0;
    if (surface >= 1.0 && treeLeafMask(vUv, surface, vInfo.z, leaf) < 0.0) discard;
    vec3 n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
    if (pc.params.z > 0.5) {
        uint h = uint(vInfo.w);
        vec3 c = vec3(float(h & 31u), float((h >> 5) & 31u), float((h >> 10) & 31u)) / 31.0 * 0.8 + 0.2;
        outColor = kaputOutput(toGamma(toLinear(c) * (0.35 + 0.65 * max(dot(n, normalize(frame.sunDir.xyz)), 0.0))), 1.0);
        return;
    }
    vec3 lit;
    if (surface < 0.0) {
        lit = toLinear(shade(vec3(0.6), n, vPos, 0.8, 0.0));
    } else if (surface < 0.5) {
        float ao = clamp(fract(vExtra.w) / 0.9, 0.0, 1.0);
        lit = toLinear(shade(treeAlbedo(vInfo.x, surface, vUv, vInfo.y, leaf), n, vPos, 0.85, 0.0)) * ao;
    } else {
        float ao = clamp(fract(vExtra.w) / 0.9, 0.0, 1.0);
        vec3 c = treeAlbedo(vInfo.x, surface, vUv, vInfo.y, leaf);
        lit = treeShadeLeaves(c, n, vPos, ao, surface > 1.5 ? 0.7 : 0.55, shadowFactor(vPos, n));
    }
    outColor = kaputOutput(applyFog(toGamma(lit), vPos), 1.0);
}
