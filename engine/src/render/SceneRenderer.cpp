#include "kaput/render/SceneRenderer.h"

#include "kaput/world/ForestProxy.h"
#include "kaput/world/Vegetation.h"

#include "kaput/core/Log.h"
#include "kaput/geometry/TreeGeometry.h"
#include "kaput/geometry/VoxelMesh.h"
#include "kaput/math/ShadowCascades.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace kaput {

SceneRenderer::SceneRenderer(Renderer& renderer, JobSystem& jobs)
    : m_renderer(renderer), m_jobs(jobs), m_textures(std::make_unique<TextureCache>(renderer, jobs)),
      m_terrainRenderer(std::make_unique<TerrainRenderer>(renderer, *m_textures)),
      m_treeRenderer(std::make_unique<TreeRenderer>(renderer)),
      m_clusterRenderer(std::make_unique<ClusterRenderer>(renderer)),
      m_meshRenderer(std::make_unique<MeshRenderer>(renderer, jobs, *m_textures)),
      m_environment(std::make_unique<EnvironmentRenderer>(renderer)) {
    m_meshRenderer->setClusterRenderer(m_clusterRenderer.get());
    if (renderer.context().clipDistance()) m_virtualShadows = std::make_unique<VirtualShadowMap>(renderer);
}

SceneRenderer::~SceneRenderer() {
    m_streamer.reset(); // najpierw czekamy na zadania w tle
    m_virtualShadows.reset();
    m_treeRenderer.reset();
    m_clusterRenderer.reset();
    m_terrainRenderer.reset();
    m_meshRenderer.reset();
    m_environment.reset();
    m_textures.reset();
}

struct SceneRenderer::ForestMeshes {
    std::array<geometry::ClusterMesh, geometry::kTreeGeometryKinds> meshes;
    std::array<geometry::VoxelMesh, geometry::kTreeGeometryKinds> voxels; // 1.10: woksele dla daleka
    std::array<geometry::CanopyMap, geometry::kTreeGeometryKinds> canopies; // 1.11: korony z gory dla najdalszego lasu
    std::atomic<int> done{0};
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

bool SceneRenderer::updateClusterForest(bool wanted) {
    if (wanted && !m_forestMeshes && !m_forestRegistered) {
        // Siatki gatunkow (z hierarchia klastrow) w watkach - kilkadziesiat ms kazda; do tego czasu bez drzew.
        m_forestMeshes = std::make_shared<ForestMeshes>();
        for (int kind = 0; kind < geometry::kTreeGeometryKinds; ++kind)
            m_jobs.submit([state = m_forestMeshes, kind] {
                const auto k = static_cast<std::size_t>(kind);
                state->meshes[k] = geometry::buildTreeClusterMesh(geometry::treeTypeOf(kind), kind % geometry::kTreeTypeVariants);
                state->voxels[k] = geometry::buildVoxelMesh(state->meshes[k]);
                state->canopies[k] = geometry::buildCanopyMap(state->voxels[k], geometry::treeTypeOf(kind), kind % geometry::kTreeTypeVariants);
                state->done.fetch_add(1, std::memory_order_release);
            });
    }
    if (m_forestMeshes && m_forestMeshes->done.load(std::memory_order_acquire) == geometry::kTreeGeometryKinds) {
        std::vector<ClusterTreeKind> kinds;
        std::size_t triangles = 0, voxelBytes = 0;
        for (int kind = 0; kind < geometry::kTreeGeometryKinds; ++kind) {
            geometry::ClusterMesh& mesh = m_forestMeshes->meshes[static_cast<std::size_t>(kind)];
            const geometry::TreeType type = geometry::treeTypeOf(kind);
            triangles += mesh.sourceTriangles;
            ClusterTreeKind k;
            k.sphere = mesh.bounds;
            k.top = mesh.bounds.y + mesh.bounds.w;
            k.halfWidth = mesh.bounds.w;
            // Krzewy i mlode drzewa - krotszy zasieg (jak stare krzewy).
            k.distanceScale = type == geometry::TreeType::Bush ? 0.25f : type == geometry::TreeType::Sapling ? 0.5f : 1.0f;
            k.species = static_cast<float>(geometry::kTreeTypeShaderBase + static_cast<int>(type));
            voxelBytes += m_forestMeshes->voxels[static_cast<std::size_t>(kind)].bytes();
            k.mesh = m_clusterRenderer->addMesh(std::move(mesh), false, true,
                                                std::move(m_forestMeshes->voxels[static_cast<std::size_t>(kind)]));
            kinds.push_back(k);
        }
        m_treeRenderer->setClusterKinds(kinds);
        m_treeRenderer->setCanopyMaps(m_forestMeshes->canopies);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                                    m_forestMeshes->start).count();
        log::info("Las w wirtualnej geometrii: {} rodzajow drzew, {} trojkatow, woksele {} KB, {:.0f} ms", kinds.size(),
                  triangles, voxelBytes / 1024, ms);
        m_forestMeshes.reset();
        m_forestRegistered = true;
    }
    const bool ready = wanted && m_forestRegistered;
    if (ready != m_forestGenerator) {
        m_forestGenerator = ready;
        if (ready)
            m_clusterRenderer->setInstanceGenerator(
                TreeRenderer::kClusterInstanceCapacity,
                [this](VkCommandBuffer cmd, const ClusterRenderer::GeneratedInstances& target) {
                    m_treeRenderer->generateClusterInstances(cmd, target);
                });
        else
            m_clusterRenderer->setInstanceGenerator(0, {});
    }
    return ready && m_clusterRenderer->canDraw();
}

