#pragma once

// Rozmieszczenie drzew i krzewow na terenie (bez Vulkan - testowane w tests/).
//
// Deterministyczne, liczone z ziarna terenu: kandydat na siatce co kTreeSpacing (4 m) z losowym przesunieciem,
// los z hasha jego globalnych wspolrzednych (pcg). Las wg szumu w duzej skali (lasy i polany) z siatki lasu chunka
// (forestGrid: co 32 m, niezalezna od LOD siatki terenu), gatunek wg wysokosci (wyzej iglaste) i plam, wysokosc
// i nachylenie z siatki chunka (drzewa stoja na tym, co widac). Gestosc lasu ze sceny nie zmienia kandydatow: kazdy
// ma "presence", a rysowane i kolidujace sa te z presence < gestosc.
//
// Te same reguly sa w shaders/common/forest.glsl: renderer liczy drzewa na GPU (TreeRenderer, bez danych instancji
// z CPU), a fizyka - tutaj (kolizje pni w chunkach przy graczu). Zmiana jednego = zmiana drugiego (ta sama kolejnosc
// losowan i dzialan; roznice zaokraglen float GPU/CPU moga rzadko rozstrzygnac prog inaczej).

#include "kaput/geometry/TreeGenerator.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/TerrainGenerator.h"
#include "kaput/world/TreeInstance.h"
#include "kaput/world/WorldTypes.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace kaput::world {

inline constexpr float kMaxForestDensity = 2.0f;  // gestosc lasu w scenie: 0..2 (1 = naturalna)
inline constexpr float kTreeSpacing = 4.0f;       // m - siatka kandydatow (do ~625 drzew i krzewow na ha)
inline constexpr int kForestCellTrees = 8;        // kandydatow na bok komorki lasu
inline constexpr float kForestCell = kTreeSpacing * kForestCellTrees; // 32 m - komorka (odrzucanie na GPU)

[[nodiscard]] inline bool treePresent(const TreeInstance& t, float forestDensity) { return t.presence < forestDensity; }

// Siatka lasu chunka: (cells + 1)^2 probek co kForestCell, wiersz po wierszu (z, potem x); x = las 0..1
// (0 = laka, 1 = gesty las), y = plamy (wiecej iglastych), z = wysokosc terenu, w = normalna.y. Z generatora
// terenu, niezalezna od LOD siatki - czy drzewo rosnie, nie zmienia sie przy zmianie LOD chunka (z siatki
// bierze sie tylko wysokosc, na ktorej stoi).
struct ForestGrid {
    int cells = 0; // komorek na bok
    std::vector<glm::vec4> samples;
};
[[nodiscard]] ForestGrid forestGrid(const TerrainGenerator& terrain, ChunkCoord coord, double chunkSize);
// Interpolacja dwuliniowa (m wzgledem naroznika chunka); poza chunkiem przedluzona skrajna komorka.
[[nodiscard]] glm::vec4 sampleForest(const ForestGrid& grid, float localX, float localZ);
// Ziarno rozmieszczenia (z ziarna terenu).
[[nodiscard]] std::uint32_t forestSeed(const TerrainGenerator& terrain);

// Wysokosc (i normalna) siatki chunka w punkcie (m wzgledem naroznika) - ta sama triangulacja co ChunkMesher.
float sampleChunkMesh(const ChunkMeshData& mesh, double chunkSize, float localX, float localZ,
                      glm::vec3* normal = nullptr);

// Zakres wysokosci siatki chunka w komorkach lasu (cells^2, x = min, y = max) - obrysy komorek na GPU.
[[nodiscard]] std::vector<glm::vec2> forestCellHeights(const ChunkMeshData& mesh, double chunkSize);

// Kandydat (ix, iz) chunka (0..chunkSize/kTreeSpacing - 1): drzewo albo nic (laka, plaza, skala, snieg,
// presence >= kMaxForestDensity).
[[nodiscard]] std::optional<TreeInstance> placeTree(std::uint32_t seed, ChunkCoord coord, int ix, int iz,
                                                    const ForestGrid& forest, const ChunkMeshData& mesh,
                                                    double chunkSize);

// Daleki las bez instancji (ROADMAP 1.11, world/ForestProxy.h): krzewy i mlode drzewa do niego nie wchodza (z daleka
// ich nie widac, a jako instancje maja krotszy zasieg).
inline constexpr float kForestCrownReach = 14.0f; // najszersza korona od pnia (m, z najwieksza skala; test geometrii)
[[nodiscard]] bool inForestProxy(const TreeInstance& t);
// Maska komorek chunka (bit = cz * 8 + cx, komorka kForestCell), nad ktorymi moze byc korona dalekiego lasu przy
// najwiekszej gestosci - takze drzew z pasa sasiednich chunkow (kandydaci poza chunkiem: ten sam hash,
// przedluzona siatka lasu - tak samo liczy wypiekanie na GPU). Dla chunkow 8 x 8 komorek; inne - pelna maska.
[[nodiscard]] std::uint64_t forestProxyCells(std::uint32_t seed, ChunkCoord coord, const ForestGrid& forest, double chunkSize);

// Wszyscy kandydaci chunka (mesh = siatka tego chunka, dowolny LOD).
std::vector<TreeInstance> placeTrees(const TerrainGenerator& terrain, const ChunkMeshData& mesh, double chunkSize);

} // namespace kaput::world
