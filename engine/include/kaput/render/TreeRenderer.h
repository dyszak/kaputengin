#pragma once

#include "kaput/render/ClusterRenderer.h"
#include "kaput/render/Renderer.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/WorldTypes.h"

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace kaput {

struct TreeParams {
    float distance = 1500.0f;    // zasieg drzew (m; dalej nic), 0 = bez drzew
    float density = 1.0f;        // gestosc lasu (scena; 0 = bez drzew)
    float shadowDistance = 0.0f; // zasieg cieni drzew (m), 0 = bez cieni
};

// Rodzaj drzewa geometrycznego (geometry::kTreeGeometryKinds, kolejnosc world::TreeInstance::geoKind) w
// ClusterRenderer: zasob, sfera siatki (uklad siatki), mnoznik zasiegu, numer gatunku dla shaderow.
struct ClusterTreeKind {
    std::uint32_t mesh = 0;
    glm::vec4 sphere{0.0f};
    float distanceScale = 1.0f;
    float species = 0.0f;   // ClusterInstance::params.x
    float top = 0.0f;       // najwyzszy punkt (m, skala 1)
    float halfWidth = 0.0f; // promien korony w poziomie (m, skala 1)
};

struct TreeRenderStats {
    std::size_t chunks = 0;  // chunki z lasem w zasiegu
    std::size_t trees = 0;   // kandydaci w tych chunkach (miejsca na drzewo, przed lasem, gestoscia i kadrem)
    // Z GPU (z opoznieniem kilku klatek):
    std::size_t cells = 0;   // komorki lasu do przetworzenia (kadr i/lub cienie)
    std::size_t present = 0; // drzewa i krzewy w tych komorkach
    std::size_t visible = 0; // instancje klastrowe drzew (w kadrze lub w cieniach)
};

// Las swiata w wirtualnej geometrii (1.9b/1.9c), bez danych instancji z CPU: z chunka bierze tylko siatke lasu
// (world::forestGrid, co 32 m) i wysokosci komorek. Co klatke tree_cull.comp: etap 0 (prepare) - komorki lasu
// 32 x 32 m w zasiegu, kadrze lub kaskadach cieni; etap 3 (generateClusterInstances - generator
// ClusterRenderer, w jego prepare) - drzewa komorek liczone z ziarna (common/forest.glsl = world::placeTree) ->
// instancje klastrowe drzew geometrycznych (setClusterKinds). Reszta (hierarchia LOD, Hi-Z, cienie, wiatr,
// wektory ruchu) to zwykly potok klastrow.
class TreeRenderer {
public:
    static constexpr std::uint32_t kClusterInstanceCapacity = 1u << 17;

    TreeRenderer(Renderer& renderer, double chunkSize = world::kDefaultChunkSize);
    ~TreeRenderer();

    TreeRenderer(const TreeRenderer&) = delete;
    TreeRenderer& operator=(const TreeRenderer&) = delete;

    // Chunk z siatka lasu (ChunkMeshData::forest), potem setTerrain z adresem jego wierzcholkow na GPU
    // (TerrainRenderer; drzewa stoja na tej siatce).
    void onChunkReady(const world::ChunkMeshData& mesh);
    void setTerrain(world::ChunkCoord coord, VkDeviceAddress vertices, int resolution);
    void setSeed(std::uint32_t seed) { m_seed = seed; } // world::forestSeed
    void onChunkUnloaded(world::ChunkCoord coord);
    void clear();

    // Zasoby drzew geometrycznych dodane do ClusterRenderer (puste = brak; bez nich prepare nic nie robi).
    void setClusterKinds(std::span<const ClusterTreeKind> kinds);
    [[nodiscard]] bool hasClusterKinds() const { return m_clusterKinds.buffer != VK_NULL_HANDLE; }

    // Poza przebiegami, po setFrameUniforms i przed ClusterRenderer::prepare: wybor komorek (compute).
    void prepare(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const world::WorldPos& camera,
                 const TreeParams& params);
    // Generator ClusterRenderer (setInstanceGenerator): drzewa wybranych komorek -> instancje klastrowe.
    void generateClusterInstances(VkCommandBuffer cmd, const ClusterRenderer::GeneratedInstances& target);
    [[nodiscard]] const TreeRenderStats& stats() const { return m_stats; }

private:
    struct Entry {
        GpuBuffer data; // siatka lasu ((cells+1)^2 vec4), potem wysokosci komorek (cells^2 vec4)
        world::WorldPos origin;
        world::ChunkCoord coord;
        std::uint32_t cells = 0;
        VkDeviceAddress terrainVertices = 0;
        int terrainResolution = 0;
    };

    void copyStats(VkCommandBuffer cmd);

    Renderer& m_renderer;
    double m_chunkSize;

    GpuBuffer m_clusterKinds; // tree_cull.comp: ClusterTreeKinds
    float m_clusterTop = 0.0f, m_clusterCrown = 0.0f; // obrys komorek: najwyzsze drzewo, najszersza korona (m)
    GpuBuffer m_state; // lista komorek (tree_cull.comp: CullState)
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_chunkList{};
    std::array<void*, Renderer::kFramesInFlight> m_chunkListMapped{};
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_readback{}; // naglowek stanu (statystyki)
    std::array<void*, Renderer::kFramesInFlight> m_readbackMapped{};
    std::array<bool, Renderer::kFramesInFlight> m_readbackValid{};

    VkPipelineLayout m_cullLayout = VK_NULL_HANDLE;
    VkPipeline m_cull = VK_NULL_HANDLE;

    std::unordered_map<world::ChunkCoord, Entry, world::ChunkCoordHash> m_chunks;
    std::array<std::uint32_t, 30> m_cullPush{}; // CullPush z prepare (dla generateClusterInstances)
    bool m_pending = false; // komorki wybrane, czeka generateClusterInstances
    TreeRenderStats m_stats, m_lastStats;
    std::uint32_t m_seed = 0;
};

} // namespace kaput