void SceneRenderer::addChunkShadowDirty(world::ChunkCoord coord) {
    if (!m_virtualShadows) return;
    const auto bounds = m_terrainRenderer->chunkBounds(coord);
    if (!bounds) return;
    // Drzewa wystaja poza chunk o korone, a wiatr odchyla je jeszcze o ulamek wysokosci (cluster_wind.glsl).
    const double top = static_cast<double>(m_treeRenderer->highestTree());
    const double side = static_cast<double>(m_treeRenderer->widestCrown()) + 0.1 * top;
    m_virtualShadows->dirty().add(bounds->first - glm::dvec3(side, 2.0, side), bounds->second + glm::dvec3(side, top, side));
}

// Wszystko poza ruchem obiektow, od czego zalezy tresc stron cieni; zmiana = strony od nowa.
std::uint64_t SceneRenderer::shadowCasterKey(const scene::TerrainSettings& t) const {
    const GraphicsSettings& g = m_renderer.graphics();
    std::uint64_t key = 14695981039346656037ull;
    auto mix = [&key](std::uint64_t v) { key = (key ^ v) * 1099511628211ull ^ (key >> 29); };
    auto mixFloat = [&mix](float v) { mix(std::bit_cast<std::uint32_t>(v)); };
    mix(m_terrainVersion);
    mix(m_clusterRenderer->poolVersion());
    mix((t.enabled ? 1u : 0u) | (t.trees ? 2u : 0u) | (t.grass ? 4u : 0u) | (g.grassShadows ? 8u : 0u) |
        (g.partClusters ? 16u : 0u) | (m_forestGenerator ? 32u : 0u) | (m_clusterRenderer->canDraw() ? 64u : 0u));
    mixFloat(t.wind);
    mixFloat(t.forestDensity);
    mixFloat(g.treeDistance);
    mixFloat(g.clusterShadowError);
    mixFloat(g.foliageShadowError);
    return key;
}

