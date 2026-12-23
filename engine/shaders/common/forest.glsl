// Rozmieszczenie drzew na GPU - te same reguly, co world::placeTree (engine/src/world/Vegetation.cpp): ta sama
// kolejnosc losowan i dzialan. Zmiana jednego = zmiana drugiego (fizyka liczy pnie na CPU).
// Wymaga: GL_EXT_buffer_reference(_uvec2).
#ifndef KAPUT_FOREST_GLSL
#define KAPUT_FOREST_GLSL

const float kTreeSpacing = 4.0;      // world::kTreeSpacing
const uint kForestCellTrees = 8u;    // world::kForestCellTrees (watki grupy = kandydaci komorki)
const float kForestCell = 32.0;      // world::kForestCell
const float kMaxForestDensity = 2.0; // world::kMaxForestDensity
const uint kTreeVariants = 3u;       // geometry::kTreeVariants
const uint kSpeciesConifer = 1u, kSpeciesBush = 2u;
// Drzewa geometryczne (geometry::TreeType, kTreeTypeVariants odmian).
const uint kTreeTypeVariants = 4u;
const uint kTypeOak = 0u, kTypeBeech = 1u, kTypeBirch = 2u, kTypePine = 3u, kTypeSpruce = 4u, kTypeBush = 5u,
           kTypeSapling = 6u, kTypeDead = 7u;

