#pragma once

// Drzewa geometryczne (1.9): prawdziwe liscie i igly z trojkatow (bez kart z alfa), korony z wielu galezi,
// galezie rekurencyjnie do najmniejszych galazek, osiem gatunkow po kilka odmian. Siatki sa zasobami klastrowymi
// (geometry/ClusterMesh: hierarchia uproszczen zamiast recznych LOD), wiatr w TreeVertex::wind (common/cluster_wind.glsl).
// Czyste obliczenia (bez GPU), deterministyczne z (gatunek, odmiana) - mozna wolac w watkach.

#include "kaput/geometry/ClusterMesh.h"
#include "kaput/geometry/TreeGenerator.h"

#include <cstdint>

namespace kaput::geometry {

enum class TreeType : std::uint8_t { Oak, Beech, Birch, Pine, Spruce, Bush, Sapling, Dead };
inline constexpr int kTreeTypeCount = 8;
inline constexpr int kTreeTypeVariants = 4;
// Numer gatunku dla shaderow (ClusterInstance::params.x, common/tree.glsl: treeAlbedo): 0-2 to stare drzewa
// z kart (dawny TreeGenerator), od kTreeTypeShaderBase gatunki geometryczne w kolejnosci TreeType.
inline constexpr int kTreeTypeShaderBase = 3;
// Rodzaj drzewa geometrycznego = gatunek * kTreeTypeVariants + odmiana (world::TreeInstance::geoKind, zasoby
// klastrowe lasu w tej kolejnosci).
inline constexpr int kTreeGeometryKinds = kTreeTypeCount * kTreeTypeVariants;
inline TreeType treeTypeOf(int geoKind) { return static_cast<TreeType>(geoKind / kTreeTypeVariants); }

[[nodiscard]] const char* treeTypeName(TreeType type);

// Siatka gatunku type w odmianie variant (0..kTreeTypeVariants-1). Nasada w (0, 0, 0), +Y w gore. Liscie maja
// TreeSurface::LeafGeometry, igly TreeSurface::NeedleGeometry (uv.x = losowa wartosc liscia, uv.y = od nasady
// do czubka), kora TreeSurface::Bark.
[[nodiscard]] TreeMesh generateTreeGeometry(TreeType type, int variant);

// Pien do kolizji (bez budowania siatki): promien przy ziemi i wysokosc do pierwszych galezi; krzew - zera.
struct TreeTrunk {
    float radius = 0.0f, height = 0.0f;
};
[[nodiscard]] TreeTrunk treeTrunk(TreeType type, int variant);

// Zasob klastrowy drzewa: siatka + wiatr jako ClusterMesh::extra (wind.x w metrach: x wysokosc drzewa), liscie/igly jako elementy
// (ClusterBuildOptions::foliage). Kilkadziesiat ms - w watkach.
[[nodiscard]] ClusterMesh buildTreeClusterMesh(TreeType type, int variant);

} // namespace kaput::geometry
