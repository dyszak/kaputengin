#include "kaput/world/Vegetation.h"

#include "kaput/geometry/TreeGeometry.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace kaput::world {
namespace {

// shaders/common/forest.glsl: forestPcg
std::uint32_t pcg(std::uint32_t v) {
    const std::uint32_t state = v * 747796405u + 2891336453u;
    const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

int candidatesPerChunk(double chunkSize) { return std::max(1, static_cast<int>(std::lround(chunkSize / kTreeSpacing))); }

} // namespace

std::uint32_t forestSeed(const TerrainGenerator& terrain) { return pcg(terrain.settings().seed ^ 0x7e57u); }

ForestGrid forestGrid(const TerrainGenerator& terrain, ChunkCoord coord, double chunkSize) {
    ForestGrid g;
    g.cells = std::max(1, static_cast<int>(std::lround(chunkSize / kForestCell)));
    const double cell = chunkSize / g.cells;
    const WorldPos origin = chunkOrigin(coord, chunkSize);
    g.samples.reserve(static_cast<std::size_t>((g.cells + 1) * (g.cells + 1)));
    for (int z = 0; z <= g.cells; ++z)
        for (int x = 0; x <= g.cells; ++x) {
            const double wx = origin.x + x * cell, wz = origin.z + z * cell;
            // Las i polany (szum w duzej skali), plamy iglastych.
            const double n = terrain.noise(wx / 650.0, wz / 650.0) * 0.75 + terrain.noise(wx / 160.0 + 17.0, wz / 160.0 - 9.0) * 0.25;
            const float forest = smoothstep(0.0f, 0.45f, static_cast<float>(n) + 0.05f);
            const auto patch = static_cast<float>(terrain.noise(wx / 400.0 + 50.0, wz / 400.0));
            const auto height = static_cast<float>(terrain.heightAt(wx, wz));
            const float slope = terrain.normalAt(wx, wz, kTreeSpacing).y;
            g.samples.emplace_back(forest, patch, height, slope);
        }
    return g;
}

glm::vec4 sampleForest(const ForestGrid& grid, float localX, float localZ) {
    if (grid.cells <= 0 || grid.samples.empty()) return glm::vec4(0.0f);
    const float qx = localX / kForestCell, qz = localZ / kForestCell;
    const int cx = std::clamp(static_cast<int>(std::floor(qx)), 0, grid.cells - 1);
    const int cz = std::clamp(static_cast<int>(std::floor(qz)), 0, grid.cells - 1);
    const float fx = qx - static_cast<float>(cx), fz = qz - static_cast<float>(cz);
    const int row = grid.cells + 1;
    const auto at = [&](int x, int z) { return grid.samples[static_cast<std::size_t>(z * row + x)]; };
    const glm::vec4 a = at(cx, cz) + (at(cx + 1, cz) - at(cx, cz)) * fx;
    const glm::vec4 b = at(cx, cz + 1) + (at(cx + 1, cz + 1) - at(cx, cz + 1)) * fx;
    return a + (b - a) * fz;
}

float sampleChunkMesh(const ChunkMeshData& mesh, double chunkSize, float localX, float localZ, glm::vec3* normal) {
    const int res = mesh.resolution;
    const auto vpr = static_cast<std::size_t>(res + 1);
    if (res <= 0 || mesh.vertices.size() < vpr * vpr) return 0.0f;
    const auto cell = static_cast<float>(chunkSize / res);
    const float qx = std::clamp(localX / cell, 0.0f, static_cast<float>(res) - 0.001f);
    const float qz = std::clamp(localZ / cell, 0.0f, static_cast<float>(res) - 0.001f);
    const auto cx = static_cast<std::size_t>(qx), cz = static_cast<std::size_t>(qz);
    const float fx = qx - static_cast<float>(cx), fz = qz - static_cast<float>(cz);
    const std::size_t i0 = cz * vpr + cx, i1 = i0 + 1, i2 = i0 + vpr, i3 = i2 + 1;
    const auto& v = mesh.vertices;
    float h;
    glm::vec3 n;
    if (fz > fx) { // trojkat i0, i2, i3
        h = v[i0].position.y + (v[i3].position.y - v[i2].position.y) * fx + (v[i2].position.y - v[i0].position.y) * fz;
        n = v[i0].normal + (v[i3].normal - v[i2].normal) * fx + (v[i2].normal - v[i0].normal) * fz;
    } else { // trojkat i0, i3, i1
        h = v[i0].position.y + (v[i1].position.y - v[i0].position.y) * fx + (v[i3].position.y - v[i1].position.y) * fz;
        n = v[i0].normal + (v[i1].normal - v[i0].normal) * fx + (v[i3].normal - v[i1].normal) * fz;
    }
    if (normal) *normal = glm::normalize(n);
    return h;
}

std::vector<glm::vec2> forestCellHeights(const ChunkMeshData& mesh, double chunkSize) {
    const int cells = std::max(1, static_cast<int>(std::lround(chunkSize / kForestCell)));
    std::vector<glm::vec2> out(static_cast<std::size_t>(cells * cells), glm::vec2(mesh.minY, mesh.maxY));
    const int res = mesh.resolution;
    const int vpr = res + 1;
    if (res <= 0 || mesh.vertices.size() < static_cast<std::size_t>(vpr * vpr)) return out;
    const double cell = chunkSize / res, forestCell = chunkSize / cells;
    auto range = [&](int c) {
        const int a = std::clamp(static_cast<int>(std::floor(c * forestCell / cell)), 0, res);
        const int b = std::clamp(static_cast<int>(std::ceil((c + 1) * forestCell / cell)), 0, res);
        return std::pair{a, b};
    };
    for (int cz = 0; cz < cells; ++cz)
        for (int cx = 0; cx < cells; ++cx) {
            const auto [x0, x1] = range(cx);
            const auto [z0, z1] = range(cz);
            glm::vec2 h(std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest());
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    const float y = mesh.vertices[static_cast<std::size_t>(z * vpr + x)].position.y;
                    h = {std::min(h.x, y), std::max(h.y, y)};
                }
            out[static_cast<std::size_t>(cz * cells + cx)] = h;
        }
    return out;
}

