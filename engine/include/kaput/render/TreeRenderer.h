#pragma once

#include "kaput/geometry/CanopyMap.h"
#include "kaput/render/ClusterRenderer.h"
#include "kaput/render/Renderer.h"
#include "kaput/render/VirtualShadowMap.h"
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
    // Daleki las bez instancji (1.11): od tej odleglosci (m) wystarczaja kolumny koron 2 m (world::ForestProxyRule::
    // switchDistance), 0 = wylaczony; wymaga bufora widocznosci ClusterRenderer.
    float proxySwitch = 0.0f;
    // Cien lasu w grubych stronach wirtualnej mapy cieni z kolumn koron (1.12b): kolumny maja wtedy takze chunki przy kamerze,
    // a columnSwitch (jak proxySwitch, zawsze > 0) wybiera ich najdrobniejszy poziom.
    // shadowLevel: od tego poziomu stron (vsm::kLevels = bez).
    std::uint32_t shadowLevel = vsm::kLevels;
    float columnSwitch = 0.0f;
    float proxyReach = 1e9f;     // koniec dalekiego lasu (m) - dalej wszystko zakrywa mgla
    bool occlusion = false;      // piramida Hi-Z poprzedniej klatki wazna (przebieg 1; potem cullOccluded)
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
    // Daleki las (1.11):
    std::size_t proxyChunks = 0; // chunki z gotowymi kolumnami
    std::size_t proxyBytes = 0;  // ich pamiec na GPU
    std::size_t proxyBakes = 0;  // wypieczone w tej klatce
};

// Las swiata w wirtualnej geometrii (1.9b/1.9c), bez danych instancji z CPU: z chunka bierze tylko siatke lasu
// (world::forestGrid, co 32 m) i wysokosci komorek. Co klatke tree_cull.comp: etap 0 (prepare) - komorki lasu
// 32 x 32 m w zasiegu, kadrze lub kaskadach cieni; etap 3 (generateClusterInstances - generator
// ClusterRenderer, w jego prepare) - drzewa komorek liczone z ziarna (common/forest.glsl = world::placeTree) ->
// instancje klastrowe drzew geometrycznych (setClusterKinds). Reszta (hierarchia LOD, Hi-Z, cienie, wiatr,
// wektory ruchu) to zwykly potok klastrow.
// Najdalszy las (1.11, world/ForestProxy.h) nie ma instancji: kolumny koron chunka wypiekane na GPU z tych samych
// regul rozmieszczenia (forest_proxy_bake.comp, tylko po zmianie), wezly kolumn w kadrze trafiaja na liste wokseli
// ClusterRenderer (etap 4 tree_cull.comp).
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

    // Korony gatunkow z gory (kolejnosc jak setClusterKinds) - zrodlo wypiekania dalekiego lasu.
    void setCanopyMaps(std::span<const geometry::CanopyMap> maps);
    // Lista chunkow dalekiego lasu tej klatki (ClusterParams::forestProxies), 0 = brak. Po prepare.
    [[nodiscard]] VkDeviceAddress proxyChunks() const { return m_proxyActive ? m_proxyList : 0; }
    // Przebieg 2 Hi-Z (Renderer::setOcclusionPass) i rysowanie wezlow odslonietych w tej klatce (po beginTransparentPass).
    void cullOccluded(VkCommandBuffer cmd);
    void renderOccluded(VkCommandBuffer cmd);

    // Cien lasu w grubych stronach (1.12b): wybor wezlow kolumn dla rysowanych stron (compute, po prepare i
    // VirtualShadowMap::prepare) i rysowanie w przebiegu Renderer::beginShadowPages.
    void prepareShadowPages(VkCommandBuffer cmd);
    void renderShadowPages(VkCommandBuffer cmd);
    [[nodiscard]] bool canCastColumns() const; // kolumny moga powstac (mapy koron, rozmiar chunka, potok stron)
    // Chunki, ktorych kolumny sie zmienily (nowe, usuniete, inny poziom) - tylko grube poziomy stron.
    [[nodiscard]] ShadowDirtyBoxes& shadowDirty() { return m_shadowDirty; }

    // Najwyzsze drzewo i najszersza korona (m) - obrys lasu nad chunkiem (uniewaznianie stron cieni).
    [[nodiscard]] float highestTree() const { return m_clusterTop; }
    [[nodiscard]] float widestCrown() const { return m_clusterCrown; }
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
        glm::vec2 heights{0.0f};      // zakres wysokosci siatki chunka (m od naroznika)
        std::uint32_t version = 0;    // siatka terenu / lasu (kolejne wczytania)
        // Daleki las: zostaje po zmianie LOD terenu do nastepnego wypieczenia.
        std::uint64_t mask = 0;       // world::forestProxyCells
        GpuBuffer proxy;              // common/cluster.glsl: ForestProxyData
        VkDeviceSize proxyBytes = 0;
        int finest = 3;               // najdrobniejszy poziom w proxy (3 = brak)
        std::uint32_t bakedVersion = 0;
        float bakedDensity = 0.0f;
        std::uint32_t bakedMaps = 0;
    };
    struct Item { // chunk na liscie klatki
        Entry* entry;
        double distance; // w poziomie (m)
        int wanted;      // potrzebny najdrobniejszy poziom, 3 = proxy niepotrzebne
    };

    void copyStats(VkCommandBuffer cmd);
    void createProxyPipeline();
    void destroyProxy(Entry& e);
    void columnsChanged(const Entry& e, std::uint32_t maxLevel);
    [[nodiscard]] int wantedProxyLevel(const Entry& e, double nearest, double farthest, const TreeParams& params) const;
    void bakeProxies(VkCommandBuffer cmd, const std::vector<std::pair<Entry*, std::uint32_t>>& bakes, float density);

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

    // Daleki las (1.11).
    GpuBuffer m_canopy;  // forest_proxy_bake.comp: CanopyKinds
    std::uint32_t m_canopyVersion = 0;
    GpuBuffer m_scratch; // kolumny 2 m wypiekanych chunkow (kBakesPerFrame)
    VkPipelineLayout m_bakeLayout = VK_NULL_HANDLE, m_proxyLayout = VK_NULL_HANDLE;
    VkPipeline m_bake = VK_NULL_HANDLE, m_proxyPipeline = VK_NULL_HANDLE; // m_proxyPipeline: przebieg 2 (zalezy od MSAA)
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;
    VkDeviceAddress m_proxyList = 0;
    bool m_proxyActive = false, m_proxySecond = false, m_hadProxies = false;
    GpuBuffer m_pageList; // pary (wezel, strona cieni) - common/cluster.glsl: ForestPageList
    VkPipeline m_pagePipeline = VK_NULL_HANDLE;
    std::uint32_t m_shadowLevel = vsm::kLevels;
    bool m_columnsActive = false, m_pagesReady = false;
    ShadowDirtyBoxes m_shadowDirty;
    std::vector<Item> m_items;
    std::uint32_t m_version = 0;
    std::uint32_t m_listCount = 0;

    std::unordered_map<world::ChunkCoord, Entry, world::ChunkCoordHash> m_chunks;
    std::array<std::uint32_t, 30> m_cullPush{}; // CullPush z prepare (dla generateClusterInstances)
    bool m_pending = false; // komorki wybrane, czeka generateClusterInstances
    TreeRenderStats m_stats, m_lastStats;
    std::uint32_t m_seed = 0;
};

} // namespace kaput
