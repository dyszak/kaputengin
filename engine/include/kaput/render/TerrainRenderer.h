#pragma once

#include "kaput/render/Mesh.h"
#include "kaput/render/Shader.h"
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

// Trzyma siatki chunkow na GPU i rysuje je z frustum cullingiem.
class TerrainRenderer {
public:
    explicit TerrainRenderer(double chunkSize = world::kDefaultChunkSize);

    void onChunkReady(world::ChunkMeshData&& mesh);
    void onChunkUnloaded(world::ChunkCoord coord);

    void render(const TerrainRenderParams& params);

    [[nodiscard]] const TerrainRenderStats& stats() const { return m_stats; }

private:
    struct Entry {
        Mesh mesh;
        world::WorldPos origin;
        float minY = 0.0f;
        float maxY = 0.0f;
        int lod = 0;
    };

    double m_chunkSize;
    Shader m_shader;
    std::unordered_map<world::ChunkCoord, Entry, world::ChunkCoordHash> m_chunks;
    TerrainRenderStats m_stats;
};

} // namespace kaput
