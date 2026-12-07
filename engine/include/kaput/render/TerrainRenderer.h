#pragma once

#include "kaput/math/Frustum.h"
#include "kaput/render/Renderer.h"
#include "kaput/render/TextureCache.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/WorldTypes.h"

#include <array>
#include <cstddef>
#include <unordered_map>

namespace kaput {

struct TerrainRenderStats {
    std::size_t chunks = 0;
    std::size_t drawnChunks = 0;
    std::size_t triangles = 0;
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
                bool wireframe, bool water);
    // Przebieg cieni (Renderer::beginShadowPass(cascade)).
    void renderShadow(VkCommandBuffer cmd, std::uint32_t cascade, const Frustum& casterFrustum,
                      const world::WorldPos& floatingOrigin);

    [[nodiscard]] const TerrainRenderStats& stats() const { return m_stats; }

private:
    struct Entry {
        GpuBuffer vertices;
        GpuBuffer indices;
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
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT; // z jakim MSAA zbudowano pipeline'y
    std::unordered_map<world::ChunkCoord, Entry, world::ChunkCoordHash> m_chunks;
    TerrainRenderStats m_stats;
};

} // namespace kaput
