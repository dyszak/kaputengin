#pragma once

#include "kaput/geometry/ClusterMesh.h"
#include "kaput/geometry/VoxelMesh.h"
#include "kaput/render/Renderer.h"
#include "kaput/render/VirtualShadowMap.h"
#include "kaput/world/WorldTypes.h"

#include <array>
#include <cstdint>
#include <functional>
#include <glm/gtc/quaternion.hpp>
#include <vector>

namespace kaput {

// Instancja zasobu klastrowego (pozycja swiata w double; na GPU wzgledem floating origin).
struct ClusterInstance {
    world::WorldPos position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};      // w osiach zasobu (Party: rozmiar; niejednorodna - bledy LOD mnozone przez anizotropie)
    std::uint32_t mesh = 0;     // ClusterRenderer::addMesh
    glm::vec3 params{0.0f};     // material (drzewa: x gatunek, y odcien 0..1, z ziarno lisci; matowy: kolor rgb)
    float drawDistance = 0.0f;  // odleglosc rysowania (m; ani kadr, ani cienie), 0 = bez limitu
    bool smallObjectCulling = false; // odrzucanie malych na ekranie (ClusterParams::minObjectSize)
    std::uint32_t material = 0;  // 1..63: przebieg materialu uzytkownika (drawMaterialPass; bez odrzucania Hi-Z
                                 // w 1. przebiegu - drugi rysuje bezposrednio wbudowanym materialem), 0 = wbudowany
    // 1.8c: ruch od poprzedniej klatki - wektory ruchu z bufora widocznosci (renderVelocity), bez odrzucania Hi-Z
    // w 1. przebiegu. Poprzednia transformacja; skala jak biezaca.
    bool moving = false;
    world::WorldPos prevPosition{0.0};
    glm::quat prevRotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 prevScale{1.0f};
    // 1.8d: blok parametrow materialu tylko dla tej instancji (drawMaterialPass: paramBlocks + (n - 1) * 256 B),
    // 0 = parametry materialu (set 1).
    std::uint32_t paramBlock = 0;
    // 1.9c: drzewo na wietrze - wierzcholki z danymi TreeVertex::wind (geometry::buildTreeClusterMesh) ugina wiatr
    // (FrameUniforms::windParams, common/cluster_wind.glsl); sfery odrzucania powiekszone o wychylenie, wektory ruchu.
    bool wind = false;

    friend bool operator==(const ClusterInstance&, const ClusterInstance&) = default;
};

struct ClusterParams {
    float errorPixels = 1.0f;   // prog bledu ciecia hierarchii (px przy biezacej wysokosci obrazu)
    float shadowDistance = 0.0f; // zasieg cieni (m), 0 = bez cieni
    float shadowError = 1.0f;    // prog bledu ciecia cieni (teksele mapy cieni kaskady; nigdy drobniej niz kamera)
    float foliageShadowError = 1.0f; // mnoznik shadowError dla zasobow z liscmi (addMesh foliage)
    bool visibilityBuffer = true; // 1.7c: bufor widocznosci + cieniowanie raz na piksel (wymaga atomikow 64-bit)
    bool softwareRaster = true;   // 1.7d: male klastry rasteryzowane compute'em (tylko z buforem widocznosci)
    float minObjectSize = 0.0f;   // 1.8: odrzucanie malych instancji (ClusterInstance::smallObjectCulling), ulamek
                                  // wysokosci ekranu jak GraphicsSettings::minObjectSize; 0 = wylaczone
    bool voxels = true;           // 1.10: dalekie instancje zasobow z wokselami - woksele zamiast trojkatow w kadrze
                                  // (tylko z buforem widocznosci)
    float voxelPixels = 1.0f;     // prog: woksel na ekranie <= tyle px (poziom o najwiekszych takich wokselach)
    std::uint32_t voxelMinLevel = 2; // najdrobniejszy poziom wokseli - przejscie dopiero, gdy ten poziom spelnia prog
                                     // (blizej woksele zaslonietych drzew kosztuja wiecej niz trojkaty)
    std::uint32_t voxelNearLevel = 2;   // jw. dla drzew odslonietych wg Hi-Z poprzedniej klatki (1.10c); >= voxelMinLevel = bez
    std::uint32_t voxelNearVisible = 4; // odsloniete = co najmniej tyle z 8 oktantow pudelka wokseli
    VkDeviceAddress forestProxies = 0;  // 1.11: lista chunkow dalekiego lasu (TreeRenderer::proxyChunks), 0 = bez
};

