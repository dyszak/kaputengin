#pragma once

#include "kaput/render/Renderer.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/WorldTypes.h"

#include <cstddef>
#include <unordered_map>

namespace kaput {

struct TerrainRenderParams {
    glm::mat4 viewProj{1.0f};        // w przestrzeni renderowania (wzgledem floating origin)
    glm::vec3 cameraPos{0.0f};       // w przestrzeni renderowania
    world::WorldPos floatingOrigin{0.0};
    glm::vec3 sunDirection{0.4f, 0.8f, 0.3f};
    glm::vec3 skyColor{0.62f, 0.75f, 0.90f};
    float fogDensity = 1.0f / 2600.0f;
    bool wireframe = false;
};

struct TerrainRenderStats {
    std::size_t chunks = 0;
    std::size_t drawnChunks = 0;
    std::size_t triangles = 0;
};

// Trzyma bufory chunkow na GPU i rysuje je z frustum cullingiem.
class TerrainRenderer {
public:
    TerrainRenderer(Renderer& renderer, double chunkSize = world::kDefaultChunkSize);
    ~TerrainRenderer();

    TerrainRenderer(const TerrainRenderer&) = delete;
    TerrainRenderer& operator=(const TerrainRenderer&) = delete;

    void onChunkReady(world::ChunkMeshData&& mesh);
    void onChunkUnloaded(world::ChunkCoord coord);

    void render(const FrameContext& frame, const TerrainRenderParams& params);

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
