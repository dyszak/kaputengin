#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"
#include "common/cluster.glsl"
#include "common/cluster_shade.glsl"

// Daleki las odsloniety w tej klatce: ten sam marsz i material co przez bufor widocznosci.

layout(push_constant) uniform Push {
    uvec2 list;
    uvec2 proxies;
} pc;

layout(location = 0) flat in uint vNode;
layout(location = 0) out vec4 outColor;

void main() {
    ForestProxyChunk ch = ForestProxyChunks(pc.proxies).chunks[vNode >> 7];
    uint node = vNode & 127u;
    vec3 cam = frame.cameraPos.xyz;
    vec3 dir = kaputViewRay(gl_FragCoord.xy * frame.viewport.zw);
    ForestProxyHit hit;
    if (!forestProxyMarch(ch, node, cam, dir, hit)) discard;
    vec3 pos = cam + dir * hit.t;
    vec4 clip = frame.viewProj * vec4(pos, 1.0);
    ForestProxySurface s = forestProxySurface(hit, ForestProxyData(ch.data).nodes[node].range);
    outColor = clusterShade(pos, s.normal, s.uv, vec4(0.0, 0.0, 0.0, s.surface + s.ao * 0.9),
                            vec4(s.species, s.tint, 0.0, 0.0), 0.0);
    gl_FragDepth = clip.z / clip.w;
}
