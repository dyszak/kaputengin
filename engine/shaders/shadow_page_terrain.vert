#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/shadow_page_clip.glsl"
#include "common/shadow_page_terrain.glsl"

// Kafel terenu w stronie cieni: 8 x 8 komorek po 2 trojkaty, wierzcholki z bufora siatki (ta sama przekatna co ChunkMesher).
void main() {
    uvec2 item = TerrainPageList(pc.list).items[gl_InstanceIndex];
    TerrainPageChunk ch = TerrainPageChunks(pc.chunks).chunks[item.x & 0xFFFFu];
    uint tile = item.x >> 16, side = uint(ch.offset.w) / kTerrainPageTile;
    uint quad = uint(gl_VertexIndex) / 6u;
    const uvec2 corners[6] = uvec2[6](uvec2(0, 0), uvec2(0, 1), uvec2(1, 1), uvec2(0, 0), uvec2(1, 1), uvec2(1, 0));
    uvec2 p = uvec2(tile % side, tile / side) * kTerrainPageTile + uvec2(quad % kTerrainPageTile, quad / kTerrainPageTile) +
              corners[gl_VertexIndex % 6];
    uint v = (p.y * (uint(ch.offset.w) + 1u) + p.x) * 8u;
    TerrainVertices tv = TerrainVertices(ch.vertices);
    shadowPageVertex(item.y, ch.offset.xyz + vec3(tv.v[v], tv.v[v + 1u], tv.v[v + 2u]));
}
