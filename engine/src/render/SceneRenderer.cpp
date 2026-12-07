#include "kaput/render/SceneRenderer.h"

#include "kaput/core/Log.h"

namespace kaput {

SceneRenderer::SceneRenderer(Renderer& renderer, JobSystem& jobs)
    : m_renderer(renderer), m_jobs(jobs),
      m_terrainRenderer(std::make_unique<TerrainRenderer>(renderer)),
      m_meshRenderer(std::make_unique<MeshRenderer>(renderer, jobs)) {}

SceneRenderer::~SceneRenderer() {
    m_streamer.reset(); // najpierw czekamy na zadania w tle
    m_terrainRenderer.reset();
    m_meshRenderer.reset();
}

void SceneRenderer::rebuildTerrain(const scene::TerrainSettings& settings) {
    m_streamer.reset();
    m_terrainRenderer->clear();
    m_terrain.reset();
    m_appliedTerrain = settings;
    if (!settings.enabled) return;

    world::TerrainSettings terrainSettings;
    terrainSettings.seed = settings.seed;
    m_terrain = std::make_shared<world::TerrainGenerator>(terrainSettings);

    world::StreamingSettings streaming;
    streaming.viewDistance = std::max(2, settings.viewDistance);
    m_streamer = std::make_unique<world::WorldStreamer>(m_terrain, m_jobs, streaming);
    m_streamer->setCallbacks(
        [this](world::ChunkMeshData&& mesh) { m_terrainRenderer->onChunkReady(std::move(mesh)); },
        [this](world::ChunkCoord coord) { m_terrainRenderer->onChunkUnloaded(coord); });
    log::info("Terrain: seed {}, view distance {} chunks", settings.seed, streaming.viewDistance);
}

void SceneRenderer::update(const scene::Scene& scene, const world::WorldPos& cameraPosition) {
    const auto& t = scene.settings().terrain;
    if (!m_appliedTerrain || m_appliedTerrain->enabled != t.enabled || m_appliedTerrain->seed != t.seed ||
        m_appliedTerrain->viewDistance != t.viewDistance) {
        rebuildTerrain(t);
    }

    m_origin.update(cameraPosition);
    if (m_streamer) {
        m_streamer->update(cameraPosition);
        m_stats.streaming = m_streamer->stats();
    } else {
        m_stats.streaming = {};
    }
}

std::optional<double> SceneRenderer::terrainHeight(double x, double z) const {
    if (!m_terrain) return std::nullopt;
    return m_terrain->heightAt(x, z);
}

glm::mat4 SceneRenderer::viewProj(const FlyCamera& camera, float aspect) const {
    return camera.projection(aspect) * camera.view(m_origin.origin());
}

void SceneRenderer::render(const FrameContext& frame, scene::Scene& scene, const FlyCamera& camera,
                           const SceneRenderOptions& options) {
    const auto& lighting = scene.settings().lighting;
    const float aspect = static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height);

    FrameUniforms uniforms;
    uniforms.viewProj = viewProj(camera, aspect);
    uniforms.cameraPos = glm::vec4(m_origin.toLocal(camera.position), 1.0f);
    uniforms.sunDirection = glm::vec4(glm::normalize(lighting.sunDirection), lighting.ambient);
    uniforms.skyFog = glm::vec4(lighting.skyColor, lighting.fogDensity);
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_startTime).count();
    uniforms.time = glm::vec4(static_cast<float>(now), static_cast<float>(now - m_lastTime), 0.0f, 0.0f);
    m_lastTime = now;
    uniforms.origin = glm::vec4(glm::vec3(m_origin.origin()), 0.0f);
    m_renderer.setFrameUniforms(uniforms);
    m_renderer.setClearColor(lighting.skyColor); // dziala od nastepnej klatki

    const Frustum frustum = Frustum::fromMatrix(uniforms.viewProj);
    m_terrainRenderer->render(frame, frustum, m_origin.origin(), options.wireframe);
    m_meshRenderer->render(frame, scene, frustum, m_origin.origin(), options.selected, options.wireframe);

    m_stats.terrain = m_terrainRenderer->stats();
    m_stats.meshes = m_meshRenderer->stats();
}

} // namespace kaput
