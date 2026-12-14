#include "kaput/geometry/ClusterMesh.h"

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <meshoptimizer.h>

#define CLUSTERLOD_IMPLEMENTATION
#include <clusterlod.h>

namespace kaput::geometry {

namespace {

glm::vec4 sphereOf(const clodBounds& b) { return {b.center[0], b.center[1], b.center[2], b.radius}; }

// Upraszczanie elementow rozlacznych (ClusterBuildOptions::foliage) przez hak custom_simplify w clusterlod.h
// (kopia z cmake/PatchClusterLod.cmake).
constexpr int kFoliageMaxLevels = 10;
constexpr float kSqrt2 = 1.41421356f;

struct FoliageLod {
    struct Element {
        std::uint32_t vertexOffset = 0; // w originals
        std::uint32_t vertexCount = 0;
        std::uint32_t copies = 0;       // pierwszy wierzcholek kopii (poziom 1), kolejne poziomy co vertexCount
        std::uint32_t rank = 0;         // najwyzszy poziom, na ktorym element jeszcze jest
        float size = 0.0f;              // promien elementu (oryginal)
    };
    std::vector<std::int32_t> element; // per wierzcholek (z kopiami): element albo -1
    std::vector<std::uint8_t> level;   // per wierzcholek: poziom kopii (0 = oryginal)
    std::vector<std::uint32_t> local;  // per wierzcholek: indeks w elemencie
    std::vector<std::uint32_t> originals;
    std::vector<Element> elements;
    float errorScale = 0.5f;

    // Dzieli trojkaty grupy: zwykle -> regular, elementy -> co drugi o poziom wyzej (custom).
    static std::size_t simplify(void* context, int /*depth*/, const unsigned int* indices, std::size_t count,
                                unsigned int* custom, unsigned int* regular, std::size_t* regularCount, float* error) {
        const auto& f = *static_cast<const FoliageLod*>(context);
        std::size_t c = 0, r = 0;
        float e = 0.0f;
        for (std::size_t i = 0; i + 2 < count; i += 3) {
            const unsigned int a = indices[i];
            const std::int32_t el = a < f.element.size() ? f.element[a] : -1;
            if (el < 0) {
                regular[r++] = a;
                regular[r++] = indices[i + 1];
                regular[r++] = indices[i + 2];
                continue;
            }
            const Element& elem = f.elements[static_cast<std::size_t>(el)];
            const std::uint32_t next = f.level[a] + 1u;
            e = std::max(e, elem.size * std::pow(kSqrt2, static_cast<float>(next)) * f.errorScale);
            if (elem.rank < next) continue; // element znika na tym poziomie (pozostale rosna)
            for (int k = 0; k < 3; ++k)
                custom[c++] = elem.copies + (next - 1u) * elem.vertexCount + f.local[indices[i + static_cast<std::size_t>(k)]];
        }
        *regularCount = r;
        *error = e;
        return c;
    }
};

// Elementy z flag, rangi z haszu (P(rank >= k) = 2^-k), kopie powiekszone na kolejne poziomy dopisane do vertices
// (i extra).
FoliageLod buildFoliage(std::vector<Vertex>& vertices, std::vector<glm::vec4>& extra, const std::vector<std::uint32_t>& indices,
                        std::span<const std::uint8_t> flags) {
    FoliageLod f;
    const std::size_t n = vertices.size();
    std::vector<std::uint32_t> parent(n);
    for (std::uint32_t i = 0; i < n; ++i) parent[i] = i;
    auto find = [&](std::uint32_t x) {
        while (parent[x] != x) x = parent[x] = parent[parent[x]];
        return x;
    };
    std::vector<std::uint8_t> regularUse(n, 0);
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t t[3] = {indices[i], indices[i + 1], indices[i + 2]};
        const bool leaf = flags[t[0]] && flags[t[1]] && flags[t[2]];
        if (!leaf) {
            for (std::uint32_t v : t) regularUse[v] = 1;
            continue;
        }
        parent[find(t[1])] = find(t[0]);
        parent[find(t[2])] = find(t[0]);
    }
    // Skladowe uzywane tez przez zwykle trojkaty zostaja zwykla geometria.
    std::vector<std::uint8_t> rootRegular(n, 0);
    for (std::uint32_t v = 0; v < n; ++v)
        if (regularUse[v] || !flags[v]) rootRegular[find(v)] = 1;
    std::vector<std::int32_t> rootElement(n, -1);
    std::vector<std::vector<std::uint32_t>> members;
    for (std::uint32_t v = 0; v < n; ++v) {
        const std::uint32_t root = find(v);
        if (rootRegular[root]) continue;
        if (rootElement[root] < 0) {
            rootElement[root] = static_cast<std::int32_t>(members.size());
            members.emplace_back();
        }
        members[static_cast<std::size_t>(rootElement[root])].push_back(v);
    }
    f.element.assign(n, -1);
    f.level.assign(n, 0);
    f.local.assign(n, 0);
    f.elements.resize(members.size());
    for (std::size_t e = 0; e < members.size(); ++e) {
        FoliageLod::Element& el = f.elements[e];
        el.vertexOffset = static_cast<std::uint32_t>(f.originals.size());
        el.vertexCount = static_cast<std::uint32_t>(members[e].size());
        glm::vec3 center(0.0f);
        for (std::uint32_t i = 0; i < el.vertexCount; ++i) {
            const std::uint32_t v = members[e][i];
            f.element[v] = static_cast<std::int32_t>(e);
            f.local[v] = i;
            f.originals.push_back(v);
            center += vertices[v].position;
        }
        center /= static_cast<float>(el.vertexCount);
        for (std::uint32_t v : members[e]) el.size = std::max(el.size, glm::length(vertices[v].position - center));
        std::uint32_t h = static_cast<std::uint32_t>(e) * 0x9E3779B9u + 0x7F4A7C15u;
        h ^= h >> 16;
        h *= 0x7feb352du;
        h ^= h >> 15;
        h *= 0x846ca68bu;
        h ^= h >> 16;
        while ((h & 1u) && el.rank < kFoliageMaxLevels) {
            ++el.rank;
            h >>= 1;
        }
        el.copies = static_cast<std::uint32_t>(vertices.size());
        for (std::uint32_t k = 1; k <= el.rank; ++k) {
            const float scale = std::pow(kSqrt2, static_cast<float>(k));
            for (std::uint32_t i = 0; i < el.vertexCount; ++i) {
                const std::uint32_t v = members[e][i];
                Vertex copy = vertices[v];
                copy.position = center + (copy.position - center) * scale;
                vertices.push_back(copy);
                if (!extra.empty()) extra.push_back(extra[v]);
                f.element.push_back(static_cast<std::int32_t>(e));
                f.level.push_back(static_cast<std::uint8_t>(k));
                f.local.push_back(i);
            }
        }
    }
    return f;
}
float errorOf(const clodBounds& b) { return b.error >= FLT_MAX ? kClusterTerminalError : b.error; }

} // namespace

