#include "kaput/geometry/ClusterMesh.h"

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cstring>
#include <fstream>
#include <iterator>
#include <meshoptimizer.h>

#define CLUSTERLOD_IMPLEMENTATION
#include <clusterlod.h>

namespace kaput::geometry {

namespace {

glm::vec4 sphereOf(const clodBounds& b) { return {b.center[0], b.center[1], b.center[2], b.radius}; }
float errorOf(const clodBounds& b) { return b.error >= FLT_MAX ? kClusterTerminalError : b.error; }

} // namespace

ClusterMesh buildClusterMesh(const MeshData& mesh, const ClusterBuildOptions& options) {
    ClusterMesh out;
    out.vertices = mesh.vertices;
    out.sourceTriangles = static_cast<std::uint32_t>(mesh.indices.size() / 3);
    if (mesh.vertices.empty() || mesh.indices.size() < 3) return out;

    clodConfig config = clodDefaultConfig(std::clamp<std::size_t>(options.maxTriangles, 4, kClusterMaxTriangles));
    config.optimize_bounds = true; // sfery klastrow z ich geometrii (odrzucanie)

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
