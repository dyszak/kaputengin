#pragma once

#include "kaput/render/ClusterRenderer.h"
#include "kaput/world/WorldTypes.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace kaput {

class SceneRenderer;

// Las testowy wirtualnej geometrii (edytor: Widok > Wirtualna geometria, openworld --cluster-trees): drzewa
// geometryczne (TreeGeometry: 8 gatunkow x 4 odmiany, wiatr jako dane wierzcholka) jako zasoby klastrowe + losowe
// instancje w kole.
// Drzewa czekaja, az teren pod nimi sie wczyta (update); morze i plaze sa pomijane. Do czasu Partow
// w klastrach (1.8) to jedyna zawartosc ClusterRenderer.
class ClusterTestForest {
public:
    static constexpr int kKinds = 32; // geometry::kTreeTypeCount * kTreeTypeVariants

    // Buduje siatki (przy pierwszym uzyciu, w watkach, ~1 s) i doklada count drzew w kole o promieniu radius.
    void plant(SceneRenderer& scene, const world::WorldPos& center, int count, double radius, std::uint32_t seed = 1234);
    void clear(SceneRenderer& scene);
    void update(SceneRenderer& scene);
    // Po odtworzeniu SceneRenderer (utrata urzadzenia): zasoby GPU trzeba zbudowac od nowa, drzewa wracaja do
    // kolejki i staja przy nastepnym update.
    void onRendererRecreated();

    [[nodiscard]] std::size_t planted() const { return m_placed.size(); }
    [[nodiscard]] std::size_t pending() const { return m_pending.size(); }
    [[nodiscard]] bool empty() const { return m_placed.empty() && m_pending.empty(); }

private:
    void buildMeshes(SceneRenderer& scene);

    bool m_meshes = false;
    std::uint32_t m_firstMesh = 0; // ClusterRenderer::addMesh pierwszego gatunku (wczesniej sa np. prymitywy Partow)
    std::uint32_t m_plantings = 0;
    std::vector<ClusterInstance> m_pending, m_placed;
    std::vector<ClusterRenderer::InstanceId> m_ids; // sloty postawionych drzew
};

} // namespace kaput
