#pragma once

// Drzewa geometryczne (1.9): prawdziwe liscie i igly z trojkatow (bez kart z alfa), korony z wielu galezi,
// galezie rekurencyjnie do najmniejszych galazek, osiem gatunkow po kilka odmian. Siatki sa zasobami klastrowymi
// (geometry/ClusterMesh: hierarchia uproszczen zamiast recznych LOD), wiatr jak w TreeGenerator (TreeVertex::wind).
// Czyste obliczenia (bez GPU), deterministyczne z (gatunek, odmiana) - mozna wolac w watkach.

#include "kaput/geometry/TreeGenerator.h"

#include <cstdint>

namespace kaput::geometry {

enum class TreeType : std::uint8_t { Oak, Beech, Birch, Pine, Spruce, Bush, Sapling, Dead };
inline constexpr int kTreeTypeCount = 8;
inline constexpr int kTreeTypeVariants = 4;
// Numer gatunku dla shaderow (ClusterInstance::params.x, common/tree.glsl: treeAlbedo): 0-2 to stare drzewa
// z kart (TreeGenerator), od kTreeTypeShaderBase gatunki geometryczne w kolejnosci TreeType.
inline constexpr int kTreeTypeShaderBase = 3;

[[nodiscard]] const char* treeTypeName(TreeType type);

// Siatka gatunku type w odmianie variant (0..kTreeTypeVariants-1). Nasada w (0, 0, 0), +Y w gore. Liscie maja
// TreeSurface::LeafGeometry, igly TreeSurface::NeedleGeometry (uv.x = losowa wartosc liscia, uv.y = od nasady
// do czubka), kora TreeSurface::Bark.
[[nodiscard]] TreeMesh generateTreeGeometry(TreeType type, int variant);

} // namespace kaput::geometry
