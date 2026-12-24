#pragma once

#include "kaput/camera/FlyCamera.h"
#include "kaput/core/JobSystem.h"
#include "kaput/math/LightClusters.h"
#include "kaput/render/ClusterRenderer.h"
#include "kaput/render/EnvironmentRenderer.h"
#include "kaput/render/MeshRenderer.h"
#include "kaput/render/Renderer.h"
#include "kaput/render/TerrainRenderer.h"
#include "kaput/render/TreeRenderer.h"
#include "kaput/render/VirtualShadowMap.h"
#include "kaput/scene/Scene.h"
#include "kaput/world/FloatingOrigin.h"
#include "kaput/world/TerrainGenerator.h"
#include "kaput/world/WorldStreamer.h"

#include <chrono>
#include <memory>
#include <optional>

namespace kaput {

struct SceneRenderOptions {
    bool wireframe = false;
    entt::entity selected = entt::null; // obrys zaznaczenia (edytor)
};

struct SceneRenderStats {
    std::uint32_t lights = 0;        // swiatla w klatce (po odrzuceniu i limicie jakosci)
    std::uint32_t lightsDropped = 0; // wpisy klastrow pominiete przez limit
    TerrainRenderStats terrain;
    TreeRenderStats trees;
    ClusterRenderStats clusters;
    MeshRenderStats meshes;
    VirtualShadowStats shadows; // strony wirtualnej mapy cieni (1.12)
    world::StreamingStats streaming;
};

// Wysokopoziomowy renderer swiata: laczy teren (streaming chunkow), Party sceny,
// oswietlenie i floating origin. Uzywany przez edytor i przez gry.
//
//   update()  - raz na klatke przed renderowaniem (origin, streaming, zmiany ustawien terenu)
//   render()  - w trakcie klatki (miedzy Renderer::beginFrame i endFrame)
class SceneRenderer {
public:
    SceneRenderer(Renderer& renderer, JobSystem& jobs);
    ~SceneRenderer();

    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    void update(const scene::Scene& scene, const world::WorldPos& cameraPosition);
    void render(const FrameContext& frame, scene::Scene& scene, const FlyCamera& camera,
                const SceneRenderOptions& options = {});

    // Macierz projekcja*widok w przestrzeni renderowania (do pickingu i gizmo).
    [[nodiscard]] glm::mat4 viewProj(const FlyCamera& camera, float aspect) const;
    [[nodiscard]] glm::mat4 view(const FlyCamera& camera) const { return camera.view(m_origin.origin()); }

    [[nodiscard]] const world::FloatingOrigin& origin() const { return m_origin; }
    // Wysokosc terenu w danym punkcie (brak, gdy teren wylaczony).
    [[nodiscard]] std::optional<double> terrainHeight(double x, double z) const;
    [[nodiscard]] const SceneRenderStats& stats() const { return m_stats; }
    [[nodiscard]] MeshRenderer& meshes() { return *m_meshRenderer; }
    // Wirtualna geometria (ROADMAP 1.7): zasoby i instancje klastrowe (na razie zawartosc testowa; 1.8 - Party).
    [[nodiscard]] ClusterRenderer& clusters() { return *m_clusterRenderer; }
    [[nodiscard]] TextureCache& textures() { return *m_textures; }
    // Folder, wzgledem ktorego szukamy tekstur materialow (zwykle folder pliku sceny).
    void setAssetRoot(const std::filesystem::path& root) { m_textures->setAssetRoot(root); }

private:
    void addChunkShadowDirty(world::ChunkCoord coord); // cienie chunka i lasu na nim do przerysowania
    [[nodiscard]] std::uint64_t shadowCasterKey(const scene::TerrainSettings& terrain) const;
    void rebuildTerrain(const scene::TerrainSettings& settings);
    // 1.9b: siatki drzew geometrycznych (JobSystem) -> zasoby ClusterRenderer + generator instancji lasu.
    // Zwraca, czy las klastrowy jest gotowy.
    bool updateClusterForest(bool wanted);
    struct ForestMeshes;
    void gatherLights(scene::Scene& scene, const FlyCamera& camera, const Frustum& frustum, FrameUniforms& uniforms);

    Renderer& m_renderer;
    JobSystem& m_jobs;
    world::FloatingOrigin m_origin;

    std::shared_ptr<world::TerrainGenerator> m_terrain;
    std::unique_ptr<world::WorldStreamer> m_streamer;
    std::unique_ptr<TextureCache> m_textures;
    std::unique_ptr<TerrainRenderer> m_terrainRenderer;
    std::unique_ptr<TreeRenderer> m_treeRenderer;
    std::unique_ptr<ClusterRenderer> m_clusterRenderer;
    std::unique_ptr<MeshRenderer> m_meshRenderer;
    std::unique_ptr<EnvironmentRenderer> m_environment;
    std::unique_ptr<VirtualShadowMap> m_virtualShadows; // brak, gdy GPU nie ma shaderClipDistance (kaskady)
    std::uint64_t m_terrainVersion = 0;
    std::optional<scene::TerrainSettings> m_appliedTerrain;
    std::shared_ptr<ForestMeshes> m_forestMeshes; // budowane w watkach (zostaja do zarejestrowania)
    bool m_forestRegistered = false;
    bool m_forestGenerator = false;

    SceneRenderStats m_stats;
    std::vector<GpuLight> m_lights;
    std::vector<glm::vec4> m_lightSpheres;
    std::vector<glm::vec4> m_grassBenders; // AABB Partow przygniatajacych trawe (pary min/max)
    LightClusterGrid m_clusters;
    std::chrono::steady_clock::time_point m_startTime = std::chrono::steady_clock::now();
    double m_lastTime = 0.0;
    glm::dvec2 m_cloudWind{0.0}; // przesuniecie chmur przez wiatr (m)
    // TAA: kamera poprzedniej klatki (bez jittera) i jej floating origin.
    glm::mat4 m_prevViewProj{1.0f};
    glm::dvec3 m_prevOrigin{0.0};
    bool m_hasPrevFrame = false;
    std::uint64_t m_frameCounter = 0;
};

} // namespace kaput
