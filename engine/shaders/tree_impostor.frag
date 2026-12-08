#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Impostor: kolor i normalne z atlasu (warstwa = rodzaj), oswietlenie jak siatki (cienie, przeswit lisci).

layout(set = 1, binding = 0) uniform sampler2DArray atlasColor;
layout(set = 1, binding = 1) uniform sampler2DArray atlasNormal;

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec2 vUv;
layout(location = 2) flat in vec4 vViews;
layout(location = 3) flat in vec4 vInfo;
layout(location = 4) in vec3 vShadePos;
layout(location = 0) out vec4 outColor;

vec2 cellUv(float view) { return (vec2(mod(view, 4.0), floor(view / 4.0)) + vUv) / vec2(4.0, 2.0); }

void main() {
    if (treeFadeDiscard(vInfo.w, gl_FragCoord.xy)) discard;
    float layer = vViews.w;
    vec4 c0 = texture(atlasColor, vec3(cellUv(vViews.x), layer));
    vec4 c1 = texture(atlasColor, vec3(cellUv(vViews.y), layer));
    vec4 c = mix(c0, c1, vViews.z);
    if (c.a < 0.5) discard;
    vec4 n0 = texture(atlasNormal, vec3(cellUv(vViews.x), layer));
    vec4 n1 = texture(atlasNormal, vec3(cellUv(vViews.y), layer));
    vec4 nn = mix(n0, n1, vViews.z);
    vec3 n = treeRotate(normalize(nn.xyz * 2.0 - 1.0), vInfo.x);
    vec3 albedo = c.rgb / max(c.a, 1e-3) * mix(0.9, 1.1, vInfo.z);
    // Mapa cieni nie pasuje do plaskiego impostora (wpada we wlasny cien korony) - tylko cien chmur.
    float sun = cloudShadow(vShadePos);
    vec3 lit = nn.a > 0.75 ? treeShadeLeaves(albedo, n, vShadePos, 1.0, 0.6, sun)
                           : toLinear(shadeShadowed(albedo, n, vShadePos, 0.85, 0.0, dot(n, frame.sunDir.xyz) > 0.0 ? sun : 0.0));
    outColor = kaputOutput(applyFog(toGamma(lit), vPos), 1.0);
}