ClusterMesh buildClusterMesh(const MeshData& mesh, const ClusterBuildOptions& options) {
    ClusterMesh out;
    out.vertices = mesh.vertices;
    if (options.extra.size() == mesh.vertices.size()) out.extra.assign(options.extra.begin(), options.extra.end());
    out.sourceTriangles = static_cast<std::uint32_t>(mesh.indices.size() / 3);
    if (mesh.vertices.empty() || mesh.indices.size() < 3) return out;

    clodConfig config = clodDefaultConfig(std::clamp<std::size_t>(options.maxTriangles, 4, kClusterMaxTriangles));
    config.optimize_bounds = true; // sfery klastrow z ich geometrii (odrzucanie)
    FoliageLod foliage;
    if (options.foliage.size() == mesh.vertices.size()) {
        foliage = buildFoliage(out.vertices, out.extra, mesh.indices, options.foliage);
        foliage.errorScale = options.foliageErrorScale;
        if (!foliage.elements.empty()) {
            config.custom_context = &foliage;
            config.custom_simplify = &FoliageLod::simplify;
        }
    }

    // Upraszczanie z uwzglednieniem normalnych; szwy UV chronione (atrybuty 3-4 = uv w Vertex).
    static constexpr float kAttributeWeights[3] = {0.5f, 0.5f, 0.5f};
    clodMesh input{};
    input.indices = mesh.indices.data();
    input.index_count = mesh.indices.size();
    input.vertex_count = out.vertices.size();
    input.vertex_positions = &out.vertices[0].position.x;
    input.vertex_positions_stride = sizeof(Vertex);
    input.vertex_attributes = &out.vertices[0].normal.x;
    input.vertex_attributes_stride = sizeof(Vertex);
    input.attribute_weights = kAttributeWeights;
    input.attribute_count = 3;
    input.attribute_protect_mask = (1u << 3) | (1u << 4);

    std::vector<clodGroup> groups;
    std::vector<unsigned int> localVertices(kClusterMaxVertices);
    std::vector<unsigned char> localTriangles(kClusterMaxTriangles * 3);
    clodBuild(config, input, [&](clodGroup group, const clodCluster* clusters, std::size_t count) -> int {
        const auto groupIndex = static_cast<std::uint32_t>(out.groups.size());
        ClusterGroup g;
        g.sphere = sphereOf(group.simplified);
        g.error = errorOf(group.simplified);
        g.clusterOffset = static_cast<std::uint32_t>(out.clusters.size());
        g.clusterCount = static_cast<std::uint32_t>(count);
        g.depth = group.depth;
        out.groups.push_back(g);
        groups.push_back(group);
        for (std::size_t i = 0; i < count; ++i) {
            const clodCluster& c = clusters[i];
            const std::size_t triangles = c.index_count / 3;
            assert(c.vertex_count <= kClusterMaxVertices && triangles <= kClusterMaxTriangles);
            const std::size_t unique = clodLocalIndices(localVertices.data(), localTriangles.data(), c.indices, c.index_count);

            MeshCluster mc;
            mc.bounds = sphereOf(c.bounds);
            if (c.refined < 0) {
                mc.lodSphere = mc.bounds;
                mc.lodError = 0.0f;
            } else {
                mc.lodSphere = out.groups[static_cast<std::size_t>(c.refined)].sphere;
                mc.lodError = out.groups[static_cast<std::size_t>(c.refined)].error;
            }
            mc.parentSphere = g.sphere;
            mc.parentError = g.error;
            mc.vertexOffset = static_cast<std::uint32_t>(out.clusterVertices.size());
            mc.triangleOffset = static_cast<std::uint32_t>(out.clusterTriangles.size());
            mc.vertexCount = static_cast<std::uint32_t>(unique);
            mc.triangleCount = static_cast<std::uint32_t>(triangles);
            mc.group = groupIndex;
            mc.refined = c.refined;
            const meshopt_Bounds b = meshopt_computeClusterBounds(c.indices, c.index_count, input.vertex_positions,
                                                                  input.vertex_count, input.vertex_positions_stride);
            mc.cone = {b.cone_axis[0], b.cone_axis[1], b.cone_axis[2], b.cone_cutoff};
            out.clusterVertices.insert(out.clusterVertices.end(), localVertices.begin(),
                                       localVertices.begin() + static_cast<std::ptrdiff_t>(unique));
            out.clusterTriangles.insert(out.clusterTriangles.end(), localTriangles.begin(),
                                        localTriangles.begin() + static_cast<std::ptrdiff_t>(c.index_count));
            out.clusters.push_back(mc);
        }
        return static_cast<int>(groupIndex);
    });

    int maxDepth = 0;
    for (const ClusterGroup& g : out.groups) maxDepth = std::max(maxDepth, g.depth);
    out.levelCount = out.groups.empty() ? 0u : static_cast<std::uint32_t>(maxDepth + 1);

    // BVH grup (jedno drzewo na poziom).
    if (!groups.empty()) {
        const std::size_t width = std::max<std::uint32_t>(options.nodeWidth, 2);
        std::vector<clodNode> nodes(clodBuildHierarchyBound(groups.size(), width, out.levelCount));
        nodes.resize(clodBuildHierarchy(nodes.data(), groups.data(), groups.size(), width, out.levelCount));
        out.nodes.reserve(nodes.size());
        for (const clodNode& n : nodes)
            out.nodes.push_back(ClusterNode{.sphere = sphereOf(n.bounds),
                                            .error = errorOf(n.bounds),
                                            .group = n.group,
                                            .childOffset = n.child_offset,
                                            .childCount = n.child_count});
    }

    // Sfera calej siatki (z klastrow poziomu 0).
    glm::vec3 lo(FLT_MAX), hi(-FLT_MAX);
    for (const Vertex& v : out.vertices) {
        lo = glm::min(lo, v.position);
        hi = glm::max(hi, v.position);
    }
    const glm::vec3 center = (lo + hi) * 0.5f;
    float radius = 0.0f;
    for (const Vertex& v : out.vertices) radius = std::max(radius, glm::length(v.position - center));
    out.bounds = glm::vec4(center, radius);
    return out;
}

