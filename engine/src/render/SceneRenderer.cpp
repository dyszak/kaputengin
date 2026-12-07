#include "kaput/render/SceneRenderer.h"

#include "kaput/core/Log.h"
#include "kaput/math/ShadowCascades.h"

#include <glm/gtc/matrix_transform.hpp>

namespace kaput {

SceneRenderer::SceneRenderer(Renderer& renderer, JobSystem& jobs)
    : m_renderer(renderer), m_jobs(jobs), m_textures(std::make_unique<TextureCache>(renderer, jobs)),
      m_terrainRenderer(std::make_unique<TerrainRenderer>(renderer, *m_textures)),
      m_meshRenderer(std::make_unique<MeshRenderer>(renderer, jobs, *m_textures)),
      m_environment(std::make_unique<EnvironmentRenderer>(renderer)) {}

SceneRenderer::~SceneRenderer() {
    m_streamer.reset(); // najpierw czekamy na zadania w tle
    m_terrainRenderer.reset();
    m_meshRenderer.reset();
    m_environment.reset();
    m_textures.reset();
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
    const auto& terrain = scene.settings().terrain;
    const float aspect = static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height);
    const glm::vec3 sun = glm::length(lighting.sunDirection) > 1e-4f ? glm::normalize(lighting.sunDirection)
                                                                      : glm::vec3(0.0f, 1.0f, 0.0f);

    FrameUniforms uniforms;
    uniforms.viewProj = viewProj(camera, aspect);
    uniforms.cameraPos = glm::vec4(m_origin.toLocal(camera.position), 1.0f);
    uniforms.sunDirection = glm::vec4(sun, lighting.ambient);
    uniforms.skyFog = glm::vec4(lighting.skyColor, lighting.fogDensity);
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_startTime).count();
    uniforms.time = glm::vec4(static_cast<float>(now), static_cast<float>(now - m_lastTime), 0.0f, 0.0f);
    m_lastTime = now;
    uniforms.origin = glm::vec4(glm::vec3(m_origin.origin()), 0.0f);

    // Cienie: slonce nad horyzontem i wlaczone w Lighting.
    const bool shadows = lighting.shadows && lighting.shadowDistance > 1.0f && sun.y > -0.05f && !options.wireframe;
    ShadowCascades cascades;
    if (shadows) {
        ShadowCascadeDesc desc;
        desc.view = view(camera);
        desc.fovYRadians = glm::radians(camera.fovDeg);
        desc.aspect = aspect;
        desc.nearPlane = std::max(camera.nearPlane, 0.5f);
        desc.distance = lighting.shadowDistance;
        desc.sunDirection = sun;
        desc.mapSize = m_renderer.shadowMapSize();
        cascades = computeShadowCascades(desc);
        for (int i = 0; i < ShadowCascades::kCount; ++i) uniforms.shadowMatrices[i] = cascades.viewProj[i];
        uniforms.cascadeSplits = cascades.splits;
        uniforms.cascadeTexel = cascades.texel;
        uniforms.shadowParams = glm::vec4(1.0f, 1.0f / static_cast<float>(m_renderer.shadowMapSize()),
                                          lighting.shadowDistance, 1.0f);
    }
    m_renderer.setFrameUniforms(uniforms);
    m_renderer.setClearColor(lighting.skyColor);

    m_textures->update();
    const Frustum frustum = Frustum::fromMatrix(uniforms.viewProj);
    m_meshRenderer->prepare(scene, frustum, m_origin.origin(), options.selected, options.wireframe);

    VkCommandBuffer cmd = frame.cmd;
    if (shadows) {
        for (std::uint32_t c = 0; c < static_cast<std::uint32_t>(ShadowCascades::kCount); ++c) {
            m_renderer.beginShadowPass(c);
            m_terrainRenderer->renderShadow(cmd, c, cascades.casterFrustum[c], m_origin.origin());
            m_meshRenderer->renderShadow(cmd, c, cascades.casterFrustum[c]);
            m_renderer.endShadowPass();
        }
    }

    m_renderer.beginMainPass();
    const bool water = terrain.enabled && terrain.water;
    m_terrainRenderer->render(frame, frustum, m_origin.origin(), options.wireframe, water);
    m_meshRenderer->renderOpaque(cmd);
    m_environment->renderSky(cmd, glm::inverse(uniforms.viewProj));
    if (water && !options.wireframe) {
        const double radius = std::max(2, terrain.viewDistance) * world::kDefaultChunkSize;
        m_environment->renderWater(cmd, camera.position, m_origin.origin(), radius, terrain.waterColor,
                                   terrain.waterOpacity);
    }
    m_meshRenderer->renderTransparent(cmd);

    m_stats.terrain = m_terrainRenderer->stats();
    m_stats.meshes = m_meshRenderer->stats();
}

} // namespace kaput