struct ClusterRenderStats {
    std::size_t meshes = 0, instances = 0;
    // Z GPU (z opoznieniem kilku klatek):
    std::size_t uploadedInstances = 0; // instancje wyslane na GPU w tej klatce (tylko zmienione)
    std::size_t visibleInstances = 0; // instancje w kadrze lub cieniach
    std::size_t nodes = 0;            // odwiedzone wezly BVH grup
    std::size_t clusters = 0;         // klastry rysowane w kadrze (oba przebiegi)
    std::size_t triangles = 0;        // ich trojkaty
    std::size_t shadowClusters = 0;   // klastry w cieniach
    std::size_t shadowTriangles = 0;  // trojkaty we wszystkich kaskadach
    std::size_t softwareClusters = 0; // klastry z rastra programowego (czesc clusters)
    std::size_t occluded = 0;         // klastry zasloniete (Hi-Z, po przebiegu 2)
    std::size_t tiles = 0;            // kafle 16 x 16 cieniowane z bufora widocznosci
    bool visibilityBuffer = false;    // bufor widocznosci aktywny w tej klatce
    std::size_t generatedInstances = 0; // instancje z generatora GPU (las, 1.9b)
    std::size_t voxelInstances = 0;   // 1.10: instancje rysowane wokselami (kadr)
    std::size_t voxelPixels = 0;      // piksele ich prostokatow (promienie, wpisy po 32)
    std::size_t proxyNodes = 0;       // 1.11: wezly dalekiego lasu w kadrze (bez instancji)
    std::size_t proxyPixels = 0;      // ich promienie
    // Przepelnione listy (bity): 1 kolejka wezlow, 2 klastry kadru, 4 klastry cieni, 8 zasloniete, 16 instancje
    // generatora, 32 wpisy wokseli (instancja zostaje przy trojkatach). Co wypada, zalezy od kolejnosci watkow -
    // przepelnienie = miganie.
    std::uint32_t overflow = 0;
};

// Wirtualna geometria (ROADMAP 1.7b): zasoby klastrowe (geometry::ClusterMesh) w jednej puli na GPU, instancje
// w buforze; cluster_cull.comp co klatke wybiera ciecie hierarchii LOD (blad < errorPixels), odrzuca klastry
// (kadr, stozek normalnych, Hi-Z w dwoch przebiegach) i rysuje je sprzetowo jednym poleceniem posrednim
// (cluster.vert: instancja = klaster, bez bufora indeksow). 1.7c: zamiast rysowania z cieniowaniem - bufor
// widocznosci (cluster_vis.frag: atomicMax glebia|trojkat), kafle z klastrami (cluster_classify.comp) i jedno
// cieniowanie na piksel w przebiegu glownym (cluster_resolve: atrybuty odtworzone z trojkata). Dane CPU (siatki, instancje) zostaja - po utracie
// urzadzenia pula powstaje od nowa.
class ClusterRenderer {
public:
    explicit ClusterRenderer(Renderer& renderer);
    ~ClusterRenderer();
    ClusterRenderer(const ClusterRenderer&) = delete;
    ClusterRenderer& operator=(const ClusterRenderer&) = delete;