std::vector<std::uint32_t> selectClusters(const ClusterMesh& mesh, const ClusterView& view) {
    std::vector<std::uint32_t> result;
    if (mesh.nodes.empty()) return result;
    auto error = [&](const glm::vec4& sphere, float e) {
        return clusterProjectedError(sphere, e, view.camera, view.proj, view.znear);
    };
    std::vector<std::uint32_t> stack;
    for (std::uint32_t root = 0; root < mesh.levelCount && root < mesh.nodes.size(); ++root) stack.push_back(root);
    while (!stack.empty()) {
        const ClusterNode& node = mesh.nodes[stack.back()];
        stack.pop_back();
        if (error(node.sphere, node.error) <= view.threshold) continue; // poddrzewo za szczegolowe
        if (node.group < 0) {
            for (std::uint32_t i = 0; i < node.childCount; ++i) stack.push_back(node.childOffset + i);
            continue;
        }
        const ClusterGroup& group = mesh.groups[static_cast<std::size_t>(node.group)];
        if (error(group.sphere, group.error) <= view.threshold) continue;
        for (std::uint32_t i = 0; i < group.clusterCount; ++i) {
            const std::uint32_t c = group.clusterOffset + i;
            const MeshCluster& cluster = mesh.clusters[c];
            if (cluster.refined < 0 || error(cluster.lodSphere, cluster.lodError) <= view.threshold) result.push_back(c);
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::uint32_t clusterTriangleCount(const ClusterMesh& mesh, std::span<const std::uint32_t> clusters) {
    std::uint32_t n = 0;
    for (std::uint32_t c : clusters) n += mesh.clusters[c].triangleCount;
    return n;
}

namespace {

constexpr std::uint32_t kMagic = 0x4D4C434Bu; // "KCLM"
constexpr std::uint32_t kVersion = 2;

template <typename T>
void writeArray(std::vector<std::uint8_t>& out, const std::vector<T>& v) {
    const auto n = static_cast<std::uint64_t>(v.size());
    const auto* p = reinterpret_cast<const std::uint8_t*>(&n);
    out.insert(out.end(), p, p + sizeof n);
    const auto* d = reinterpret_cast<const std::uint8_t*>(v.data());
    out.insert(out.end(), d, d + v.size() * sizeof(T));
}

template <typename T>
void writeValue(std::vector<std::uint8_t>& out, const T& value) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), p, p + sizeof(T));
}

struct Reader {
    std::span<const std::uint8_t> data;
    std::size_t pos = 0;

    template <typename T>
    bool value(T& v) {
        if (pos + sizeof(T) > data.size()) return false;
        std::memcpy(&v, data.data() + pos, sizeof(T));
        pos += sizeof(T);
        return true;
    }
    template <typename T>
    bool array(std::vector<T>& v) {
        std::uint64_t n = 0;
        if (!value(n) || n > (data.size() - pos) / sizeof(T)) return false;
        v.resize(static_cast<std::size_t>(n));
        std::memcpy(v.data(), data.data() + pos, static_cast<std::size_t>(n) * sizeof(T));
        pos += static_cast<std::size_t>(n) * sizeof(T);
        return true;
    }
};

} // namespace