// Chunk w zasiegu (TreeRenderer: GpuChunk, lista na klatke).
struct ForestChunk {
    vec4 offset;    // xyz: naroznik chunka (przestrzen renderowania), w: komorek siatki terenu na bok
    uvec2 vertices; // wierzcholki siatki terenu (geometry::Vertex, 8 float; siatka wysokosci = (res+1)^2 pierwszych)
    uvec2 data;     // (cells+1)^2 vec4 siatki lasu (las, plamy, wysokosc, normalna.y), potem cells^2 vec4
                    // wysokosci komorek (min, max, -, -)
    ivec2 coord;    // wspolrzedne chunka
    uint cells;     // komorek lasu na bok
    uint finest;    // daleki las (1.11): najdrobniejszy poziom proxy w buforze, 3 = brak
    vec4 heights;   // x, y: zakres wysokosci chunka z drzewami (m od naroznika)
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ForestChunks { ForestChunk chunks[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ForestData { vec4 v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer ForestTerrain { float v[]; };

uint forestPcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float forestRnd(inout uint h) {
    h = forestPcg(h);
    return float(h >> 8u) * (1.0 / 16777216.0);
}

// world::sampleForest: poza chunkiem (pas sasiadow przy wypiekaniu dalekiego lasu) - przedluzona skrajna komorka.
vec4 forestSample(ForestChunk ch, float lx, float lz) {
    float qx = lx / kForestCell, qz = lz / kForestCell;
    int cx = clamp(int(floor(qx)), 0, int(ch.cells) - 1), cz = clamp(int(floor(qz)), 0, int(ch.cells) - 1);
    float fx = qx - float(cx), fz = qz - float(cz);
    int row = int(ch.cells) + 1;
    ForestData d = ForestData(ch.data);
    vec4 s00 = d.v[cz * row + cx], s10 = d.v[cz * row + cx + 1];
    vec4 s01 = d.v[(cz + 1) * row + cx], s11 = d.v[(cz + 1) * row + cx + 1];
    vec4 a = s00 + (s10 - s00) * fx;
    vec4 b = s01 + (s11 - s01) * fx;
    return a + (b - a) * fz;
}

// Zakres wysokosci gruntu w komorce (world::forestCellHeights).
vec2 forestCellHeights(ForestChunk ch, uint cell) {
    uint row = ch.cells + 1u;
    return ForestData(ch.data).v[row * row + cell].xy;
}

// world::sampleChunkMesh - wysokosc siatki chunka (ta sama triangulacja, co ChunkMesher); poza chunkiem przedluzona.
float forestGround(ForestChunk ch, float lx, float lz) {
    ForestTerrain tv = ForestTerrain(ch.vertices);
    int res = int(ch.offset.w);
    float cell = float(ch.cells) * kForestCell / float(res);
    float qx = lx / cell, qz = lz / cell;
    int cx = clamp(int(floor(qx)), 0, res - 1), cz = clamp(int(floor(qz)), 0, res - 1);
    float fx = qx - float(cx), fz = qz - float(cz);
    int vpr = res + 1;
    int i0 = cz * vpr + cx, i1 = i0 + 1, i2 = i0 + vpr, i3 = i2 + 1;
    float h0 = tv.v[i0 * 8 + 1], h1 = tv.v[i1 * 8 + 1], h2 = tv.v[i2 * 8 + 1], h3 = tv.v[i3 * 8 + 1];
    if (fz > fx) return h0 + (h3 - h2) * fx + (h2 - h0) * fz; // trojkat i0, i2, i3
    return h0 + (h1 - h0) * fx + (h3 - h1) * fz;              // trojkat i0, i3, i1
}

struct ForestTree {
    vec3 local;     // nasada wzgledem naroznika chunka
    float scale;
    float rotation; // wokol Y (rad)
    uint kind;      // gatunek * kTreeVariants + odmiana
    float presence; // rosnie, gdy presence < gestosc lasu
    float tint;     // 0..1
    uint geoKind;   // drzewo geometryczne: TreeType * kTreeTypeVariants + odmiana (world::TreeInstance::geoKind)
};

// world::placeTree: kandydat (ix, iz) chunka; false = nic tu nie rosnie.
bool forestPlace(ForestChunk ch, uint seed, int ix, int iz, out ForestTree t) {
    t = ForestTree(vec3(0.0), 1.0, 0.0, 0u, 0.0, 0.0, 0u);
    int perChunk = int(ch.cells * kForestCellTrees);
    uint gx = uint(ch.coord.x * perChunk + ix);
    uint gz = uint(ch.coord.y * perChunk + iz);
    uint h = forestPcg(seed ^ forestPcg(gx * 73856093u ^ forestPcg(gz * 19349663u + 7u)));
    float lx = (float(ix) + 0.5 + (forestRnd(h) - 0.5) * 0.8) * kTreeSpacing;
    float lz = (float(iz) + 0.5 + (forestRnd(h) - 0.5) * 0.8) * kTreeSpacing;
    vec4 f = forestSample(ch, lx, lz);
    bool bush = forestRnd(h) < 0.3;
    float chance = bush ? 0.15 + 0.5 * f.x : f.x;
    float presence = forestRnd(h) / max(chance, 1e-3);
    if (presence >= kMaxForestDensity) return false;

    float jitter = (forestRnd(h) - 0.5) * 6.0;
    // Nie na plazy, stromych stokach (skala) i w sniegu - z siatki lasu (niezaleznie od LOD).
    if (f.z < 9.0 + jitter * 0.5 || f.z > 150.0 + jitter * 4.0) return false;
    if (f.w < (bush ? 0.78 : 0.84)) return false;
    float y = forestGround(ch, lx, lz);

    t.local = vec3(lx, y, lz);
    t.presence = presence;
    t.rotation = forestRnd(h) * 6.2831853;
    t.tint = forestRnd(h);
    uint species;
    if (bush) {
        species = kSpeciesBush;
        t.scale = 0.7 + forestRnd(h) * 0.6;
    } else {
        float coniferChance = clamp(smoothstep(35.0, 100.0, f.z + jitter * 5.0) + f.y * 0.4, 0.0, 1.0);
        species = forestRnd(h) < coniferChance ? kSpeciesConifer : 0u;
        t.scale = 0.8 + forestRnd(h) * 0.45;
    }
    uint variant = min(uint(forestRnd(h) * float(kTreeVariants)), kTreeVariants - 1u);
    t.kind = species * kTreeVariants + variant;
    float pick = forestRnd(h);
    uint geoVariant = min(uint(forestRnd(h) * float(kTreeTypeVariants)), kTreeTypeVariants - 1u);
    uint type;
    if (bush) type = kTypeBush;
    else if (species == kSpeciesConifer) type = pick < 0.4 ? kTypePine : kTypeSpruce;
    else if (pick < 0.3) type = kTypeOak;
    else if (pick < 0.58) type = kTypeBeech;
    else if (pick < 0.83) type = kTypeBirch;
    else if (pick < 0.95) type = kTypeSapling;
    else type = kTypeDead;
    t.geoKind = type * kTreeTypeVariants + geoVariant;
    return true;
}

// world::inForestProxy: krzewy i mlode drzewa nie wchodza do dalekiego lasu.
bool forestInProxy(uint geoKind) {
    uint type = geoKind / kTreeTypeVariants;
    return type != kTypeBush && type != kTypeSapling;
}

#endif