    // Zasob (siatka z hierarchia); backfaceCulling = siatka jednostronna (odrzucanie stozkiem normalnych).
    // foliage: zasob z liscmi (drzewa geometryczne) - w cieniach grubsze ciecie (ClusterParams::foliageShadowError).
    // voxels (1.10, geometry::buildVoxelMesh): woksele zasobu dla daleka (puste = zawsze trojkaty).
    std::uint32_t addMesh(geometry::ClusterMesh mesh, bool backfaceCulling = true, bool foliage = false,
                          geometry::VoxelMesh voxels = {});
    // Instancje w slotach (1.8): bufor GPU dostaje tylko zmienione sloty (calosc po przesunieciu floating origin
    // albo przy wielu zmianach). Usuniety slot jest ukryty i wraca do puli.
    using InstanceId = std::uint32_t;
    static constexpr InstanceId kNoInstance = 0xFFFFFFFFu;
    InstanceId createInstance(const ClusterInstance& instance);
    void updateInstance(InstanceId id, const ClusterInstance& instance);
    void destroyInstance(InstanceId id);
    void clearInstances();
    [[nodiscard]] std::size_t instanceCount() const { return m_live; }
    // 1.9b: instancje liczone na GPU (las bez danych instancji). Generator dziala w prepare po wyslaniu instancji
    // CPU, przed etapem 0 wyboru: pisze ClusterInstance (i ClusterInstanceExtra) od indeksu base, najwyzej capacity,
    // licznik w naglowku generated: {grupy po 64, 1, 1, liczba} (atomicAdd + atomicMax jak kolejki). Statyczne
    // instancje bez materialu (wektory ruchu tylko z kamery). capacity = 0 / pusty generator - wylaczone.
    struct GeneratedInstances {
        VkDeviceAddress instances = 0, extras = 0, header = 0;
        std::uint32_t base = 0, capacity = 0;
        VkDeviceAddress state = 0; // 1.11: ClusterState - lista wpisow wokseli przyjmuje daleki las; 0 = nie rysuj go
    };
    using InstanceGenerator = std::function<void(VkCommandBuffer, const GeneratedInstances&)>;
    void setInstanceGenerator(std::uint32_t capacity, InstanceGenerator generator);
    // Podglad: 0 = material, 1 = kolor klastra, 2 = kolor poziomu hierarchii, 3 = raster (programowy czerwony,
    // sprzetowy niebieski), 4 = trojkaty, 5 = overdraw (fragmenty na piksel; tylko z buforem widocznosci).
    void setDebugView(int mode) { m_debugView = mode; }
    // Prog rastra programowego: promien sfery klastra na ekranie (px); mniejsze klastry - compute.
    void setSoftwareRasterPixels(float px) { m_softwarePixels = px; }
    [[nodiscard]] float softwareRasterPixels() const { return m_softwarePixels; }
    [[nodiscard]] int debugView() const { return m_debugView; }

    // Poza przebiegami (przed cieniami), po setFrameUniforms. proj = projection[1][1], screenHeight = wysokosc
    // obrazu sceny (px). occlusion: przebieg 1 z piramida Hi-Z poprzedniej klatki - wtedy cullOccluded
    // (Renderer::setOcclusionPass) i renderOccluded po beginTransparentPass.
    void prepare(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const world::WorldPos& camera, float proj,
                 float znear, float screenHeight, const ClusterParams& params, bool occlusion);
    // Po prepare, poza przebiegami: bufor widocznosci (rozmiar = obraz sceny) + klasyfikacja kafli; bez niego
    // (wylaczony / brak atomikow 64-bit) render rysuje klastry bezposrednio.
    void rasterize(VkCommandBuffer cmd);
    void renderShadow(VkCommandBuffer cmd, std::uint32_t cascade);
    // 1.12: klastry w rysowanych stronach wirtualnej mapy cieni (Renderer::beginShadowPages) - wybor w prepare, gdy
    // FrameUniforms::shadowParams.x = 2 (VirtualShadowMap::prepare wczesniej w klatce).
    void renderShadowPages(VkCommandBuffer cmd);
    // Zmiany instancji od poprzedniego odbioru (stare i nowe obrysy) i wersja puli zasobow - do uniewaznienia stron.
    [[nodiscard]] ShadowDirtyBoxes& shadowDirty() { return m_shadowDirty; }
    [[nodiscard]] std::uint64_t poolVersion() const { return m_poolVersion; }
    void render(VkCommandBuffer cmd);
    // 1.8b: materialy uzytkownika z bufora widocznosci. W przebiegu glownym po render(): dla kazdego numeru
    // materialu (ClusterInstance::material) pipeline materialu (wierzcholki cluster_resolve.vert, fragment
    // z kaput/shader - wariant klastrowy), set 1 materialu, potem drawMaterialPass - kafle z jego pikselami.
    // layout: push constants zgodne z ResolvePush (96 B, wierzcholki + fragment). Nieaktywne bez bufora
    // widocznosci i przy podgladzie (wtedy wszystko cieniuje render()).
    [[nodiscard]] bool materialPassActive() const;
    // paramBlocks: bufor blokow parametrow instancji (ClusterInstance::paramBlock), kParamBlockSize B na blok.
    void drawMaterialPass(VkCommandBuffer cmd, VkPipelineLayout layout, std::uint32_t material,
                          VkDeviceAddress paramBlocks = 0);
    static constexpr std::uint32_t kResolvePushSize = 112;
    static constexpr std::uint32_t kParamBlockSize = 256; // common/cluster.glsl: kClusterParamBlockSize
    // 1.8c: wektory ruchu ruchomych instancji (ClusterInstance::moving) w przebiegu ruchu (Renderer::setVelocityPass),
    // po kaflach z buforem widocznosci. velocityCapable: bufor widocznosci zadany (przed prepare) - bez niego ruchome
    // obiekty rysuj klasycznie.
    [[nodiscard]] bool velocityCapable() const;
    [[nodiscard]] bool hasMoving() const { return m_moving > 0; }
    // Instancje na wietrze (ClusterInstance::wind albo generator - las): wektory ruchu przy wietrze > 0.
    [[nodiscard]] bool hasWind() const { return m_windy > 0 || m_generatedCapacity > 0; }
    void renderVelocity(VkCommandBuffer cmd);
    void cullOccluded(VkCommandBuffer cmd);
    void renderOccluded(VkCommandBuffer cmd);
    [[nodiscard]] bool active() const { return m_ready; }
    // Czy instancje beda narysowane w tej klatce (pipeline'y i pula zasobow na GPU) - przed prepare.
    [[nodiscard]] bool canDraw() const;
    [[nodiscard]] bool occlusionActive() const { return m_ready && m_occlusion; }
    [[nodiscard]] const ClusterRenderStats& stats() const { return m_stats; }

