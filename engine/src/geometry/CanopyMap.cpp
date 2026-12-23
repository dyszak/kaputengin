#include "kaput/geometry/CanopyMap.h"

#include <algorithm>
#include <cmath>

namespace kaput::geometry {

CanopyMap buildCanopyMap(const VoxelMesh& voxels, TreeType type, int variant, std::uint32_t level) {
    CanopyMap map;
    if (voxels.empty()) return map;
    level = std::min(level, static_cast<std::uint32_t>(voxels.levels.size() - 1));
    const VoxelLevel& l = voxels.levels[level];
    const float size = l.origin.w;
    const glm::ivec3 dims(glm::ivec3(glm::uvec3(l.dims)) * static_cast<int>(kVoxelBrick));
    const glm::vec3 lo(l.origin), hi = lo + glm::vec3(dims) * size;
    // Pudelko obecnych wokseli (jak dims.w / occupiedEnd na GPU).
    const auto unpack = [](std::uint32_t v) { return glm::vec3(glm::uvec3(v & 1023u, (v >> 10) & 1023u, v >> 20)); };
    const glm::vec3 boxLo = lo + unpack(l.dims.w) * size, boxHi = lo + unpack(l.occupiedEnd) * size;
    map.halfWidth = std::max({-boxLo.x, boxHi.x, -boxLo.z, boxHi.z, 0.1f});
    map.height = std::max(boxHi.y, 0.1f);
    const TreeTrunk trunk = treeTrunk(type, variant);
    map.trunkRadius = trunk.radius;
    map.crownBase = std::clamp(trunk.height / map.height, 0.0f, 1.0f);
    const bool bare = type == TreeType::Dead;

    for (int z = 0; z < CanopyMap::kDim; ++z)
        for (int x = 0; x < CanopyMap::kDim; ++x) {
            const float px = ((static_cast<float>(x) + 0.5f) / CanopyMap::kDim * 2.0f - 1.0f) * map.halfWidth;
            const float pz = ((static_cast<float>(z) + 0.5f) / CanopyMap::kDim * 2.0f - 1.0f) * map.halfWidth;
            if (px < lo.x || px >= hi.x || pz < lo.z || pz >= hi.z) continue;
            const glm::ivec3 cell(static_cast<int>((px - lo.x) / size), 0, static_cast<int>((pz - lo.z) / size));
            float top = 0.0f, bottom = 0.0f;
            glm::vec3 normal(0.0f, 1.0f, 0.0f);
            for (int y = dims.y - 1; y >= 0; --y) {
                const auto bits = voxelAt(voxels, level, {cell.x, y, cell.z});
                if (!bits) continue;
                const VoxelSample s = decodeVoxel(*bits);
                if (!bare && s.surface != static_cast<std::uint32_t>(TreeSurface::LeafGeometry) &&
                    s.surface != static_cast<std::uint32_t>(TreeSurface::NeedleGeometry))
                    continue; // galaz pod liscmi i pien - pien dodaje wypiekanie
                const float y0 = lo.y + static_cast<float>(y) * size;
                if (top <= 0.0f) {
                    top = y0 + size;
                    normal = s.normal;
                }
                bottom = y0;
            }
            if (top <= 0.0f) continue;
            const auto unit = [&](float v) {
                return static_cast<std::uint32_t>(std::lround(std::clamp(v / map.height, 0.0f, 1.0f) * 65535.0f));
            };
            const auto snorm = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 127.0f) + 127); };
            glm::uvec2& t = map.texels[static_cast<std::size_t>(z * CanopyMap::kDim + x)];
            t.x = std::max(unit(top), 1u) | (unit(std::max(bottom, 0.0f)) << 16);
            // Normalna z gory: dol lisci odwrocony (kolumna ma y >= 0).
            t.y = snorm(normal.x) | (snorm(normal.z) << 8);
        }
    // Kolumna (2 m) jest szersza niz punkt mapy: z boku widac najnizsze liscie na calej jej szerokosci - dol z
    // sasiednich punktow (gora zostaje z jednego - krycie i ksztalt z gory).
    const auto source = map.texels;
    for (int z = 0; z < CanopyMap::kDim; ++z)
        for (int x = 0; x < CanopyMap::kDim; ++x) {
            glm::uvec2& t = map.texels[static_cast<std::size_t>(z * CanopyMap::kDim + x)];
            if ((t.x & 0xFFFFu) == 0u) continue;
            std::uint32_t bottom = t.x >> 16;
            for (int j = std::max(z - 1, 0); j <= std::min(z + 1, CanopyMap::kDim - 1); ++j)
                for (int i = std::max(x - 1, 0); i <= std::min(x + 1, CanopyMap::kDim - 1); ++i) {
                    const std::uint32_t v = source[static_cast<std::size_t>(j * CanopyMap::kDim + i)].x;
                    if ((v & 0xFFFFu) != 0u) bottom = std::min(bottom, v >> 16);
                }
            t.x = (t.x & 0xFFFFu) | (bottom << 16);
        }
    return map;
}

} // namespace kaput::geometry
