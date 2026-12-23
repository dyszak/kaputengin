#pragma once

// Korona drzewa widziana z gory (ROADMAP 1.11): mapa kDim x kDim punktow, w kazdym gora i dol korony oraz normalna
// z gory. Liczona raz na rodzaj drzewa z wokseli (VoxelMesh) - z niej wypiekane sa kolumny dalekiego lasu
// (shaders/forest_proxy_bake.comp), bez marszu przez woksele dla kazdego drzewa.

#include "kaput/geometry/TreeGeometry.h"
#include "kaput/geometry/VoxelMesh.h"

#include <array>
#include <cstdint>

namespace kaput::geometry {

struct CanopyMap {
    static constexpr int kDim = 32;
    float halfWidth = 0.0f;   // mapa obejmuje x, z w [-halfWidth, halfWidth] (m, uklad siatki, skala 1)
    float height = 0.0f;      // najwyzszy punkt (m)
    float trunkRadius = 0.0f; // m, 0 = bez pnia
    float crownBase = 0.0f;   // poczatek korony (ulamek wysokosci; nizej goly pien)
    // x: gora | dol << 16 (ulamki height, 16 bitow; gora 0 = pusto), y: normalna xz (8 + 8 bitow snorm + 127)
    std::array<glm::uvec2, kDim * kDim> texels{};
    [[nodiscard]] bool empty() const { return height <= 0.0f; }
};

// Punkt mapy = pionowy promien przez woksele poziomu level: gora = pierwszy obecny woksel z gory, dol = najnizszy
// woksel lisci/igiel (drzewo bez lisci: najnizszy woksel). Woksele sa obecne z prawdopodobienstwem rownym kryciu,
// wiec udzial pelnych punktow to krycie korony z gory.
[[nodiscard]] CanopyMap buildCanopyMap(const VoxelMesh& voxels, TreeType type, int variant, std::uint32_t level = 1);

} // namespace kaput::geometry