std::vector<std::uint8_t> serializeClusterMesh(const ClusterMesh& mesh) {
    std::vector<std::uint8_t> out;
    writeValue(out, kMagic);
    writeValue(out, kVersion);
    writeValue(out, mesh.levelCount);
    writeValue(out, mesh.sourceTriangles);
    writeValue(out, mesh.bounds);
    writeArray(out, mesh.vertices);
    writeArray(out, mesh.extra);
    writeArray(out, mesh.clusterVertices);
    writeArray(out, mesh.clusterTriangles);
    writeArray(out, mesh.clusters);
    writeArray(out, mesh.groups);
    writeArray(out, mesh.nodes);
    return out;
}

bool deserializeClusterMesh(std::span<const std::uint8_t> data, ClusterMesh& out) {
    Reader r{data};
    std::uint32_t magic = 0, version = 0;
    ClusterMesh m;
    if (!r.value(magic) || magic != kMagic || !r.value(version) || version != kVersion) return false;
    if (!r.value(m.levelCount) || !r.value(m.sourceTriangles) || !r.value(m.bounds)) return false;
    if (!r.array(m.vertices) || !r.array(m.extra) || !r.array(m.clusterVertices) || !r.array(m.clusterTriangles) || !r.array(m.clusters) ||
        !r.array(m.groups) || !r.array(m.nodes))
        return false;
    if (r.pos != data.size()) return false;
    out = std::move(m);
    return true;
}

bool saveClusterMesh(const ClusterMesh& mesh, const std::string& path) {
    const std::vector<std::uint8_t> bytes = serializeClusterMesh(mesh);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
}

bool loadClusterMesh(const std::string& path, ClusterMesh& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return deserializeClusterMesh(bytes, out);
}

} // namespace kaput::geometry
