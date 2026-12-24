#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/cluster.glsl"
#include "common/shadow_page_clip.glsl"
#include "common/shadow_page_forest.glsl"

// Wezel kolumn koron w stronie cieni: trzy sciany pudelka od strony slonca (razem dokladnie obrys pudelka, bez nakladania) -
// fragment idzie od nich promieniem slonca w glab kolumn.
layout(location = 0) out vec3 vPos;
layout(location = 1) flat out uint vId;

void main() {
    uvec2 item = ForestPageList(pc.list).items[gl_InstanceIndex];
    ForestProxyChunk ch = ForestProxyChunks(pc.proxies).chunks[item.x >> 7];
    uint node = item.x & 127u, level;
    ForestProxyNode n = ForestProxyData(ch.data).nodes[node];
    uvec2 cell;
    forestProxyNodeCell(node, level, cell);
    float size = 32.0 * float(1u << level);
    int axis = (gl_VertexIndex / 6) % 3;
    const vec2 corners[6] = vec2[6](vec2(0, 0), vec2(0, 1), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(1, 0));
    vec2 c = corners[gl_VertexIndex % 6];
    vec3 u;
    u[axis] = kaputPages.depthRow[axis] >= 0.0 ? 1.0 : 0.0; // sciana zwrocona do slonca
    u[(axis + 1) % 3] = c.x;
    u[(axis + 2) % 3] = c.y;
    vPos = ch.offset.xyz + vec3(float(cell.x) * size, n.base, float(cell.y) * size) + u * vec3(size, n.range, size);
    vId = item.x;
    shadowPageVertex(item.y, vPos);
}