    // Pojemnosci list (wpisy): kolejka wezlow, klastry kadru, cieni (na kaskade), zasloniete.
    // Pojemnosci list (wpisy po 8 B). Przepelnienie = klastry wypadaja losowo co klatke (miganie), stad zapas:
    // gesty las (gestosc 2, Epicka, z bliska) to ~170 tys. klastrow kadru i ~270 tys. w kaskadach (1.9c).
    static constexpr std::uint32_t kQueueCapacity = 1u << 18;
    static constexpr std::uint32_t kDrawCapacity = 1u << 20;   // polowa raster sprzetowy, polowa programowy (4K nad lasem: 370-500 tys.)
    static constexpr std::uint32_t kShadowCapacity = 1u << 18; // na kaskade (polowa strona slonca, polowa reszta)
    static constexpr std::uint32_t kOccludedCapacity = 1u << 18;
    static constexpr std::uint32_t kVoxelCapacity = 1u << 20; // wpisy wokseli (32 piksele dalekiej instancji kazdy)
    static constexpr std::uint32_t kStages = 24; // common/cluster.glsl: kClusterStages

private:
    struct Mesh {
        geometry::ClusterMesh data;
        geometry::VoxelMesh voxels;
        bool backface = true;
        bool foliage = false;
        std::uint32_t height = 1; // wysokosc BVH grup (etapy przejscia)
    };

    void rebuildPool();
    void createPipelines();
    void destroyPipelines();
    void draw(VkCommandBuffer cmd, std::uint32_t list, float cascade, VkPipeline pipeline);
    void resolve(VkCommandBuffer cmd);
    void drawResolve(VkCommandBuffer cmd, VkPipelineLayout layout, std::uint32_t material, VkDeviceAddress paramBlocks = 0);
    void copyStats(VkCommandBuffer cmd);
    std::uint32_t itemBase(std::uint32_t list) const;

    Renderer& m_renderer;
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;
    std::vector<Mesh> m_meshes;
    void markDirty(InstanceId id);
    void addShadowDirty(const ClusterInstance& instance);
    ShadowDirtyBoxes m_shadowDirty;
    std::uint64_t m_poolVersion = 0;

