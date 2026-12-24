#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/cluster.glsl"
#include "common/shadow_page_forest.glsl"

// Ten sam marsz co w kadrze (forestProxyMarch), tylko promieniem slonca. Trafienie jest zawsze dalej od slonca niz sciana
// pudelka (reverse-Z: mniejsza glebia), wiec wczesny test glebi zostaje.
layout(location = 0) in vec3 vPos;
layout(location = 1) flat in uint vId;
layout(depth_less) out float gl_FragDepth;

void main() {
    vec3 dir = -normalize(kaputPages.depthRow.xyz);
    const float back = 0.25; // start tuz przed sciana - bez zgubienia pierwszej kolumny na krawedzi
    ForestProxyHit hit;
    if (!forestProxyMarch(ForestProxyChunks(pc.proxies).chunks[vId >> 7], vId & 127u, vPos - dir * back, dir, hit)) discard;
    vec3 p = vPos + dir * max(hit.t - back, 0.0);
    gl_FragDepth = min(dot(kaputPages.depthRow.xyz, p) + kaputPages.depthRow.w, gl_FragCoord.z);
}
