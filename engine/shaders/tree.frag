#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Drzewa: kora (proceduralne smugi) albo karty lisci/igiel (ksztalt z treeLeafMask, alpha test), PBR,
// swiatlo przez liscie pod slonce; przejscie LOD ditherem.

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec4 vWind;
layout(location = 4) flat in vec4 vInfo;

layout(location = 0) out vec4 outColor;

void main() {
    if (treeFadeDiscard(vInfo.z, gl_FragCoord.xy)) discard;
    float surface = floor(vWind.w + 0.001);
    float ao = clamp(fract(vWind.w) / 0.9, 0.0, 1.0);
    float leaf = 0.0;
    if (surface >= 1.0 && treeLeafMask(vUv, surface, vInfo.w, leaf) < 0.0) discard;
    vec3 c = treeAlbedo(vInfo.x, surface, vUv, vInfo.y, leaf);
    vec3 n = normalize(vNormal);
    vec3 lit;
    if (surface < 0.5) {
        if (!gl_FrontFacing) n = -n;
        lit = toLinear(shade(c, n, vPos, 0.85, 0.0)) * ao;
    } else {
        lit = treeShadeLeaves(c, n, vPos, ao, surface > 1.5 ? 0.7 : 0.55, shadowFactor(vPos, n));
    }
    outColor = kaputOutput(applyFog(toGamma(lit), vPos), 1.0);
}