// shaders/common/forest.glsl: forestPlace - ta sama kolejnosc losowan i dzialan.
std::optional<TreeInstance> placeTree(std::uint32_t seed, ChunkCoord coord, int ix, int iz, const ForestGrid& forest,
                                      const ChunkMeshData& mesh, double chunkSize) {
    const int perChunk = candidatesPerChunk(chunkSize);
    const auto gx = static_cast<std::uint32_t>(coord.x * perChunk + ix);
    const auto gz = static_cast<std::uint32_t>(coord.z * perChunk + iz);
    std::uint32_t h = pcg(seed ^ pcg(gx * 73856093u ^ pcg(gz * 19349663u + 7u)));
    auto rnd = [&h] {
        h = pcg(h);
        return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
    };
    const float lx = (static_cast<float>(ix) + 0.5f + (rnd() - 0.5f) * 0.8f) * kTreeSpacing;
    const float lz = (static_cast<float>(iz) + 0.5f + (rnd() - 0.5f) * 0.8f) * kTreeSpacing;
    const glm::vec4 f = sampleForest(forest, lx, lz);
    const bool bush = rnd() < 0.3f;
    const float chance = bush ? 0.15f + 0.5f * f.x : f.x;
    const float presence = rnd() / std::max(chance, 1e-3f);
    if (presence >= kMaxForestDensity) return std::nullopt;

    const float jitter = (rnd() - 0.5f) * 6.0f;
    // Nie na plazy, stromych stokach (skala) i w sniegu - z siatki lasu (niezaleznie od LOD).
    if (f.z < 9.0f + jitter * 0.5f || f.z > 150.0f + jitter * 4.0f) return std::nullopt;
    if (f.w < (bush ? 0.78f : 0.84f)) return std::nullopt;
    const float y = sampleChunkMesh(mesh, chunkSize, lx, lz);

    TreeInstance t;
    t.position = {lx, y, lz};
    t.presence = presence;
    t.rotation = rnd() * 6.2831853f;
    t.tint = rnd();
    int species;
    if (bush) {
        species = static_cast<int>(geometry::TreeSpecies::Bush);
        t.scale = 0.7f + rnd() * 0.6f;
    } else {
        // Wyzej iglaste, nizej liesciaste; plamami - lasy mieszane.
        const float coniferChance = std::clamp(smoothstep(35.0f, 100.0f, f.z + jitter * 5.0f) + f.y * 0.4f, 0.0f, 1.0f);
        species = static_cast<int>(rnd() < coniferChance ? geometry::TreeSpecies::Conifer : geometry::TreeSpecies::Broadleaf);
        t.scale = 0.8f + rnd() * 0.45f;
    }
    const int variant = std::min(static_cast<int>(rnd() * geometry::kTreeVariants), geometry::kTreeVariants - 1);
    t.kind = static_cast<std::uint32_t>(species * geometry::kTreeVariants + variant);
    // Drzewo geometryczne (1.9b): gatunek z rodzaju i dwoch kolejnych losowan (wczesniejsze bez zmian).
    const float pick = rnd();
    const int geoVariant = std::min(static_cast<int>(rnd() * geometry::kTreeTypeVariants), geometry::kTreeTypeVariants - 1);
    geometry::TreeType type;
    if (bush) type = geometry::TreeType::Bush;
    else if (species == static_cast<int>(geometry::TreeSpecies::Conifer))
        type = pick < 0.4f ? geometry::TreeType::Pine : geometry::TreeType::Spruce;
    else if (pick < 0.3f) type = geometry::TreeType::Oak;
    else if (pick < 0.58f) type = geometry::TreeType::Beech;
    else if (pick < 0.83f) type = geometry::TreeType::Birch;
    else if (pick < 0.95f) type = geometry::TreeType::Sapling;
    else type = geometry::TreeType::Dead;
    t.geoKind = static_cast<std::uint32_t>(static_cast<int>(type) * geometry::kTreeTypeVariants + geoVariant);
    return t;
}

