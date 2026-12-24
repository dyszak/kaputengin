// Teren w stronach cieni (1.12): wspolne dla shadow_page_terrain.comp i .vert (TerrainRenderer: TerrainPageChunk, PagePush).
const uint kTerrainPageTile = 8u; // komorek na bok kafla
struct TerrainPageChunk {
    vec4 offset;    // xyz: naroznik (przestrzen renderowania), w: komorek na bok
    vec4 box;       // x: najnizszy punkt, y: najwyzszy, z: komorka (m), w: bok chunka (m)
    uvec2 vertices;
    uvec2 pad;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer TerrainPageChunks { TerrainPageChunk chunks[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer TerrainVertices { float v[]; }; // 8 na wierzcholek
layout(buffer_reference, std430, buffer_reference_align = 16) buffer TerrainPageList {
    uvec4 draw;    // VkDrawIndirectCommand
    uvec2 items[]; // (chunk | kafel << 16, strona puli)
};
layout(push_constant) uniform Push {
    uvec2 chunks;
    uvec2 list;
    uint capacity;
} pc;
