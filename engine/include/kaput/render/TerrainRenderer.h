#pragma once

#include "kaput/math/Frustum.h"
#include "kaput/render/Renderer.h"
#include "kaput/render/TextureCache.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/WorldTypes.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kaput {

struct TerrainRenderStats {
    std::size_t chunks = 0;
    std::size_t drawnChunks = 0;
    std::size_t triangles = 0;
    std::size_t grassTiles = 0;  // kafelki trawy sprawdzane w klatce (compute)
    std::size_t grassBlades = 0; // mozliwe zdzbla w tych kafelkach (przed odrzuceniem na GPU)
};

// Trawa (TerrainRenderer::prepareGrass / renderGrass): ustawienia sceny + jakosci.
struct GrassParams {
    float distance = 70.0f; // zasieg (m), 0 = bez trawy
    float density = 45.0f;  // zdzbel na m^2 blisko kamery
    float height = 0.5f;    // srednia wysokosc zdzbla (m)
    float wind = 0.4f;      // sila wiatru 0..1
    bool shadows = false;   // zdzbla rzucaja cienie (GraphicsSettings::grassShadows)
};

// Trzyma bufory chunkow terenu na GPU i rysuje je z frustum cullingiem. Kolor: warstwy tekstur
// (assets/textures/terrain: trawa, skala, piasek, snieg) mieszane wg wysokosci i nachylenia; brak pliku =
// kolor jednolity. Rysuje tez teren do mapy cieni. Dane klatki bierze z Renderer::frameSet().
class TerrainRenderer {
public:
    // Sciezki tekstur warstw (wzgledem katalogu zasobow, zob. TextureCache).
    static constexpr std::array<const char*, 4> kLayerTextures{
        "assets/textures/terrain/grass.png", "assets/textures/terrain/rock.png",
        "assets/textures/terrain/sand.png", "assets/textures/terrain/snow.png"};

    TerrainRenderer(Renderer& renderer, TextureCache& textures, double chunkSize = world::kDefaultChunkSize);
    ~TerrainRenderer();

    TerrainRenderer(const TerrainRenderer&) = delete;
    TerrainRenderer& operator=(const TerrainRenderer&) = delete;

    void onChunkReady(world::ChunkMeshData&& mesh);
    void onChunkUnloaded(world::ChunkCoord coord);
    void clear(); // usuwa wszystkie chunki (np. po zmianie ziarna terenu)

    // Glowny przebieg. water = pod poziomem 0 jest woda (dno rysowane jako piasek).
    void render(const FrameContext& frame, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                bool wireframe, bool water, float meadowWind = -1.0f); // meadowWind < 0: bez wygladu laki
    // Trawa (GPU-driven), krok 1 - poza przebiegiem renderowania (przed cieniami): kafelki 16 m wokol kamery,
    // compute grass_cull wybiera widoczne zdzbla do bufora i liczy instancje dla rysowania posredniego.
    // Po Renderer::setFrameUniforms (compute czyta macierz kamery z danych klatki). benders = AABB obiektow
    // przygniatajacych trawe (przestrzen renderowania, pary min/max, najwyzej kMaxGrassBenders).
    void prepareGrass(VkCommandBuffer cmd, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                      const world::WorldPos& camera, const GrassParams& params, std::span<const glm::vec4> benders = {});
    static constexpr std::size_t kMaxGrassBenders = 64;
    // Krok 2 - w przebiegu sceny (po render): trzy vkCmdDrawIndirect (poziomy szczegolowosci zdzbel).
    void renderGrass(const FrameContext& frame, const GrassParams& params);
    // Wektory ruchu trawy na wietrze (TAA, Renderer::setVelocityPass) - te same zdzbla co renderGrass.
    void renderGrassVelocity(VkCommandBuffer cmd, const GrassParams& params);
    // Cienie trawy (Renderer::beginShadowPass(cascade), bliskie kaskady): zdzbla do ~40 m.
    void renderGrassShadow(VkCommandBuffer cmd, std::uint32_t cascade, const GrassParams& params);
    // Przebieg cieni (Renderer::beginShadowPass(cascade)).
    void renderShadow(VkCommandBuffer cmd, std::uint32_t cascade, const Frustum& casterFrustum,
                      const world::WorldPos& floatingOrigin);

    // 1.12: teren i trawa w stronach wirtualnej mapy cieni. prepareShadowPages (compute, po VirtualShadowMap::prepare
    // i prepareGrass) wybiera kafle i zdzbla rysowanych stron, renderShadowPages w Renderer::beginShadowPages.
    void prepareShadowPages(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const GrassParams& grass);
    void renderShadowPages(VkCommandBuffer cmd, const GrassParams& grass);
    // Obrys chunka na GPU (min, max; swiat), pusty - gdy go nie ma.
    [[nodiscard]] std::optional<std::pair<glm::dvec3, glm::dvec3>> chunkBounds(world::ChunkCoord coord) const;

