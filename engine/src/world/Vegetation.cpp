#include "kaput/world/Vegetation.h"

#include <algorithm>
#include <cmath>

namespace kaput::world {
namespace {

std::uint32_t pcg(std::uint32_t v) {
    const std::uint32_t state = v * 747796405u + 2891336453u;
    const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

constexpr double kCell = 6.4; // m - siatka kandydatow

} // namespace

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

std::vector<TreeInstance> placeTrees(const TerrainGenerator& terrain, const ChunkMeshData& mesh, double chunkSize) {
    std::vector<TreeInstance> out;
    const int cells = std::max(1, static_cast<int>(std::lround(chunkSize / kCell)));
    const double cell = chunkSize / cells;
    const WorldPos origin = chunkOrigin(mesh.coord, chunkSize);
    const std::uint32_t seed = pcg(terrain.settings().seed ^ 0x7e57u);

    for (int z = 0; z < cells; ++z) {
        for (int x = 0; x < cells; ++x) {
            const auto gx = static_cast<std::uint32_t>(mesh.coord.x * cells + x);
            const auto gz = static_cast<std::uint32_t>(mesh.coord.z * cells + z);
            std::uint32_t h = pcg(seed ^ pcg(gx * 73856093u ^ pcg(gz * 19349663u + 7u)));
            auto rnd = [&h] {
                h = pcg(h);
                return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
            };
            const float lx = static_cast<float>((x + 0.5 + (rnd() - 0.5) * 0.8) * cell);
            const float lz = static_cast<float>((z + 0.5 + (rnd() - 0.5) * 0.8) * cell);
            const double wx = origin.x + lx, wz = origin.z + lz;

            // Las i polany (szum w duzej skali) - 0 = laka, 1 = gesty las.
            const double n = terrain.noise(wx / 650.0, wz / 650.0) * 0.75 + terrain.noise(wx / 160.0 + 17.0, wz / 160.0 - 9.0) * 0.25;
            const float forest = smoothstep(0.0f, 0.45f, static_cast<float>(n) + 0.05f);
            const bool bush = rnd() < 0.3f;
            const float chance = bush ? 0.15f + 0.5f * forest : forest;
            const float presence = rnd() / std::max(chance, 1e-3f);
            if (presence >= kMaxForestDensity) continue;

            glm::vec3 normal;
            const float y = sampleChunkMesh(mesh, chunkSize, lx, lz, &normal);
            const float jitter = (rnd() - 0.5f) * 6.0f;
            // Nie na plazy, stromych stokach (skala) i w sniegu.
            if (y < 9.0f + jitter * 0.5f || y > 150.0f + jitter * 4.0f) continue;
            if (normal.y < (bush ? 0.78f : 0.84f)) continue;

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
                // Wyzej iglaste, nizej liesciaste; plamami (szum) - lasy mieszane.
                const float patch = static_cast<float>(terrain.noise(wx / 400.0 + 50.0, wz / 400.0));
                const float coniferChance = std::clamp(smoothstep(35.0f, 100.0f, y + jitter * 5.0f) + patch * 0.4f, 0.0f, 1.0f);
                species = static_cast<int>(rnd() < coniferChance ? geometry::TreeSpecies::Conifer : geometry::TreeSpecies::Broadleaf);
                t.scale = 0.8f + rnd() * 0.45f;
            }
            const int variant = std::min(static_cast<int>(rnd() * geometry::kTreeVariants), geometry::kTreeVariants - 1);
            t.kind = static_cast<std::uint32_t>(species * geometry::kTreeVariants + variant);
            out.push_back(t);
        }
    }
    return out;
}

} // namespace kaput::world
