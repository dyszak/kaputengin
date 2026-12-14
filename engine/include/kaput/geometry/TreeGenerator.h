#pragma once

// Proceduralne drzewa i krzewy (siatki po stronie CPU, bez Vulkan - testowane w tests/).
//
// Drzewo = rurki pnia i galezi (rekurencyjnie, z losowoscia z ziarna) + "karty" lisci/igiel: czworokaty,
// na ktorych ksztalt lisci rysuje shader (common/tree.glsl: treeLeafMask). Normalne kart sa odchylone od srodka
// korony (korona cieniowana jak bryla, nie jak zbior plaskich kart). Kazdy wierzcholek niesie dane wiatru:
// jak mocno ugina sie pien w tym miejscu, galaz, faze galezi i rodzaj (kora / liscie / igly).

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace kaput::geometry {

enum class TreeSpecies : std::uint8_t { Broadleaf, Conifer, Bush };
inline constexpr int kTreeSpeciesCount = 3;
inline constexpr int kTreeVariants = 3;                                // odmian na gatunek
inline constexpr int kTreeKinds = kTreeSpeciesCount * kTreeVariants;   // rodzaj = gatunek * kTreeVariants + odmiana
inline constexpr int kTreeLods = 2;                                    // 0 = pelne, 1 = uproszczone (dalej: impostor)

inline TreeSpecies treeSpecies(int kind) { return static_cast<TreeSpecies>(kind / kTreeVariants); }

// Rodzaj powierzchni (TreeVertex::wind.w = rodzaj + ao * 0.9).
// Leaves/Needles: karty z alpha testem (ksztalt w shaderze); LeafGeometry/NeedleGeometry: liscie i igly z trojkatow
// (TreeGeometry, 1.9) - bez alpha testu.
enum class TreeSurface : std::uint8_t { Bark = 0, Leaves = 1, Needles = 2, LeafGeometry = 3, NeedleGeometry = 4 };

struct TreeVertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
    // x: ugiecie pnia (0 u nasady .. 1 na czubku), y: ugiecie galezi (0 przy pniu .. 1 na koncu),
    // z: faza galezi 0..1, w: rodzaj (TreeSurface) + przeslanianie 0..1 * 0.9
    glm::vec4 wind;
};

struct TreeMesh {
    std::vector<TreeVertex> vertices;
    std::vector<std::uint32_t> indices;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    float trunkRadius = 0.0f; // przy ziemi (kolizje)
    float trunkHeight = 0.0f; // do pierwszych galezi (kolizje); 0 = bez pnia (krzew)
};

// Siatka rodzaju kind (0..kTreeKinds-1) w poziomie szczegolowosci lod (0..kTreeLods-1). Deterministyczna:
// odmiana wynika z kind, wiec te same dane daja te same drzewa na kazdym komputerze. Nasada w (0, 0, 0), +Y w gore.
TreeMesh generateTree(int kind, int lod);

} // namespace kaput::geometry