void SceneRenderer::rebuildTerrain(const scene::TerrainSettings& settings) {
    ++m_terrainVersion;
    m_streamer.reset();
    m_terrainRenderer->clear();
    m_treeRenderer->clear();
    m_terrain.reset();
    m_appliedTerrain = settings;
    if (!settings.enabled) return;

    world::TerrainSettings terrainSettings;
    terrainSettings.seed = settings.seed;
    m_terrain = std::make_shared<world::TerrainGenerator>(terrainSettings);

    world::StreamingSettings streaming;
    streaming.viewDistance = std::max(2, settings.viewDistance);
    streaming.forestGrid = true; // siatka lasu liczona zawsze (wlaczenie/gestosc - bez ponownego generowania)
    m_treeRenderer->setSeed(world::forestSeed(*m_terrain));
    m_streamer = std::make_unique<world::WorldStreamer>(m_terrain, m_jobs, streaming);
    m_streamer->setCallbacks(
        [this](world::ChunkMeshData&& mesh) {
            const world::ChunkCoord coord = mesh.coord;
            addChunkShadowDirty(coord); // poprzednia siatka (inny poziom szczegolowosci)
            m_treeRenderer->onChunkReady(mesh);
            m_terrainRenderer->onChunkReady(std::move(mesh));
            addChunkShadowDirty(coord);
            const auto [vertices, resolution] = m_terrainRenderer->chunkVertices(coord);
            m_treeRenderer->setTerrain(coord, vertices, resolution);
        },
        [this](world::ChunkCoord coord) {
            addChunkShadowDirty(coord);
            m_treeRenderer->onChunkUnloaded(coord);
            m_terrainRenderer->onChunkUnloaded(coord);
        });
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
    // TAA: kamera przesunieta o ulamek piksela (co klatke inaczej); prevViewProj = poprzednia klatka bez
    // przesuniecia, przeliczona do biezacej przestrzeni renderowania (floating origin mogl sie przesunac).
    const glm::mat4 unjittered = viewProj(camera, aspect);
    const glm::vec2 jitter = options.wireframe ? glm::vec2(0.0f) : m_renderer.taaJitter();
    uniforms.viewProj = glm::translate(glm::mat4(1.0f), glm::vec3(jitter, 0.0f)) * unjittered;
    const glm::dvec3 originNow = m_origin.origin();
    uniforms.prevViewProj = m_hasPrevFrame ? m_prevViewProj * glm::translate(glm::mat4(1.0f), glm::vec3(originNow - m_prevOrigin))
                                           : unjittered;
    const bool taa = m_renderer.graphics().taa && !options.wireframe;
    uniforms.taaParams = glm::vec4(jitter, taa ? 1.0f : 0.0f, static_cast<float>(m_frameCounter++ % 1024));
    m_prevViewProj = unjittered;
    m_prevOrigin = originNow;
    m_hasPrevFrame = true;
    uniforms.cameraPos = glm::vec4(m_origin.toLocal(camera.position), 1.0f);
    uniforms.sunDirection = glm::vec4(sun, lighting.ambient);
    uniforms.skyFog = glm::vec4(lighting.skyColor, lighting.fogDensity);
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_startTime).count();
    uniforms.time = glm::vec4(static_cast<float>(now), static_cast<float>(now - m_lastTime), 0.0f, 0.0f);
    // Chmury: wiatr przesuwa wspolrzedne chmur; xz modulo okres szumu chmur (frame.glsl, 1024 km) - precyzja float.
    constexpr double kCloudPeriod = 1024000.0;
    const glm::dvec2 windDir = glm::normalize(glm::dvec2(std::cos(0.6), std::sin(0.6)));
    m_cloudWind += windDir * (static_cast<double>(lighting.cloudSpeed) * std::min(now - m_lastTime, 0.25));
    const auto wrapCloud = [](double v) {
        const double m = std::fmod(v, kCloudPeriod);
        return static_cast<float>(m < 0.0 ? m + kCloudPeriod : m);
    };
    const world::WorldPos origin = m_origin.origin();
    uniforms.cloudParams = glm::vec4(std::clamp(lighting.cloudCover, 0.0f, 1.0f),
                                     static_cast<float>(m_renderer.graphics().cloudSteps), 0.0f, 0.0f);
    uniforms.cloudOrigin = glm::vec4(wrapCloud(origin.x - m_cloudWind.x), static_cast<float>(origin.y),
                                     wrapCloud(origin.z - m_cloudWind.y), 1.0f);
    m_lastTime = now;
    uniforms.origin = glm::vec4(glm::vec3(m_origin.origin()), 0.0f);
    uniforms.windParams = glm::vec4(terrain.enabled ? std::clamp(terrain.wind, 0.0f, 1.0f) : 0.0f, 0.0f, 0.0f, 0.0f);
    // Drzewa w mapie cieni sa uproszczone do clusterShadowError * foliageShadowError tekseli (liscie powiekszone) -
    // probka cienia ich powierzchni przesunieta ku sloncu o tyle, inaczej drzewo zacienia samo siebie.
    uniforms.foliageParams = glm::vec4(m_renderer.graphics().clusterShadowError * m_renderer.graphics().foliageShadowError,
                                       0.0f, 0.0f, 0.0f);

    // Cienie: slonce nad horyzontem i wlaczone w Lighting; zasieg skalowany ustawieniem jakosci.
    const float shadowDistance = lighting.shadowDistance * m_renderer.graphics().shadowDistanceScale;
    const bool shadows = lighting.shadows && shadowDistance > 1.0f && sun.y > -0.05f && !options.wireframe;
    const bool shadowPages = shadows && m_virtualShadows && m_renderer.virtualShadows(); // 1.12, inaczej kaskady
    // Zasieg: strony siegaja konca terenu albo mgly (1.12b), kaskady - zasiegu ze sceny.
    const float shadowReach = shadowPages && m_renderer.graphics().farShadows && terrain.enabled
                                  ? VirtualShadowMap::farDistance(shadowDistance,
                                                                  static_cast<float>(std::max(2, terrain.viewDistance) * world::kDefaultChunkSize),
                                                                  lighting.fogDensity)
                                  : shadowDistance;
    ShadowCascades cascades;
    if (shadows) {
        ShadowCascadeDesc desc;
        desc.view = view(camera);
        desc.fovYRadians = glm::radians(camera.fovDeg);
        desc.aspect = aspect;
        desc.nearPlane = std::max(camera.nearPlane, 0.5f);
        desc.distance = shadowDistance;
        desc.sunDirection = sun;
        desc.mapSize = m_renderer.shadowMapSize();
        cascades = computeShadowCascades(desc);
        for (int i = 0; i < ShadowCascades::kCount; ++i) uniforms.shadowMatrices[i] = cascades.viewProj[i];
        uniforms.cascadeSplits = cascades.splits;
        uniforms.cascadeTexel = cascades.texel;
        uniforms.shadowParams = glm::vec4(shadowPages ? 2.0f : 1.0f, 1.0f / static_cast<float>(m_renderer.shadowMapSize()),
                                          shadowReach, 1.0f);
    }
    const VkExtent2D sceneExtent = frame.sceneExtent;
    uniforms.viewport = glm::vec4(static_cast<float>(sceneExtent.width), static_cast<float>(sceneExtent.height),
                                  1.0f / static_cast<float>(sceneExtent.width), 1.0f / static_cast<float>(sceneExtent.height));
    // Kopia sceny dla wody i przezroczystych (beginTransparentPass); w siatce nie ma sensu.
    const bool sceneCopy = !options.wireframe;
    uniforms.invViewProj = glm::inverse(uniforms.viewProj);
    uniforms.sceneParams = glm::vec4(sceneCopy ? 1.0f : 0.0f, static_cast<float>(m_renderer.sceneCopyMips()),
                                     m_renderer.graphics().screenReflections ? 1.0f : 0.0f, 0.0f);
    const Frustum frustum = Frustum::fromMatrix(uniforms.viewProj);
    gatherLights(scene, camera, frustum, uniforms);
    m_renderer.setFrameUniforms(uniforms);

    const auto& post = scene.settings().post;
    m_renderer.setPostProcess(PostProcessParams{.autoExposure = post.autoExposure,
                                                .exposure = post.exposure,
                                                .bloom = post.bloom,
                                                .contrast = post.contrast,
                                                .saturation = post.saturation,
                                                .temperature = post.temperature,
                                                .vignette = post.vignette,
                                                .tonemap = !options.wireframe});
    m_renderer.setClearColor(lighting.skyColor);

    m_textures->update();
    const ObjectCulling culling{.camera = glm::vec3(uniforms.cameraPos),
                                .projScale = camera.projection(aspect)[1][1],
                                .minScreenSize = m_renderer.graphics().minObjectSize};
    m_meshRenderer->setClusterParts(m_renderer.graphics().partClusters);
    m_meshRenderer->setClusterMaterials(m_renderer.graphics().visibilityBuffer && m_renderer.context().int64Atomics());
    m_meshRenderer->setShadowPages(shadowPages, sun,
                                   VirtualShadowMap::casterReach(shadowReach, camera.projection(aspect)[1][1],
                                                                 static_cast<float>(sceneExtent.height), m_renderer.graphics().shadowTexels));
    m_meshRenderer->prepare(scene, frustum, m_origin.origin(), options.selected, options.wireframe, culling);

    VkCommandBuffer cmd = frame.cmd;
    const bool water = terrain.enabled && terrain.water;
    const bool trees = terrain.enabled && terrain.trees && !options.wireframe;
    const bool forest = updateClusterForest(trees);
    // Las w grubych stronach z kolumn koron (1.12b) - od poziomu, ktory czytaja piksele jeszcze przed koncem zasiegu drzew
    // (waskie pole widzenia, duza rozdzielczosc: poziomy zaczynaja sie dalej, a za zasiegiem drzew sa tylko kolumny).
    const float proj = camera.projection(aspect)[1][1];
    std::uint32_t forestLevel = vsm::kLevels;
    if (shadowPages && forest && m_treeRenderer->canCastColumns())
        forestLevel = std::min(vsm::kForestLevel,
                               shadowClipLevel(0.9f * m_renderer.graphics().treeDistance,
                                               2.0f / std::max(proj * static_cast<float>(sceneExtent.height), 1.0f),
                                               1.0f / m_renderer.graphics().shadowTexels));
    // Wirtualna mapa cieni: ktore strony rysujemy w tej klatce - przed wyborem obiektow (compute), ktory z tego korzysta.
    if (m_virtualShadows) {
        ShadowDirtyBoxes& dirty = m_virtualShadows->dirty();
        dirty.append(m_clusterRenderer->shadowDirty());
        dirty.append(m_meshRenderer->shadowDirty());
        dirty.append(m_treeRenderer->shadowDirty());
        if (shadowPages) {
            m_renderer.gpuPhase(GpuPhase::ShadowPages);
            m_virtualShadows->prepare(cmd, {.sun = sun,
                                            .camera = camera.position,
                                            .floatingOrigin = m_origin.origin(),
                                            .projScale = camera.projection(aspect)[1][1],
                                            .sceneHeight = static_cast<float>(sceneExtent.height),
                                            .distance = shadowReach,
                                            .texels = m_renderer.graphics().shadowTexels,
                                            .forestLevel = forestLevel,
                                            .water = water ? std::optional<double>(0.0) : std::nullopt,
                                            .casterKey = shadowCasterKey(terrain) ^ (forestLevel * 0x9E3779B97F4A7C15ull)});
            m_virtualShadows->setReceivers(m_meshRenderer->transparentBounds(), glm::vec3(uniforms.cameraPos));
            m_renderer.setShadowMarkPass([this](VkCommandBuffer markCmd) { m_virtualShadows->mark(markCmd); });
        } else {
            m_virtualShadows->skip();
        }
    }
    // Trawa: wybor zdzbel na GPU (compute) - przed pierwszym przebiegiem renderowania.
    const bool grass = terrain.enabled && terrain.grass && !options.wireframe;
    const GrassParams grassParams{.distance = m_renderer.graphics().grassDistance,
                                  .density = m_renderer.graphics().grassDensity,
                                  .height = terrain.grassHeight,
                                  .wind = terrain.wind,
                                  .shadows = m_renderer.graphics().grassShadows};
    // Party przygniatajace trawe (najblizsze kamerze w zasiegu trawy).
    m_grassBenders.clear();
    if (grass)
        m_meshRenderer->nearbyBounds(glm::vec3(uniforms.cameraPos), grassParams.distance,
                                     TerrainRenderer::kMaxGrassBenders, m_grassBenders);
    m_renderer.gpuPhase(GpuPhase::GrassCull);
    m_terrainRenderer->prepareGrass(cmd, frustum, m_origin.origin(), camera.position,
                                    grass ? grassParams : GrassParams{.distance = 0.0f}, m_grassBenders);
    const bool grassShadows = grass && grassParams.shadows;
    // Drzewa: komorki lasu na GPU (compute), drzewa jako instancje klastrowe (generator w ClusterRenderer::prepare).
    // Najdalszy las bez instancji (1.11) - te same warunki, co raymarching wokseli (ClusterRenderer::rasterize).
    const bool forestProxy = forest && m_renderer.graphics().forestProxy && m_renderer.graphics().visibilityBuffer &&
                             m_renderer.context().int64Atomics();
    const bool occlusion = sceneCopy && m_renderer.hizHistoryValid();
    const float columnSwitch = world::forestProxySwitchDistance(proj, static_cast<float>(sceneExtent.height),
                                                                m_renderer.graphics().forestProxyPixels);
    const TreeParams treeParams{
        .distance = forest ? m_renderer.graphics().treeDistance : 0.0f,
        .density = terrain.forestDensity,
        .shadowDistance = shadows ? shadowDistance : 0.0f,
        .proxySwitch = forestProxy ? columnSwitch : 0.0f,
        .shadowLevel = forestLevel,
        .columnSwitch = columnSwitch,
        // Mgla exp(-(d * gestosc)^2) < 1/256 zakrywa wszystko (applyFog).
        .proxyReach = lighting.fogDensity > 1e-6f ? std::sqrt(std::log(256.0f)) / lighting.fogDensity : 1e9f,
        .occlusion = occlusion};
    m_renderer.gpuPhase(GpuPhase::TreeCull);
    m_treeRenderer->prepare(cmd, m_origin.origin(), camera.position, treeParams);
    // Wirtualna geometria: ciecie hierarchii klastrow i odrzucanie na GPU (dwa przebiegi Hi-Z, jak drzewa).
    m_renderer.gpuPhase(GpuPhase::ClusterCull);
    const ClusterParams clusterParams{.errorPixels = m_renderer.graphics().clusterError,
                                      .shadowDistance = shadows ? shadowDistance : 0.0f,
                                      .shadowError = m_renderer.graphics().clusterShadowError,
                                      .foliageShadowError = m_renderer.graphics().foliageShadowError,
                                      .visibilityBuffer = m_renderer.graphics().visibilityBuffer,
                                      .softwareRaster = m_renderer.graphics().softwareRaster,
                                      .minObjectSize = m_renderer.graphics().minObjectSize,
                                      .voxels = m_renderer.graphics().farVoxels,
                                      .voxelPixels = m_renderer.graphics().voxelPixels,
                                      .voxelNearLevel = m_renderer.graphics().nearVoxels ? 1u : 2u,
                                      .forestProxies = m_treeRenderer->proxyChunks()};
    m_clusterRenderer->prepare(cmd, m_origin.origin(), camera.position, proj,
                               std::max(camera.nearPlane, 0.01f), static_cast<float>(sceneExtent.height), clusterParams,
                               occlusion);
    if (shadowPages) {
        m_renderer.gpuPhase(GpuPhase::ShadowPages);
        m_terrainRenderer->prepareShadowPages(cmd, m_origin.origin(), grassParams);
        m_meshRenderer->prepareShadowPages(cmd);
        m_treeRenderer->prepareShadowPages(cmd);
        m_virtualShadows->finish(cmd);
    }
    m_renderer.gpuPhase(GpuPhase::ClusterRaster);
    m_clusterRenderer->rasterize(cmd);
    if (m_clusterRenderer->occlusionActive())
        m_renderer.setOcclusionPass([this](VkCommandBuffer occlusionCmd) {
            m_clusterRenderer->cullOccluded(occlusionCmd);
            m_treeRenderer->cullOccluded(occlusionCmd);
        });
    if (shadowPages) {
        m_renderer.beginShadowPages();
        m_virtualShadows->clear(cmd);
        m_terrainRenderer->renderShadowPages(cmd, grassParams);
        m_meshRenderer->renderShadowPages(cmd);
        m_treeRenderer->renderShadowPages(cmd);
        m_clusterRenderer->renderShadowPages(cmd);
        m_renderer.endShadowPass();
    } else if (shadows) {
        for (std::uint32_t c = 0; c < static_cast<std::uint32_t>(ShadowCascades::kCount); ++c) {
            m_renderer.beginShadowPass(c);
            m_terrainRenderer->renderShadow(cmd, c, cascades.casterFrustum[c], m_origin.origin());
            m_meshRenderer->renderShadow(cmd, c, cascades.casterFrustum[c]);
            if (grassShadows && c < 2) m_terrainRenderer->renderGrassShadow(cmd, c, grassParams);
            m_clusterRenderer->renderShadow(cmd, c);
            m_renderer.endShadowPass();
        }
    }

    m_renderer.beginMainPass();
    m_terrainRenderer->render(frame, frustum, m_origin.origin(), options.wireframe, water,
                              terrain.grass ? terrain.wind : -1.0f);
    m_renderer.gpuPhase(GpuPhase::Grass);
    if (grass) m_terrainRenderer->renderGrass(frame, grassParams);
    m_renderer.gpuPhase(GpuPhase::Clusters);
    m_clusterRenderer->render(cmd);
    m_renderer.gpuPhase(GpuPhase::Parts);
    m_meshRenderer->renderOpaque(cmd);
    m_renderer.gpuPhase(GpuPhase::Sky);
    m_environment->renderSky(cmd, uniforms.invViewProj);
    if (sceneCopy) m_renderer.beginTransparentPass();
    m_clusterRenderer->renderOccluded(cmd);
    m_treeRenderer->renderOccluded(cmd);
    if (water && !options.wireframe) {
        const double radius = std::max(2, terrain.viewDistance) * world::kDefaultChunkSize;
        m_environment->renderWater(cmd, camera.position, m_origin.origin(), radius, terrain.waterColor,
                                   terrain.waterOpacity, terrain.waterWaves);
    }
    m_meshRenderer->renderTransparent(cmd);

    // Wektory ruchu dla TAA: ruchome Party, trawa i drzewa na wietrze (reszta sceny - ruch kamery z glebi).
    const bool grassMotion = grass && grassParams.wind > 0.001f;
    if (taa && (grassMotion || m_meshRenderer->hasMoving() || m_clusterRenderer->hasMoving() ||
                (uniforms.windParams.x > 0.001f && m_clusterRenderer->hasWind()))) {
        m_renderer.setVelocityPass([this, grassMotion, grassParams](VkCommandBuffer velocityCmd) {
            if (grassMotion) m_terrainRenderer->renderGrassVelocity(velocityCmd, grassParams);
            m_meshRenderer->renderVelocity(velocityCmd);
            m_clusterRenderer->renderVelocity(velocityCmd);
        });
    }

    m_stats.terrain = m_terrainRenderer->stats();
    m_stats.trees = m_treeRenderer->stats();
    m_stats.clusters = m_clusterRenderer->stats();
    m_stats.meshes = m_meshRenderer->stats();
    m_stats.shadows = m_virtualShadows ? m_virtualShadows->stats() : VirtualShadowStats{};
}