    std::vector<ClusterInstance> m_instances; // sloty (takze wolne)
    std::vector<std::uint8_t> m_alive;
    std::vector<InstanceId> m_free;
    std::size_t m_live = 0;
    std::size_t m_moving = 0; // zywe instancje z ClusterInstance::moving
    std::size_t m_windy = 0;  // zywe instancje z ClusterInstance::wind
    std::array<std::vector<InstanceId>, Renderer::kFramesInFlight> m_dirty{}; // zmienione sloty na bufor klatki
    std::array<bool, Renderer::kFramesInFlight> m_fullUpload{};
    std::array<world::WorldPos, Renderer::kFramesInFlight> m_uploadOrigin{};
    bool m_poolDirty = false;
    std::uint64_t m_poolFrame = 0; // klatka wyslania puli (gotowa od nastepnej)
    std::uint32_t m_stages = 0;
    GpuBuffer m_vertices, m_indices, m_triangles, m_clusters, m_groups, m_nodes, m_assets, m_state;
    GpuBuffer m_voxelPool; // 1.10: woksele wszystkich zasobow (common/cluster.glsl: VoxelPool), pusty = bez wokseli
    GpuBuffer m_vis, m_tiles; // bufor widocznosci (8 B / piksel), kafle (polecenie + lista)
    VkExtent2D m_visExtent{};
    // Instancje na GPU: jeden bufor (instancje CPU [0, m_cpuCapacity), generowane za nimi, potem Extra), kopie
    // zmienionych slotow z bufora posredniego klatki (mapowany, tylko instancje CPU).
    GpuBuffer m_instanceBuffer;
    std::uint32_t m_cpuCapacity = 0, m_totalCapacity = 0;
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_instanceStaging{};
    std::array<void*, Renderer::kFramesInFlight> m_instanceMapped{};
    std::array<std::uint32_t, Renderer::kFramesInFlight> m_instanceCapacity{};
    InstanceGenerator m_generator;
    std::uint32_t m_generatedCapacity = 0;
    bool m_generated = false; // generator wywolany w tej klatce
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_readback{};
    std::array<void*, Renderer::kFramesInFlight> m_readbackMapped{};
    std::array<bool, Renderer::kFramesInFlight> m_readbackValid{};
    std::array<bool, Renderer::kFramesInFlight> m_tilesReadback{};

    VkPipelineLayout m_layout = VK_NULL_HANDLE, m_cullLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_classifyLayout = VK_NULL_HANDLE, m_resolveLayout = VK_NULL_HANDLE, m_rasterLayout = VK_NULL_HANDLE;
    VkPipeline m_rasterPipeline = VK_NULL_HANDLE; // raster programowy (compute, nie zalezy od MSAA)
    VkPipelineLayout m_voxelLayout = VK_NULL_HANDLE;
    VkPipeline m_voxelPipeline = VK_NULL_HANDLE;  // raymarching cegielek wokseli (1.10)
    VkPipeline m_cull = VK_NULL_HANDLE, m_pipeline = VK_NULL_HANDLE, m_shadowPipeline = VK_NULL_HANDLE;
    VkPipeline m_pagePipeline = VK_NULL_HANDLE; // strony wirtualnej mapy cieni
    VkPipeline m_visPipeline = VK_NULL_HANDLE, m_classify = VK_NULL_HANDLE, m_resolvePipeline = VK_NULL_HANDLE;
    VkPipeline m_velocityPipeline = VK_NULL_HANDLE;

    std::array<std::uint32_t, 32> m_cullPush{}; // CullPush z prepare (przebieg 2)
    VkDeviceAddress m_frameInstances = 0, m_frameExtras = 0;
    bool m_ready = false, m_occlusion = false, m_shadows = false;
    bool m_wantVisibility = false, m_visibility = false; // prepare: zadany; rasterize: aktywny w tej klatce
    bool m_software = false; // prepare: male klastry na liscie rastra programowego
    bool m_voxels = false;   // prepare: dalekie instancje wokselami (rasterize musi wykonac raymarching)
    bool m_proxies = false;  // prepare: daleki las na tej samej liscie wpisow (1.11)
    float m_softwarePixels = 32.0f; // dobrany pomiarem (PERFORMANCE.md, 1.11b); promien, trojkat <= kMaxSpan 64 px
    int m_debugView = 0;
    ClusterRenderStats m_stats, m_lastStats;
};

} // namespace kaput