    [[nodiscard]] const TerrainRenderStats& stats() const { return m_stats; }
    // Adres wierzcholkow siatki chunka na GPU (siatka wysokosci = pierwsze (res+1)^2) i jej rozdzielczosc;
    // {0, 0}, gdy chunka nie ma. Wazny do nastepnego onChunkReady/onChunkUnloaded tego chunka.
    [[nodiscard]] std::pair<VkDeviceAddress, int> chunkVertices(world::ChunkCoord coord) const {
        auto it = m_chunks.find(coord);
        if (it == m_chunks.end()) return {0, 0};
        return {it->second.vertexAddress, it->second.resolution};
    }

private:
    struct Entry {
        GpuBuffer vertices;
        GpuBuffer indices;
        VkDeviceAddress vertexAddress = 0; // dla trawy (siatka wysokosci = pierwsze (res+1)^2 wierzcholkow)
        int resolution = 0;                // komorek na bok
        std::vector<glm::vec2> tileHeights; // min/max wysokosci w kafelkach trawy 16 m (wiersz po wierszu)
        std::uint32_t indexCount = 0;
        world::WorldPos origin;
        float minY = 0.0f;
        float maxY = 0.0f;
        int lod = 0;
    };

    void release(Entry& e);
    void createPipelines();
    void destroyPipelines();
    [[nodiscard]] bool chunkVisible(const Entry& e, const Frustum& frustum, const world::WorldPos& origin) const;

    Renderer& m_renderer;
    TextureCache& m_textures;
    double m_chunkSize;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE; // set 1: tekstury warstw
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, Renderer::kFramesInFlight> m_sets{};
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_wireframePipeline = VK_NULL_HANDLE;
    VkPipeline m_shadowPipeline = VK_NULL_HANDLE;
    VkPipeline m_grassPipeline = VK_NULL_HANDLE;
    VkPipeline m_grassVelocityPipeline = VK_NULL_HANDLE;
    VkPipeline m_grassShadowPipeline = VK_NULL_HANDLE;
    struct GrassDrawPush; // push constants trawy (TerrainRenderer.cpp)
    struct GrassPagePush;
    [[nodiscard]] GrassDrawPush grassPush(std::uint32_t lod, const GrassParams& params, float cascade) const;
    [[nodiscard]] GrassPagePush grassPagePush(std::uint32_t lod, const GrassParams& params) const;
    void drawGrass(VkCommandBuffer cmd, std::uint32_t lods, const GrassParams& params, float cascade);
    VkPipelineLayout m_grassCullLayout = VK_NULL_HANDLE;
    VkPipeline m_grassCull = VK_NULL_HANDLE;
    GpuBuffer m_grassBlades;   // zdzbla wybrane przez compute (3 poziomy po kGrassCapacity)
    GpuBuffer m_grassDraws;    // 3 x VkDrawIndirectCommand
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_grassTiles{}; // lista kafelkow (CPU -> GPU)
    std::array<void*, Renderer::kFramesInFlight> m_grassTilesMapped{};
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_grassBenders{}; // obiekty przygniatajace trawe
    std::array<void*, Renderer::kFramesInFlight> m_grassBendersMapped{};
    // Strony cieni (1.12): lista chunkow klatki, pary (kafel, strona) i (zdzblo, strona).
    VkPipelineLayout m_pageLayout = VK_NULL_HANDLE;
    VkPipeline m_pageCull = VK_NULL_HANDLE, m_pagePipeline = VK_NULL_HANDLE;
    VkPipeline m_grassPageCull = VK_NULL_HANDLE, m_grassPagePipeline = VK_NULL_HANDLE;
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_pageChunks{};
    std::array<void*, Renderer::kFramesInFlight> m_pageChunksMapped{};
    std::array<std::uint32_t, Renderer::kFramesInFlight> m_pageChunkCapacity{};
    GpuBuffer m_pageList, m_grassPageList;
    bool m_pagesReady = false, m_grassPagesReady = false;
    bool m_grassReady = false; // prepareGrass w tej klatce cos wyslal
    float m_grassDistance = 0.0f; // zasieg trawy tej klatki (grunt pod trawa ciemniejszy)
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT; // z jakim MSAA zbudowano pipeline'y
    std::unordered_map<world::ChunkCoord, Entry, world::ChunkCoordHash> m_chunks;
    TerrainRenderStats m_stats;
};

} // namespace kaput
