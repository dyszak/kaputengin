#include "kaput/render/ClusterTestForest.h"

#include "kaput/core/Log.h"
#include "kaput/geometry/TreeGenerator.h"
#include "kaput/render/SceneRenderer.h"

#include <chrono>
#include <random>

namespace kaput {

void ClusterTestForest::buildMeshes(SceneRenderer& scene) {
    if (m_meshes) return;
    const auto start = std::chrono::steady_clock::now();
    ClusterRenderer& clusters = scene.clusters();
    std::size_t triangles = 0, clusterCount = 0;
    for (int kind = 0; kind < geometry::kTreeKinds; ++kind) {
        const geometry::TreeMesh tree = geometry::generateTree(kind, 0);
        geometry::MeshData mesh;
        std::vector<glm::vec4> wind;
        mesh.vertices.reserve(tree.vertices.size());
        wind.reserve(tree.vertices.size());
        for (const geometry::TreeVertex& v : tree.vertices) {
            mesh.vertices.push_back({v.position, v.normal, v.uv});
            wind.push_back(v.wind);
        }
        mesh.indices = tree.indices;
        geometry::ClusterMesh cm = geometry::buildClusterMesh(mesh);
        cm.extra = std::move(wind);
        triangles += cm.sourceTriangles;
        clusterCount += cm.clusters.size();
        const std::uint32_t id = clusters.addMesh(std::move(cm), false); // karty lisci dwustronne
        if (kind == 0) m_firstMesh = id;
    }
    m_meshes = true;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    log::info("Cluster trees: {} kinds, {} triangles, {} clusters (all levels), built in {:.0f} ms",
              geometry::kTreeKinds, triangles, clusterCount, ms);
}

void ClusterTestForest::plant(SceneRenderer& scene, const world::WorldPos& center, int count, double radius,
                              std::uint32_t seed) {
    buildMeshes(scene);
    std::mt19937 rng(seed + 7919u * m_plantings++);
    std::uniform_real_distribution<double> u(-1.0, 1.0);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    for (int i = 0; i < count; ++i) {
        ClusterInstance inst;
        double x, z;
        do {
            x = u(rng);
            z = u(rng);
        } while (x * x + z * z > 1.0);
        inst.position = {center.x + x * radius, 0.0, center.z + z * radius};
        const auto kind = static_cast<std::uint32_t>(i % geometry::kTreeKinds);
        inst.mesh = m_firstMesh + kind;
        inst.rotation = glm::angleAxis(u01(rng) * 6.2831853f, glm::vec3(0.0f, 1.0f, 0.0f));
        inst.scale = glm::vec3(0.8f + 0.4f * u01(rng));
        inst.params = glm::vec3(static_cast<float>(kind / geometry::kTreeVariants), u01(rng), u01(rng) * 13.0f);
        m_pending.push_back(inst);
    }
}

void ClusterTestForest::clear(SceneRenderer& scene) {
    m_pending.clear();
    m_placed.clear();
    for (const ClusterRenderer::InstanceId id : m_ids) scene.clusters().destroyInstance(id);
    m_ids.clear();
}

void ClusterTestForest::update(SceneRenderer& scene) {
    if (m_pending.empty()) return;
    buildMeshes(scene);
    std::vector<ClusterInstance> waiting;
    for (ClusterInstance& inst : m_pending) {
        if (auto h = scene.terrainHeight(inst.position.x, inst.position.z)) {
            if (*h < 1.5) continue; // morze na poziomie 0 i plaze
            inst.position.y = *h - 0.2;
            m_placed.push_back(inst);
            m_ids.push_back(scene.clusters().createInstance(inst));
        } else {
            waiting.push_back(inst);
        }
    }
    m_pending.swap(waiting);
}

void ClusterTestForest::onRendererRecreated() {
    m_meshes = false;
    m_pending.insert(m_pending.end(), m_placed.begin(), m_placed.end());
    m_placed.clear();
    m_ids.clear(); // nowy ClusterRenderer nie ma slotow
}

} // namespace kaput
