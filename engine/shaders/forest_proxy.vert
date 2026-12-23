#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/cluster.glsl"

// Daleki las odsloniety w tej klatce (1.11, przebieg 2 odrzucania Hi-Z): prostokat ekranu ciasnego pudelka wezla,
// marsz promienia w forest_proxy.frag.

layout(push_constant) uniform Push {
    uvec2 list; // uvec4 na wezel: x = chunk << 7 | wezel
    uvec2 proxies;
} pc;
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer NodeList { uvec4 items[]; };

layout(location = 0) flat out uint vNode;

void main() {
    vNode = NodeList(pc.list).items[gl_InstanceIndex].x;
    ForestProxyChunk ch = ForestProxyChunks(pc.proxies).chunks[vNode >> 7];
    ForestProxyNode n = ForestProxyData(ch.data).nodes[vNode & 127u];
    uint level;
    uvec2 cell;
    forestProxyNodeCell(vNode & 127u, level, cell);
    float size = 32.0 * float(1u << level);
    vec3 lo = ch.offset.xyz + vec3(float(cell.x) * size, n.base, float(cell.y) * size), hi = lo + vec3(size, n.range, size);
    vec2 a = vec2(1e9), b = vec2(-1e9);
    float z = 0.0;
    for (int i = 0; i < 8; ++i) {
        vec4 c = frame.viewProj * vec4(mix(lo, hi, vec3(i & 1, (i >> 1) & 1, (i >> 2) & 1)), 1.0);
        if (c.w <= 1e-3) { a = vec2(1e9); b = vec2(1e9); break; }
        a = min(a, c.xy / c.w);
        b = max(b, c.xy / c.w);
        z = max(z, c.z / c.w);
    }
    const vec2 kCorners[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(0, 1));
    gl_Position = vec4(mix(a, b, kCorners[gl_VertexIndex]), z, 1.0);
}
