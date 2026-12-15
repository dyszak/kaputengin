#include "kaput/geometry/VoxelMesh.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace kaput::geometry {

namespace {

constexpr std::uint32_t kSurfaceKinds = 4; // kora, liscie, igly, bez danych (kVoxelSurfaceNone)
std::uint32_t surfaceSlot(std::uint32_t surface) { return surface == 0 ? 0 : surface == 3 ? 1 : surface == 4 ? 2 : 3; }
constexpr std::uint32_t kSlotSurface[kSurfaceKinds] = {0, 3, 4, kVoxelSurfaceNone};

// Wypiekanie: sumy na woksel (pole powierzchni, normalna i AO wazone polem, pokrycie rzutowane w osiach).
struct Accum {
    float area = 0.0f;
    glm::vec3 normal{0.0f};
    glm::vec3 cover{0.0f}; // poziom 0: suma |n_os| * pole / pole sciany; potem krycie w osi (0..1)
    float ao = 0.0f;
    float surface[kSurfaceKinds] = {};
};

struct Grid {
    glm::ivec3 size{0};
    std::vector<Accum> cells;
    [[nodiscard]] std::size_t index(glm::ivec3 v) const {
        return static_cast<std::size_t>(v.x) + static_cast<std::size_t>(size.x) *
                                                     (static_cast<std::size_t>(v.y) + static_cast<std::size_t>(size.y) * static_cast<std::size_t>(v.z));
    }
    [[nodiscard]] bool inside(glm::ivec3 v) const {
        return v.x >= 0 && v.y >= 0 && v.z >= 0 && v.x < size.x && v.y < size.y && v.z < size.z;
    }
};

float signNotZero(float v) { return v >= 0.0f ? 1.0f : -1.0f; }

float opacityOf(const Accum& a) { return std::max(a.cover.x, std::max(a.cover.y, a.cover.z)); }

// Deterministyczny wybor wokseli: woksel o kryciu a zostaje z prawdopodobienstwem a (skrot wspolrzednych i poziomu)
// jako pelna komorka - oczekiwane pokrycie jak w zrodle, a marsz promienia czyta tylko maski cegielek.
float keepHash(glm::ivec3 v, std::uint32_t level) {
    std::uint32_t h = static_cast<std::uint32_t>(v.x) * 0x8da6b343u ^ static_cast<std::uint32_t>(v.y) * 0xd8163841u ^
                      static_cast<std::uint32_t>(v.z) * 0xcb1ab31fu ^ (level + 1u) * 0x9E3779B9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return static_cast<float>(h >> 8) / 16777216.0f;
}

// Wyjscie promienia z pudelka [lo, hi] (uklad siatki wokseli) - najmniejsze t na plaszczyznach wyjscia.
float exitT(const glm::vec3& o, const glm::vec3& d, const glm::vec3& lo, const glm::vec3& hi) {
    float t = std::numeric_limits<float>::max();
    for (int a = 0; a < 3; ++a) {
        if (d[a] > 0.0f) t = std::min(t, (hi[a] - o[a]) / d[a]);
        else if (d[a] < 0.0f) t = std::min(t, (lo[a] - o[a]) / d[a]);
    }
    return t;
}

} // namespace

std::uint32_t encodeVoxel(const VoxelSample& v) {
    glm::vec3 n = v.normal;
    const float l1 = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
    n = l1 > 1e-8f ? n / l1 : glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec2 e(n.x, n.y);
    if (n.z < 0.0f) e = glm::vec2((1.0f - std::abs(n.y)) * signNotZero(n.x), (1.0f - std::abs(n.x)) * signNotZero(n.y));
    auto q8 = [](float x) { return static_cast<std::uint32_t>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f)); };
    const std::uint32_t ex = q8(e.x * 0.5f + 0.5f), ey = q8(e.y * 0.5f + 0.5f);
    const std::uint32_t op = q8(v.opacity);
    const auto ao = static_cast<std::uint32_t>(std::lround(std::clamp(v.ao, 0.0f, 1.0f) * 15.0f));
    return ex | (ey << 8) | (op << 16) | (ao << 24) | ((std::min(v.surface, 15u)) << 28);
}

