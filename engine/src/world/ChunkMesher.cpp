#include "kaput/world/ChunkMesher.h"

#include <algorithm>
#include <limits>

namespace kaput::world {

ChunkMeshData buildChunkMesh(const TerrainGenerator& terrain, ChunkCoord coord, int lod, double chunkSize,
                             int baseResolution) {
    ChunkMeshData out;
    out.coord = coord;
    out.lod = lod;

    const int res = std::max(2, baseResolution >> std::max(0, lod));
    out.resolution = res;

    const double cell = chunkSize / res;
    const WorldPos origin = chunkOrigin(coord, chunkSize);
    const auto vpr = static_cast<std::uint32_t>(res + 1); // wierzcholki na wiersz

    out.vertices.reserve(static_cast<std::size_t>(vpr) * vpr + 4u * vpr);
    out.indices.reserve(static_cast<std::size_t>(res) * res * 6u + 4u * res * 12u);

    float minY = std::numeric_limits<float>::max();
    float maxY = std::numeric_limits<float>::lowest();

    // --- siatka wysokosci ---
    for (int z = 0; z <= res; ++z) {
        for (int x = 0; x <= res; ++x) {
            const double wx = origin.x + x * cell;
            const double wz = origin.z + z * cell;
            const auto h = static_cast<float>(terrain.heightAt(wx, wz));
            minY = std::min(minY, h);
            maxY = std::max(maxY, h);
            out.vertices.push_back({glm::vec3(static_cast<float>(x * cell), h, static_cast<float>(z * cell)),
                                    terrain.normalAt(wx, wz, cell)});
        }
    }

    // Trojkaty CCW patrzac z gory (+Y).
    for (std::uint32_t z = 0; z < static_cast<std::uint32_t>(res); ++z) {
        for (std::uint32_t x = 0; x < static_cast<std::uint32_t>(res); ++x) {
            const std::uint32_t i0 = z * vpr + x;
            const std::uint32_t i1 = i0 + 1;
            const std::uint32_t i2 = i0 + vpr;
            const std::uint32_t i3 = i2 + 1;
            out.indices.insert(out.indices.end(), {i0, i2, i3, i0, i3, i1});
        }
    }

    // --- spodniczki na krawedziach ---
    const auto skirtDepth = static_cast<float>(cell * 2.0 + 4.0);
    auto addSkirt = [&](auto gridIndexAt) {
        const auto firstBottom = static_cast<std::uint32_t>(out.vertices.size());
        for (int i = 0; i <= res; ++i) {
            TerrainVertex v = out.vertices[gridIndexAt(static_cast<std::uint32_t>(i))];
            v.position.y -= skirtDepth;
            minY = std::min(minY, v.position.y);
            out.vertices.push_back(v);
        }
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(res); ++i) {
            const std::uint32_t a = gridIndexAt(i), b = gridIndexAt(i + 1);
            const std::uint32_t c = firstBottom + i, d = c + 1;
            // Obie strony, zeby nie zalezec od kierunku krawedzi przy backface cullingu.
            out.indices.insert(out.indices.end(), {a, c, d, a, d, b, a, d, c, a, b, d});
        }
    };
    const auto r = static_cast<std::uint32_t>(res);
    addSkirt([&](std::uint32_t i) { return i; });           // z = 0
    addSkirt([&](std::uint32_t i) { return r * vpr + i; }); // z = res
    addSkirt([&](std::uint32_t i) { return i * vpr; });     // x = 0
    addSkirt([&](std::uint32_t i) { return i * vpr + r; }); // x = res

    out.minY = minY;
    out.maxY = maxY;
    return out;
}

} // namespace kaput::world
