#pragma once

#include "kaput/render/Renderer.h"
#include "kaput/world/TreeInstance.h"
#include "kaput/world/WorldTypes.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace kaput {

struct TreeParams {
    float distance = 1500.0f;      // zasieg drzew (m; dalej nic), 0 = bez drzew
    float detail = 1.0f;           // mnoznik odleglosci poziomow szczegolowosci
    float density = 1.0f;          // gestosc lasu (scena; 0 = bez drzew)
    float wind = 0.4f;             // wiatr 0..1 (scena)
    float shadowDistance = 0.0f;   // zasieg cieni drzew (m), 0 = bez cieni
};

struct TreeRenderStats {
    std::size_t chunks = 0;  // chunki z drzewami w zasiegu
    std::size_t trees = 0;   // kandydaci w tych chunkach (przed gestoscia i kadrem)
    std::size_t occlusionCandidates = 0; // Hi-Z: drzewa w kadrze zasloniete w poprzedniej klatce (klatka wczesniej)
    std::size_t occluded = 0;            // Hi-Z: z nich wciaz zasloniete - nie rysowane
};

// Drzewa i krzewy (GPU-driven, jak trawa): rozmieszczenie z chunkow (world::placeTrees w watkach WorldStreamer),
// bufory instancji per chunk; co klatke tree_cull.comp wybiera widoczne drzewa i poziom szczegolowosci:
//   pelna siatka (do lod0) -> uproszczona (do lod1) -> impostor (czworokat z atlasu, do zasiegu),
// z przejsciami ditherem; osobne kubelki dla kazdej kaskady cieni. Atlas impostorow (8 kierunkow na rodzaj,
// kolor + normalne) jest przechwytywany na GPU w pierwszej klatce - po utracie urzadzenia powstaje od nowa
// z siatek (CPU). Wiatr w koronach: common/tree.glsl (te same powiewy, co trawa).
class TreeRenderer {
public:
    static constexpr float kLod0Distance = 50.0f;  // m (x detail)
    static constexpr float kLod1Distance = 170.0f; // m (x detail)

    TreeRenderer(Renderer& renderer, double chunkSize = world::kDefaultChunkSize);
    ~TreeRenderer();

    TreeRenderer(const TreeRenderer&) = delete;
    TreeRenderer& operator=(const TreeRenderer&) = delete;

    void onChunkReady(world::ChunkCoord coord, const std::vector<world::TreeInstance>& trees);
    void onChunkUnloaded(world::ChunkCoord coord);
    void clear();

    // Poza przebiegami (przed cieniami), po setFrameUniforms: atlas impostorow (raz) i wybor drzew (compute).
    // occlusion: pierwszy przebieg odrzucania zaslonietych z piramida Hi-Z poprzedniej klatki
    // (Renderer::hizHistoryValid); wtedy w tej klatce trzeba wywolac cullOccluded i renderOccluded.
    void prepare(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const world::WorldPos& camera,
                 const TreeParams& params, bool occlusion = false);
    void renderShadow(VkCommandBuffer cmd, std::uint32_t cascade);
    void render(VkCommandBuffer cmd);         // przebieg sceny (siatki + impostory)
    // Drugi przebieg (Renderer::setOcclusionPass, po zbudowaniu piramidy tej klatki): kandydaci zasloniecia
    // sprawdzani z biezaca piramida; renderOccluded rysuje odsloniete (po beginTransparentPass, przed woda).
    void cullOccluded(VkCommandBuffer cmd);
    void renderOccluded(VkCommandBuffer cmd);
    [[nodiscard]] bool occlusionActive() const { return m_ready && m_occlusion; }
    void renderVelocity(VkCommandBuffer cmd); // przebieg ruchu (siatki na wietrze)
    [[nodiscard]] bool active() const { return m_ready; }
    [[nodiscard]] const TreeRenderStats& stats() const { return m_stats; }

private:
    struct Entry {
        GpuBuffer instances;
        std::uint32_t count = 0;
        world::WorldPos origin;
        float minY = 0.0f, maxY = 0.0f;
    };
    struct Range {
        std::uint32_t firstIndex = 0, indexCount = 0;
        std::int32_t vertexOffset = 0;
    };
    struct KindInfo { // common/tree.glsl: TreeKind
        glm::vec4 size, info;
    };
    struct AtlasImage {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        VkImageView view = VK_NULL_HANDLE;                 // 2D array, wszystkie mipy (shadery)
        std::vector<VkImageView> layerViews;               // mip 0 jednej warstwy (przechwytywanie)
    };

    void createMeshes();
    void createAtlas();
    void destroyAtlas(AtlasImage& a);
    void createPipelines();
    void destroyPipelines();
    void capture(VkCommandBuffer cmd);
    void drawBuckets(VkCommandBuffer cmd, std::uint32_t first, std::uint32_t count, float cascade);
    void bindDraw(VkCommandBuffer cmd, VkPipeline pipeline, bool atlas);

    Renderer& m_renderer;
    double m_chunkSize;
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;

    GpuBuffer m_vertices, m_indices, m_kinds;
    std::vector<Range> m_ranges; // rodzaj * 2 + lod; na koncu czworokat impostora
    std::vector<KindInfo> m_kindData;
    GpuBuffer m_draws, m_commands, m_candidates;
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_chunkList{};
    std::array<void*, Renderer::kFramesInFlight> m_chunkListMapped{};
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_readback{}; // naglowek kandydatow (statystyki)
    std::array<void*, Renderer::kFramesInFlight> m_readbackMapped{};
    std::array<bool, Renderer::kFramesInFlight> m_readbackValid{};

    AtlasImage m_color, m_normal;
    VkImage m_captureDepth = VK_NULL_HANDLE;
    VmaAllocation m_captureDepthAlloc = nullptr;
    VkImageView m_captureDepthView = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;
    bool m_captured = false;

    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipelineLayout m_cullLayout = VK_NULL_HANDLE;
    VkPipeline m_cull = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE, m_impostorPipeline = VK_NULL_HANDLE, m_shadowPipeline = VK_NULL_HANDLE,
               m_velocityPipeline = VK_NULL_HANDLE, m_capturePipeline = VK_NULL_HANDLE;

    std::unordered_map<world::ChunkCoord, Entry, world::ChunkCoordHash> m_chunks;
    TreeParams m_params;
    glm::vec4 m_tile{0.0f};
    bool m_ready = false;
    bool m_occlusion = false; // przebieg 1 Hi-Z w tej klatce (czekaja kandydaci)
    std::array<std::uint32_t, 30> m_cullPush{}; // CullPush z prepare (dla przebiegu 2)
    TreeRenderStats m_stats;
};

} // namespace kaput
