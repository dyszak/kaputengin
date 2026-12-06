#pragma once

#include "kaput/math/Frustum.h"
#include "kaput/render/Renderer.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/WorldTypes.h"

#include <cstddef>
#include <unordered_map>

namespace kaput {

struct TerrainRenderStats {
    std::size_t chunks = 0;
    std::size_t drawnChunks = 0;
    std::size_t triangles = 0;
};

// Trzyma bufory chunkow terenu na GPU i rysuje je z frustum cullingiem.
// Dane klatki (kamera, slonce, mgla) bierze z Renderer::frameSet().
class TerrainRenderer {
public:
    TerrainRenderer(Renderer& renderer, double chunkSize = world::kDefaultChunkSize);
    ~TerrainRenderer();

    TerrainRenderer(const TerrainRenderer&) = delete;
    TerrainRenderer& operator=(const TerrainRenderer&) = delete;

    void onChunkReady(world::ChunkMeshData&& mesh);
    void onChunkUnloaded(world::ChunkCoord coord);
    void clear(); // usuwa wszystkie chunki (np. po zmianie ziarna terenu)

    void render(const FrameContext& frame, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                bool wireframe);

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

    Renderer& m_renderer;
    double m_chunkSize;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_wireframePipeline = VK_NULL_HANDLE;
    std::unordered_map<world::ChunkCoord, Entry, world::ChunkCoordHash> m_chunks;
    TerrainRenderStats m_stats;
};

} // namespace kaput
