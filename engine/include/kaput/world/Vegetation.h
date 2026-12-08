#pragma once

// Rozmieszczenie drzew i krzewow na terenie (bez Vulkan - testowane w tests/).
//
// Deterministyczne: z ziarna terenu i wspolrzednych chunka, wiec to samo licza renderer (w watkach
// WorldStreamer, wysokosc z siatki chunka - drzewa stoja na tym, co widac) i fizyka (kolizje pni).
// Kandydaci na siatce ~6.4 m z losowym przesunieciem; las wg szumu w duzej skali (lasy i polany), gatunek wg
// wysokosci (wyzej iglaste). Gestosc lasu ze sceny nie zmienia kandydatow: kazdy ma "presence", a rysowane
// i kolidujace sa te z presence < gestosc (zmiana gestosci bez ponownego generowania chunkow).

#include "kaput/geometry/TreeGenerator.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/TerrainGenerator.h"
#include "kaput/world/WorldTypes.h"

#include <cstdint>
#include <vector>

namespace kaput::world {

inline constexpr float kMaxForestDensity = 2.0f; // gestosc lasu w scenie: 0..2 (1 = naturalna)

[[nodiscard]] inline bool treePresent(const TreeInstance& t, float forestDensity) { return t.presence < forestDensity; }

// Wysokosc (i normalna) siatki chunka w punkcie (m wzgledem naroznika) - ta sama triangulacja co ChunkMesher.
float sampleChunkMesh(const ChunkMeshData& mesh, double chunkSize, float localX, float localZ,
                      glm::vec3* normal = nullptr);

// Kandydaci na drzewa i krzewy w chunku (mesh = siatka tego chunka, dowolny LOD).
std::vector<TreeInstance> placeTrees(const TerrainGenerator& terrain, const ChunkMeshData& mesh, double chunkSize);

} // namespace kaput::world