void SceneRenderer::gatherLights(scene::Scene& scene, const FlyCamera& camera, const Frustum& frustum,
                                 FrameUniforms& uniforms) {
    m_lights.clear();
    m_lightSpheres.clear();
    const int maxLights = std::min<int>(m_renderer.graphics().maxLights, static_cast<int>(Renderer::kMaxLights));
    const glm::vec3 cameraPos(uniforms.cameraPos);
    const glm::dvec3 origin = m_origin.origin();

    struct Candidate {
        float key; // odleglosc od kamery do brzegu zasiegu - najblizsze maja pierwszenstwo
        GpuLight light;
    };
    std::vector<Candidate> candidates;
    auto view = scene.registry().view<scene::LightComponent>();
    for (const entt::entity handle : view) {
        const auto& light = view.get<scene::LightComponent>(handle);
        if (!light.enabled || light.brightness <= 0.0f || light.range <= 0.0f) continue;
        const glm::dmat4 world = scene.worldMatrix(scene.wrap(handle));
        const glm::vec3 pos(glm::dvec3(world[3]) - origin);
        const float range = light.range;
        if (!frustum.intersectsAabb(pos - glm::vec3(range), pos + glm::vec3(range))) continue;
        GpuLight g;
        g.positionRange = glm::vec4(pos, range);
        const glm::vec3 linear = glm::pow(glm::max(light.color, glm::vec3(0.0f)), glm::vec3(2.2f));
        g.colorInner = glm::vec4(linear * light.brightness, 0.0f);
        if (light.type == scene::LightType::Spot) {
            const glm::dvec3 axis = -glm::dvec3(world[2]);
            const glm::vec3 dir = glm::length(axis) > 1e-9 ? glm::vec3(glm::normalize(axis)) : glm::vec3(0, -1, 0);
            const float outer = glm::radians(std::clamp(light.angle, 1.0f, 179.0f) * 0.5f);
            g.directionOuter = glm::vec4(dir, std::cos(outer));
            g.colorInner.w = std::cos(outer * 0.8f); // miekka krawedz: ostatnie 20% kata
        }
        candidates.push_back({std::max(glm::length(pos - cameraPos) - range, 0.0f), g});
    }
    if (static_cast<int>(candidates.size()) > maxLights) {
        std::nth_element(candidates.begin(), candidates.begin() + maxLights, candidates.end(),
                         [](const Candidate& a, const Candidate& b) { return a.key < b.key; });
        candidates.resize(static_cast<std::size_t>(maxLights));
    }
    for (const Candidate& c : candidates) {
        m_lights.push_back(c.light);
        m_lightSpheres.push_back(c.light.positionRange);
    }

    LightClusterDesc desc;
    desc.viewProj = uniforms.viewProj;
    desc.cameraPos = cameraPos;
    desc.forward = glm::normalize(camera.forward());
    desc.nearPlane = std::max(camera.nearPlane, 0.05f);
    desc.farPlane = std::min(camera.farPlane, 2000.0f);
    desc.tilesX = Renderer::kClusterTilesX;
    desc.tilesY = Renderer::kClusterTilesY;
    desc.slices = Renderer::kClusterSlices;
    desc.maxIndices = Renderer::kMaxLightIndices;
    buildLightClusters(desc, m_lightSpheres, m_clusters);
    m_renderer.setLights(m_lights, m_clusters);

    uniforms.clusterGrid = glm::vec4(static_cast<float>(m_clusters.tilesX), static_cast<float>(m_clusters.tilesY),
                                     static_cast<float>(m_clusters.slices), static_cast<float>(m_lights.size()));
    uniforms.clusterDepth = glm::vec4(m_clusters.depthScale, m_clusters.depthBias, desc.nearPlane, desc.farPlane);
    uniforms.cameraForward = glm::vec4(desc.forward, 0.0f);
    m_stats.lights = static_cast<std::uint32_t>(m_lights.size());
    m_stats.lightsDropped = m_clusters.dropped;
}

} // namespace kaput