bool inForestProxy(const TreeInstance& t) {
    const geometry::TreeType type = geometry::treeTypeOf(static_cast<int>(t.geoKind));
    return type != geometry::TreeType::Bush && type != geometry::TreeType::Sapling;
}

std::uint64_t forestProxyCells(std::uint32_t seed, ChunkCoord coord, const ForestGrid& forest, double chunkSize) {
    if (forest.cells != 8) return ~std::uint64_t(0);
    const ChunkMeshData noMesh; // wysokosc nasady niepotrzebna
    const int n = candidatesPerChunk(chunkSize);
    const int margin = static_cast<int>(std::ceil(kForestCrownReach / kTreeSpacing));
    std::uint64_t mask = 0;
    for (int iz = -margin; iz < n + margin; ++iz)
        for (int ix = -margin; ix < n + margin; ++ix) {
            const auto t = placeTree(seed, coord, ix, iz, forest, noMesh, chunkSize);
            if (!t || !inForestProxy(*t)) continue;
            const auto cell = [](float v) { return static_cast<int>(std::floor(v / kForestCell)); };
            const int x0 = std::max(cell(t->position.x - kForestCrownReach), 0), x1 = std::min(cell(t->position.x + kForestCrownReach), 7);
            const int z0 = std::max(cell(t->position.z - kForestCrownReach), 0), z1 = std::min(cell(t->position.z + kForestCrownReach), 7);
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) mask |= std::uint64_t(1) << (z * 8 + x);
        }
    return mask;
}

std::vector<TreeInstance> placeTrees(const TerrainGenerator& terrain, const ChunkMeshData& mesh, double chunkSize) {
    std::vector<TreeInstance> out;
    const ForestGrid forest = forestGrid(terrain, mesh.coord, chunkSize);
    const std::uint32_t seed = forestSeed(terrain);
    const int n = candidatesPerChunk(chunkSize);
    for (int iz = 0; iz < n; ++iz)
        for (int ix = 0; ix < n; ++ix)
            if (auto t = placeTree(seed, mesh.coord, ix, iz, forest, mesh, chunkSize)) out.push_back(*t);
    return out;
}

} // namespace kaput::world