VoxelSample decodeVoxel(std::uint32_t bits) {
    VoxelSample v;
    const glm::vec2 e(static_cast<float>(bits & 0xFFu) / 255.0f * 2.0f - 1.0f,
                      static_cast<float>((bits >> 8) & 0xFFu) / 255.0f * 2.0f - 1.0f);
    glm::vec3 n(e.x, e.y, 1.0f - std::abs(e.x) - std::abs(e.y));
    if (n.z < 0.0f) {
        const glm::vec2 xy((1.0f - std::abs(e.y)) * signNotZero(e.x), (1.0f - std::abs(e.x)) * signNotZero(e.y));
        n.x = xy.x;
        n.y = xy.y;
    }
    v.normal = glm::normalize(n);
    v.opacity = static_cast<float>((bits >> 16) & 0xFFu) / 255.0f;
    v.ao = static_cast<float>((bits >> 24) & 0xFu) / 15.0f;
    v.surface = bits >> 28;
    return v;
}

VoxelMesh buildVoxelMesh(const ClusterMesh& mesh, const VoxelBuildOptions& options) {
    VoxelMesh out;
    // Geometria oryginalna: klastry poziomu 0 (refined < 0).
    struct Tri {
        std::uint32_t v[3];
    };
    std::vector<Tri> tris;
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for (const MeshCluster& c : mesh.clusters) {
        if (c.refined >= 0) continue;
        for (std::uint32_t t = 0; t < c.triangleCount; ++t) {
            Tri tri;
            for (std::uint32_t k = 0; k < 3; ++k) {
                const std::uint32_t local = mesh.clusterTriangles[c.triangleOffset + t * 3 + k];
                tri.v[k] = mesh.clusterVertices[c.vertexOffset + local];
                lo = glm::min(lo, mesh.vertices[tri.v[k]].position);
                hi = glm::max(hi, mesh.vertices[tri.v[k]].position);
            }
            tris.push_back(tri);
        }
    }
    if (tris.empty()) return out;

    const std::uint32_t resolution = std::clamp((options.resolution + 3u) & ~3u, 4u, 2048u);
    const glm::vec3 extent = glm::max(hi - lo, glm::vec3(1e-4f));
    const float voxel = std::max(extent.x, std::max(extent.y, extent.z)) / static_cast<float>(resolution);
    // Pol woksela zapasu z kazdej strony; wymiary poziomu 0 - wielokrotnosc cegielki.
    const glm::vec3 origin = lo - glm::vec3(voxel * 0.5f);
    const std::uint32_t levelCount = std::clamp(options.levels, 1u, kVoxelMaxLevels);
    const int align = static_cast<int>(kVoxelBrick);
    Grid g0;
    g0.size = glm::ivec3(glm::ceil((extent + voxel) / voxel));
    g0.size = (g0.size + glm::ivec3(align - 1)) / align * align; // < 4096 wokseli w osi (pozycja cegielki: 10 bitow)
    g0.cells.resize(static_cast<std::size_t>(g0.size.x) * g0.size.y * g0.size.z);

    // Probki powierzchni (sekwencja R2 w trojkacie): pole, normalna, pokrycie w osiach, AO, rodzaj powierzchni.
    const float face = voxel * voxel;
    // Korona: srodek i rozrzut probek lisci (normalna elipsoidy korony - swiatlo z kazdego kierunku jak na bryle).
    double foliageWeight = 0.0;
    glm::dvec3 foliageSum(0.0), foliageSq(0.0);
    for (const Tri& t : tris) {
        const Vertex& a = mesh.vertices[t.v[0]];
        const Vertex& b = mesh.vertices[t.v[1]];
        const Vertex& c = mesh.vertices[t.v[2]];
        const glm::vec3 cross = glm::cross(b.position - a.position, c.position - a.position);
        const float area = 0.5f * glm::length(cross);
        if (area <= 0.0f) continue;
        const glm::vec3 faceNormal = cross / (2.0f * area);
        std::uint32_t slot = 3;
        float ao = 1.0f;
        if (!mesh.extra.empty()) {
            const float w = mesh.extra[t.v[0]].w;
            if (w >= 0.0f) {
                slot = surfaceSlot(static_cast<std::uint32_t>(std::floor(w + 0.001f)));
                ao = std::clamp((w - std::floor(w + 0.001f)) / 0.9f, 0.0f, 1.0f);
            }
        }
        const auto samples = static_cast<std::uint32_t>(
            std::clamp(std::ceil(area / face * options.samplesPerVoxel), 1.0f, 4096.0f));
        const float weight = area / static_cast<float>(samples);
        for (std::uint32_t s = 0; s < samples; ++s) {
            float u = 1.0f / 3.0f, v = 1.0f / 3.0f;
            if (samples > 1) {
                u = std::fmod(0.5f + 0.7548776662f * static_cast<float>(s), 1.0f);
                v = std::fmod(0.5f + 0.5698402910f * static_cast<float>(s), 1.0f);
                if (u + v > 1.0f) {
                    u = 1.0f - u;
                    v = 1.0f - v;
                }
            }
            const glm::vec3 p = a.position + (b.position - a.position) * u + (c.position - a.position) * v;
            glm::vec3 n = a.normal * (1.0f - u - v) + b.normal * u + c.normal * v;
            const float nl = glm::length(n);
            n = nl > 1e-6f ? n / nl : faceNormal;
            const glm::ivec3 cell = glm::clamp(glm::ivec3(glm::floor((p - origin) / voxel)), glm::ivec3(0), g0.size - 1);
            Accum& acc = g0.cells[g0.index(cell)];
            acc.area += weight;
            acc.normal += n * weight;
            acc.cover += glm::abs(faceNormal) * (weight / face);
            acc.ao += ao * weight;
            acc.surface[slot] += weight;
            if (slot == 1 || slot == 2) {
                foliageWeight += weight;
                foliageSum += glm::dvec3(p) * static_cast<double>(weight);
                foliageSq += glm::dvec3(p) * glm::dvec3(p) * static_cast<double>(weight);
            }
        }
    }
    for (Accum& acc : g0.cells) acc.cover = glm::min(acc.cover, glm::vec3(1.0f));
    glm::vec3 crownCenter(0.0f), crownRadius(1.0f);
    if (foliageWeight > 0.0) {
        const glm::dvec3 mean = foliageSum / foliageWeight;
        const glm::dvec3 var = glm::max(foliageSq / foliageWeight - mean * mean, glm::dvec3(1e-6));
        crownCenter = glm::vec3(mean);
        crownRadius = glm::max(glm::vec3(glm::sqrt(var)) * 1.7f, glm::vec3(voxel)); // ~ brzeg korony
    }

    // Poziomy grubsze: 2 x 2 x 2 dzieci. Krycie w osi: dzieci jedno za drugim wzdluz osi skladaja sie
    // (1 - (1 - a)(1 - b)), cztery kolumny obok siebie - srednia.
    std::vector<Grid> grids;
    grids.push_back(std::move(g0));
    for (std::uint32_t l = 1; l < levelCount; ++l) {
        const Grid& f = grids.back();
        if (f.size.x <= static_cast<int>(kVoxelBrick) && f.size.y <= static_cast<int>(kVoxelBrick) &&
            f.size.z <= static_cast<int>(kVoxelBrick))
            break; // jedna cegielka - dalej nie ma sensu
        Grid c;
        c.size = (f.size + 1) / 2;
        c.cells.resize(static_cast<std::size_t>(c.size.x) * c.size.y * c.size.z);
        for (int z = 0; z < c.size.z; ++z)
            for (int y = 0; y < c.size.y; ++y)
                for (int x = 0; x < c.size.x; ++x) {
                    Accum& acc = c.cells[c.index({x, y, z})];
                    const Accum* ch[2][2][2] = {};
                    static const Accum kEmpty{};
                    for (int k = 0; k < 2; ++k)
                        for (int j = 0; j < 2; ++j)
                            for (int i = 0; i < 2; ++i) {
                                const glm::ivec3 v(x * 2 + i, y * 2 + j, z * 2 + k);
                                const Accum& src = f.inside(v) ? f.cells[f.index(v)] : kEmpty;
                                ch[k][j][i] = &src;
                                acc.area += src.area;
                                acc.normal += src.normal;
                                acc.ao += src.ao;
                                for (std::uint32_t s = 0; s < kSurfaceKinds; ++s) acc.surface[s] += src.surface[s];
                            }
                    glm::vec3 cover(0.0f);
                    for (int p = 0; p < 2; ++p)
                        for (int q = 0; q < 2; ++q) {
                            cover.x += 1.0f - (1.0f - ch[p][q][0]->cover.x) * (1.0f - ch[p][q][1]->cover.x);
                            cover.y += 1.0f - (1.0f - ch[p][0][q]->cover.y) * (1.0f - ch[p][1][q]->cover.y);
                            cover.z += 1.0f - (1.0f - ch[0][p][q]->cover.z) * (1.0f - ch[1][p][q]->cover.z);
                        }
                    acc.cover = cover * 0.25f;
                }
        grids.push_back(std::move(c));
    }

    // Cegielki: woksele z kryciem >= minOpacity; normalna = srednia powierzchni + gradient krycia (bryla).
    for (std::uint32_t l = 0; l < grids.size(); ++l) {
        const Grid& g = grids[l];
        VoxelLevel level;
        level.origin = glm::vec4(origin, voxel * static_cast<float>(1u << l));
        const glm::ivec3 bricks = (g.size + static_cast<int>(kVoxelBrick) - 1) / static_cast<int>(kVoxelBrick);
        level.dims = glm::uvec4(glm::uvec3(bricks), 0u);
        level.gridOffset = static_cast<std::uint32_t>(out.grid.size());
        level.brickOffset = static_cast<std::uint32_t>(out.bricks.size());
        out.grid.resize(out.grid.size() + static_cast<std::size_t>(bricks.x) * bricks.y * bricks.z, kVoxelEmpty);
        auto opacityAt = [&](glm::ivec3 v) { return g.inside(v) ? opacityOf(g.cells[g.index(v)]) : 0.0f; };
        glm::ivec3 occupiedLo(1 << 20), occupiedHi(-1);
        for (int bz = 0; bz < bricks.z; ++bz)
            for (int by = 0; by < bricks.y; ++by)
                for (int bx = 0; bx < bricks.x; ++bx) {
                    VoxelBrick brick;
                    std::vector<std::uint32_t> data;
                    for (std::uint32_t bit = 0; bit < 64; ++bit) {
                        const glm::ivec3 v(bx * 4 + static_cast<int>(bit & 3u), by * 4 + static_cast<int>((bit >> 2) & 3u),
                                           bz * 4 + static_cast<int>(bit >> 4));
                        if (!g.inside(v)) continue;
                        const Accum& acc = g.cells[g.index(v)];
                        const float opacity = opacityOf(acc);
                        if (opacity < options.minOpacity || acc.area <= 0.0f || keepHash(v, l) >= opacity) continue;
                        VoxelSample s;
                        s.opacity = opacity;
                        s.ao = acc.ao / acc.area;
                        // Rodzaj powierzchni: najwiekszy udzial, liscie/igly x1,5 (galaz w koronie zaslaniaja liscie).
                        std::uint32_t best = 0;
                        auto weight = [&](std::uint32_t k) { return acc.surface[k] * (k == 1 || k == 2 ? 1.5f : 1.0f); };
                        for (std::uint32_t k = 1; k < kSurfaceKinds; ++k)
                            if (weight(k) > weight(best)) best = k;
                        s.surface = kSlotSurface[best];
                        const glm::vec3 grad(opacityAt(v - glm::ivec3(1, 0, 0)) - opacityAt(v + glm::ivec3(1, 0, 0)),
                                             opacityAt(v - glm::ivec3(0, 1, 0)) - opacityAt(v + glm::ivec3(0, 1, 0)),
                                             opacityAt(v - glm::ivec3(0, 0, 1)) - opacityAt(v + glm::ivec3(0, 0, 1)));
                        // Gradient z wlasna wielkoscia (szum pokrycia na plaskiej scianie nie przechyla normalnej).
                        glm::vec3 n = acc.normal / acc.area + grad * 0.6f;
                        if (s.surface == 3 || s.surface == 4) {
                            // Liscie: przypadkowe normalne znosza sie - kierunek z elipsoidy korony (bryla).
                            const glm::vec3 p = glm::vec3(level.origin) + (glm::vec3(v) + 0.5f) * level.origin.w;
                            const glm::vec3 e = (p - crownCenter) / (crownRadius * crownRadius);
                            const float el = glm::length(e);
                            if (el > 1e-6f) n = n * 0.5f + e / el;
                        }
                        s.normal = glm::length(n) > 1e-4f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f);
                        occupiedLo = glm::min(occupiedLo, v);
                        occupiedHi = glm::max(occupiedHi, v);
                        if (bit < 32) brick.maskLo |= 1u << bit;
                        else brick.maskHi |= 1u << (bit - 32);
                        data.push_back(encodeVoxel(s));
                    }
                    if (data.empty()) continue;
                    brick.position = static_cast<std::uint32_t>(bx) | (static_cast<std::uint32_t>(by) << 10) |
                                     (static_cast<std::uint32_t>(bz) << 20);
                    brick.dataOffset = static_cast<std::uint32_t>(out.voxels.size());
                    out.voxels.insert(out.voxels.end(), data.begin(), data.end());
                    out.grid[level.gridOffset + static_cast<std::uint32_t>(bx + bricks.x * (by + bricks.y * bz))] =
                        static_cast<std::uint32_t>(out.bricks.size()) - level.brickOffset;
                    out.bricks.push_back(brick);
                }
        level.brickCount = static_cast<std::uint32_t>(out.bricks.size()) - level.brickOffset;
        if (occupiedHi.x < 0) occupiedLo = occupiedHi = glm::ivec3(0);
        else occupiedHi += 1;
        auto pack = [](glm::ivec3 v) {
            return static_cast<std::uint32_t>(v.x) | (static_cast<std::uint32_t>(v.y) << 10) | (static_cast<std::uint32_t>(v.z) << 20);
        };
        level.dims.w = pack(occupiedLo);
        level.occupiedEnd = pack(occupiedHi);
        out.levels.push_back(level);
    }
    return out;
}

