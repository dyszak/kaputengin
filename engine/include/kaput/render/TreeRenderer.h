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
    float distance = 1500.0f;      // zasieg drzew (m; dalej nic), 0 = bez drzew
    float detail = 1.0f;           // mnoznik odleglosci poziomow szczegolowosci
    float density = 1.0f;          // gestosc lasu (scena; 0 = bez drzew)
    float wind = 0.4f;             // wiatr 0..1 (scena)
    float shadowDistance = 0.0f;   // zasieg cieni drzew (m), 0 = bez cieni
    bool clusters = false;         // 1.9b: drzewa geometryczne jako instancje klastrowe (setClusterKinds,
                                   // generateClusterInstances); bez wlasnych przebiegow rysowania
};

// Rodzaj drzewa geometrycznego (geometry::kTreeGeometryKinds, kolejnosc world::TreeInstance::geoKind) w
// ClusterRenderer: zasob, sfera siatki (uklad siatki), mnoznik zasiegu, numer gatunku dla shaderow.
struct ClusterTreeKind {
    std::uint32_t mesh = 0;
    glm::vec4 sphere{0.0f};
    float distanceScale = 1.0f;
    float species = 0.0f;  // ClusterInstance::params.x
    float top = 0.0f;      // najwyzszy punkt (m, skala 1)
    float halfWidth = 0.0f; // promien korony w poziomie (m, skala 1)
};

struct TreeRenderStats {
    std::size_t chunks = 0;  // chunki z lasem w zasiegu
    std::size_t trees = 0;   // kandydaci w tych chunkach (miejsca na drzewo, przed lasem, gestoscia i kadrem)
    // Z GPU (z opoznieniem kilku klatek):
    std::size_t cells = 0;       // komorki lasu do przetworzenia (kadr i/lub cienie)
    std::size_t hiddenCells = 0; // komorki z drzewami zaslonietymi w piramidzie Hi-Z poprzedniej klatki
    std::size_t present = 0;     // drzewa i krzewy w tych komorkach
    std::size_t visible = 0;     // drzewa rysowane w kadrze
    std::size_t occluded = 0;    // drzewa w kadrze odrzucone jako zasloniete (Hi-Z, po drugim przebiegu)
};

// Drzewa i krzewy (GPU-driven, bez danych instancji z CPU): z chunka bierze tylko siatke lasu (world::forestGrid,
// co 32 m) i wysokosci komorek; co klatke tree_cull.comp hierarchicznie: komorki lasu 32 x 32 m (odleglosc, kadr,
// Hi-Z, kaskady cieni) -> drzewa widocznych komorek liczone z ziarna (common/forest.glsl = world::placeTree) ->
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

    // Chunk z siatka lasu (ChunkMeshData::forest), potem setTerrain z adresem jego wierzcholkow na GPU
    // (TerrainRenderer; drzewa stoja na tej siatce).
    void onChunkReady(const world::ChunkMeshData& mesh);
    void setTerrain(world::ChunkCoord coord, VkDeviceAddress vertices, int resolution);
    void setSeed(std::uint32_t seed) { m_seed = seed; } // world::forestSeed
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

    // 1.9b: las w wirtualnej geometrii. setClusterKinds - zasoby drzew geometrycznych dodane do ClusterRenderer
    // (puste = brak). Z TreeParams::clusters prepare wybiera tylko komorki (bez Hi-Z - odrzucanie zaslonietych
    // robi ClusterRenderer na klastrach), a generateClusterInstances (generator ClusterRenderer, w jego prepare)
    // liczy drzewa komorek i pisze instancje klastrowe drzew w kadrze lub w cieniach.
    void setClusterKinds(std::span<const ClusterTreeKind> kinds);
    [[nodiscard]] bool hasClusterKinds() const { return m_clusterKinds.buffer != VK_NULL_HANDLE; }
    void generateClusterInstances(VkCommandBuffer cmd, const ClusterRenderer::GeneratedInstances& target);
    static constexpr std::uint32_t kClusterInstanceCapacity = 1u << 17;

private:
    struct Entry {
        GpuBuffer data; // siatka lasu ((cells+1)^2 vec4), potem wysokosci komorek (cells^2 vec4)
        world::WorldPos origin;
        world::ChunkCoord coord;
        std::uint32_t cells = 0;
        VkDeviceAddress terrainVertices = 0;
        int terrainResolution = 0;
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
    void copyStats(VkCommandBuffer cmd, VkPipelineStageFlags2 after);

    Renderer& m_renderer;
    double m_chunkSize;
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;

    GpuBuffer m_vertices, m_indices, m_kinds;
    GpuBuffer m_clusterKinds; // tree_cull.comp: ClusterTreeKinds
    float m_clusterTop = 0.0f, m_clusterCrown = 0.0f;
    bool m_clusterPending = false; // komorki wybrane w trybie klastrowym, czeka generateClusterInstances
    std::vector<Range> m_ranges; // rodzaj * 2 + lod; na koncu czworokat impostora
    std::vector<KindInfo> m_kindData;
    GpuBuffer m_draws, m_commands, m_state; // m_state: listy komorek (tree_cull.comp: CullState)
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_chunkList{};
    std::array<void*, Renderer::kFramesInFlight> m_chunkListMapped{};
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_readback{}; // stan i polecenia (statystyki)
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
    TreeRenderStats m_stats, m_lastStats;
    std::uint32_t m_seed = 0;
    float m_maxTreeTop = 0.0f, m_maxCrown = 0.0f; // obrys komorek: najwyzsze drzewo, najszersza korona (m)
};

} // namespace kaput
