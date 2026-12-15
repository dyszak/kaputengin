#include "kaput/render/ClusterTestForest.h"

#include "kaput/core/Log.h"
#include "kaput/geometry/TreeGeometry.h"
#include "kaput/geometry/VoxelMesh.h"
#include "kaput/render/SceneRenderer.h"

#include <chrono>
#include <future>
#include <random>

namespace kaput {

static_assert(ClusterTestForest::kKinds == geometry::kTreeTypeCount * geometry::kTreeTypeVariants);

void ClusterTestForest::buildMeshes(SceneRenderer& scene) {
    if (m_meshes) return;
    const auto start = std::chrono::steady_clock::now();
    ClusterRenderer& clusters = scene.clusters();
    // Drzewa geometryczne (1.9): generowanie i hierarchia klastrow w watkach (czyste CPU), zasoby GPU w glownym.
    using Built = std::pair<geometry::ClusterMesh, geometry::VoxelMesh>;
    std::vector<std::future<Built>> jobs;
    for (int kind = 0; kind < kKinds; ++kind)
        jobs.push_back(std::async(std::launch::async, [kind] {
            Built b;
            b.first = geometry::buildTreeClusterMesh(static_cast<geometry::TreeType>(kind / geometry::kTreeTypeVariants),
                                                     kind % geometry::kTreeTypeVariants);
            b.second = geometry::buildVoxelMesh(b.first); // 1.10: woksele dla daleka
            return b;
        }));
    std::size_t triangles = 0, clusterCount = 0;
    for (int kind = 0; kind < kKinds; ++kind) {
        auto [cm, voxels] = jobs[static_cast<std::size_t>(kind)].get();
        triangles += cm.sourceTriangles;
        clusterCount += cm.clusters.size();
        // Liscie dwustronne, grubsze w cieniach; daleko woksele.
        const std::uint32_t id = clusters.addMesh(std::move(cm), false, true, std::move(voxels));
        if (kind == 0) m_firstMesh = id;
    }
    m_meshes = true;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    log::info("Cluster trees: {} species x {} variants, {} triangles, {} clusters (all levels), built in {:.0f} ms",
              geometry::kTreeTypeCount, geometry::kTreeTypeVariants, triangles, clusterCount, ms);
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
        const auto kind = static_cast<std::uint32_t>(i % kKinds);
        inst.mesh = m_firstMesh + kind;
        inst.rotation = glm::angleAxis(u01(rng) * 6.2831853f, glm::vec3(0.0f, 1.0f, 0.0f));
        inst.scale = glm::vec3(0.85f + 0.3f * u01(rng));
        inst.wind = true;
        inst.params = glm::vec3(static_cast<float>(geometry::kTreeTypeShaderBase) +
                                    static_cast<float>(kind / geometry::kTreeTypeVariants),
                                u01(rng), u01(rng) * 13.0f);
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