std::optional<std::uint32_t> voxelAt(const VoxelMesh& mesh, std::uint32_t level, glm::ivec3 voxel) {
    if (level >= mesh.levels.size()) return std::nullopt;
    const VoxelLevel& l = mesh.levels[level];
    const glm::ivec3 b = voxel >> 2;
    if (glm::any(glm::lessThan(voxel, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(b, glm::ivec3(glm::uvec3(l.dims)))))
        return std::nullopt;
    const std::uint32_t cell = mesh.grid[l.gridOffset + static_cast<std::uint32_t>(b.x) +
                                         l.dims.x * (static_cast<std::uint32_t>(b.y) + l.dims.y * static_cast<std::uint32_t>(b.z))];
    if (cell == kVoxelEmpty) return std::nullopt;
    const VoxelBrick& brick = mesh.bricks[l.brickOffset + cell];
    const auto bit = static_cast<std::uint32_t>((voxel.x & 3) + 4 * (voxel.y & 3) + 16 * (voxel.z & 3));
    const std::uint64_t mask = std::uint64_t(brick.maskLo) | (std::uint64_t(brick.maskHi) << 32);
    if (((mask >> bit) & 1u) == 0) return std::nullopt;
    const std::uint64_t below = bit == 0 ? 0 : (mask & ((std::uint64_t(1) << bit) - 1));
    return mesh.voxels[brick.dataOffset + static_cast<std::uint32_t>(std::popcount(below))];
}

std::optional<VoxelHit> voxelRaycast(const VoxelMesh& mesh, std::uint32_t level, const glm::vec3& origin,
                                     const glm::vec3& dir) {
    if (level >= mesh.levels.size()) return std::nullopt;
    const VoxelLevel& l = mesh.levels[level];
    const float vs = l.origin.w;
    const glm::vec3 go = (origin - glm::vec3(l.origin)) / vs, gd = dir / vs;
    const glm::vec3 size = glm::vec3(glm::uvec3(l.dims)) * static_cast<float>(kVoxelBrick);
    auto unpack = [](std::uint32_t v) { return glm::vec3(v & 1023u, (v >> 10) & 1023u, v >> 20); };
    const glm::vec3 boxLo = unpack(l.dims.w), boxHi = unpack(l.occupiedEnd);
    // Wejscie / wyjscie z ciasnego pudelka obecnych wokseli poziomu.
    float t0 = 0.0f, t1 = std::numeric_limits<float>::max();
    for (int a = 0; a < 3; ++a) {
        if (std::abs(gd[a]) < 1e-12f) {
            if (go[a] < boxLo[a] || go[a] > boxHi[a]) return std::nullopt;
            continue;
        }
        float ta = (boxLo[a] - go[a]) / gd[a], tb = (boxHi[a] - go[a]) / gd[a];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
    }
    if (t1 <= t0) return std::nullopt;
    const float eps = 1e-4f / std::max(std::abs(gd.x), std::max(std::abs(gd.y), std::abs(gd.z)));
    float t = t0;
    for (int iter = 0; iter < 4096 && t < t1; ++iter) {
        const glm::vec3 p = go + gd * (t + eps);
        const glm::ivec3 v = glm::clamp(glm::ivec3(glm::floor(p)), glm::ivec3(0), glm::ivec3(size) - 1);
        const glm::ivec3 b = v >> 2;
        const std::uint32_t cell = mesh.grid[l.gridOffset + static_cast<std::uint32_t>(b.x) +
                                             l.dims.x * (static_cast<std::uint32_t>(b.y) + l.dims.y * static_cast<std::uint32_t>(b.z))];
        if (cell == kVoxelEmpty) { // cala pusta cegielka naraz
            const glm::vec3 bl = glm::vec3(b * 4);
            t = std::max(exitT(go, gd, bl, bl + 4.0f), t + eps);
            continue;
        }
        if (const auto bits = voxelAt(mesh, level, v)) {
            const VoxelSample s = decodeVoxel(*bits);
            VoxelHit hit{t, v};
            hit.normal = s.normal;
            hit.ao = s.ao;
            hit.surface = s.surface;
            return hit;
        }
        t = std::max(exitT(go, gd, glm::vec3(v), glm::vec3(v) + 1.0f), t + eps);
    }
    return std::nullopt;
}

} // namespace kaput::geometry
