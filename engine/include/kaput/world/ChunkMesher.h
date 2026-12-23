#pragma once

#include "kaput/geometry/MeshData.h"
#include "kaput/world/TerrainGenerator.h"
#include "kaput/world/WorldTypes.h"

#include <cstdint>
#include <vector>

namespace kaput::world {

// Pozycja wzgledem naroznika chunka (male liczby -> pelna precyzja float).
using TerrainVertex = geometry::Vertex;

// Dane siatki chunka po stronie CPU. Powstaja w watku roboczym,
// a do GPU sa wysylane w watku glownym (OpenGL jest jednowatkowy).
struct ChunkMeshData {
    ChunkCoord coord;
    int lod = 0;
    int resolution = 0; // liczba komorek na bok
    std::vector<TerrainVertex> vertices;
    std::vector<std::uint32_t> indices;
    float minY = 0.0f;
    float maxY = 0.0f;
    std::vector<glm::vec4> forest; // siatka lasu (world::forestGrid: probki; WorldStreamer z forestGrid = true)
    std::uint64_t forestCells = 0; // komorki 32 m z koronami dalekiego lasu (world::forestProxyCells, 1.11)
};

// Buduje siatke terenu dla chunka. Rozdzielczosc = baseResolution >> lod.
// Krawedzie maja "spodniczki" (skirts), ktore zaslaniaja szczeliny miedzy chunkami
// o roznym poziomie szczegolowosci (LOD).
ChunkMeshData buildChunkMesh(const TerrainGenerator& terrain, ChunkCoord coord, int lod, double chunkSize,
                             int baseResolution);

} // namespace kaput::world
