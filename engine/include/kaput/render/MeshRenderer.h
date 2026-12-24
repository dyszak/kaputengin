#pragma once

#include "kaput/core/JobSystem.h"
#include "kaput/geometry/Primitives.h"
#include "kaput/math/DistanceCulling.h"
#include "kaput/math/Frustum.h"
#include "kaput/render/ClusterRenderer.h"
#include "kaput/render/Renderer.h"
#include "kaput/render/TextureCache.h"
#include "kaput/scene/Scene.h"
#include "kaput/shader/SurfaceShader.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <map>
#include <memory>
#include <unordered_map>

namespace kaput {

struct MeshRenderStats {
    std::size_t parts = 0;
    std::size_t drawnParts = 0;      // rysowane klasycznie (w kadrze)
    std::size_t clusterParts = 0;    // rysowane wirtualna geometria (ClusterRenderer; kadr i odleglosc na GPU)
    std::size_t distanceCulled = 0;  // za daleko (drawDistance) albo za male na ekranie (minObjectSize)
    std::size_t materials = 0;       // materialy z gotowym shaderem
    std::size_t compilingMaterials = 0;
    std::size_t blockedMaterials = 0; // wylaczone po utracie GPU (docs/SHADERS.md)
    std::size_t textures = 0;
    float prepareMs = 0.0f;          // czas CPU prepare
    std::size_t updatedParts = 0;    // Party przeliczone w tej klatce (dziennik zmian sceny, 1.8c)
    std::size_t movingClusterParts = 0; // ruchome w klastrach (wektory ruchu z bufora widocznosci)
    std::size_t clusterParamBlocks = 0; // Party w klastrach z wlasnymi wartosciami parametrow (1.8d)
    std::size_t untrackedChanges = 0; // zmiany wykryte dopiero sprawdzaniem kroczacym (zapis z pominieciem
                                      // Scene::touch - blad w kodzie piszacym; powinno byc 0)
};

// Rysuje "Party" sceny (prymitywy: blok, kula, walec, klin, plaszczyzna) oraz obrys zaznaczonego obiektu.
// Party z materialem (MaterialComponent, docs/SHADERS.md) rysuje wlasnym shaderem: kod jest kompilowany
// w tle (JobSystem), pipeline tworzony w watku glownym; do tego czasu (i po bledzie) obowiazuje
// poprzednia wersja shadera albo wyglad domyslny.
//
// Set 1 (materialy): binding 0 = parametry (UBO dynamiczny - wspolny bufor klatki, osobny blok dla Partu
// z wlasnymi wartosciami), binding 1..kMaxTextures = tekstury (sampler2D).
class MeshRenderer {
public:
    MeshRenderer(Renderer& renderer, JobSystem& jobs, TextureCache& textures);
    ~MeshRenderer();

    MeshRenderer(const MeshRenderer&) = delete;
    MeshRenderer& operator=(const MeshRenderer&) = delete;

    // 1.8: Party ida przez potok klastrow (prymitywy jako zasoby klastrowe, instancje w slotach aktualizowanych
    // tylko przy zmianie; odrzucanie z odleglosci, kadr, Hi-Z i cienie na GPU). 1.8c: takze ruchome (wektory
    // ruchu z bufora widocznosci), a prepare przelicza tylko Party z dziennika zmian sceny (Scene::takeChanges).
    // Klasycznie: materialy z vertex()/przezroczyste/wartosci per Part, tryb siatki, klastry niegotowe, ruchome
    // bez bufora widocznosci. clusters musi zyc dluzej niz uzycie (SceneRenderer).
    void setClusterRenderer(ClusterRenderer* clusters);
    void setClusterParts(bool enabled) { m_clusterPartsEnabled = enabled; }
    // 1.8b: Party z materialem uzytkownika (bez vertex(), nieprzezroczyste, bez wartosci per Part) tez klastrami -
    // przebiegi materialow z bufora widocznosci (renderOpaque). Tylko z aktywnym buforem widocznosci.
    void setClusterMaterials(bool enabled) { m_clusterMaterialsEnabled = enabled; }

    // Klatka: prepare (materialy, lista rysowania, parametry - przed przebiegami), potem w przebiegach:
    // renderShadow (dla kazdej kaskady), renderOpaque, [niebo, woda], renderTransparent (+ obrys zaznaczenia).
    void prepare(scene::Scene& scene, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                 entt::entity selected, bool wireframe, const ObjectCulling& culling = {});
    void renderShadow(VkCommandBuffer cmd, std::uint32_t cascade, const Frustum& casterFrustum);
    // 1.12: Party klasyczne w stronach wirtualnej mapy cieni. setShadowPages przed prepare; prepareShadowPages (compute,
    // po VirtualShadowMap::prepare) wybiera strony kazdego obiektu, renderShadowPages w Renderer::beginShadowPages.
    // reach = VirtualShadowMap::casterReach (dalej od kamery, prostopadle do slonca, obiekt nie trafi do zadnej strony).
    void setShadowPages(bool enabled, const glm::vec3& sun = {}, float reach = 0.0f) {
        m_pagesEnabled = enabled;
        m_pageSun = sun;
        m_pageReach = reach;
    }
    // Przezroczyste Party w kadrze (pary min/max, przestrzen renderowania) - odbiorcy cieni spoza glebi sceny. Po prepare.
    [[nodiscard]] const std::vector<glm::vec4>& transparentBounds() const { return m_transparentBounds; }
    void prepareShadowPages(VkCommandBuffer cmd);
    void renderShadowPages(VkCommandBuffer cmd);
    // Party klasyczne, ktorych cien sie zmienil od poprzedniego odbioru (stare i nowe obrysy).
    [[nodiscard]] ShadowDirtyBoxes& shadowDirty() { return m_shadowDirty; }
    void renderOpaque(VkCommandBuffer cmd);
    void renderTransparent(VkCommandBuffer cmd);
    // Wektory ruchu (TAA, Renderer::setVelocityPass): nieprzezroczyste Party, ktore poruszyly sie od poprzedniej
    // klatki. hasMoving() - czy jest co rysowac.
    void renderVelocity(VkCommandBuffer cmd);
    [[nodiscard]] bool hasMoving() const { return !m_moving.empty(); }
    // AABB (przestrzen renderowania, pary min/max) nieprzezroczystych Partow najblizszych punktowi, w promieniu
    // radius, najwyzej max - np. obiekty przygniatajace trawe. Po prepare.
    void nearbyBounds(const glm::vec3& point, float radius, std::size_t max, std::vector<glm::vec4>& out) const;

    [[nodiscard]] const MeshRenderStats& stats() const { return m_stats; }

    // Po utracie GPU (TDR): materialy z ostatnio zbudowanym shaderem (albo wszystkie, gdy takich nie ma)
    // trafiaja na liste zablokowanych - nie beda kompilowane, dopoki ich kod sie nie zmieni. Lista przezywa
    // odtworzenie renderera. Zwraca nazwy zablokowanych materialow.
    std::vector<std::string> blockSuspectMaterials();

private:
    struct GpuMesh {
        GpuBuffer vertices;
        GpuBuffer indices;
        std::uint32_t indexCount = 0;
    };
    struct CompileJob {
        std::string source;
        std::size_t hash = 0;
        shader::CompiledSurface result;
        std::atomic<bool> done{false};
    };
    struct GpuMaterial {
        std::string name;
        std::size_t sourceHash = 0;   // biezace zrodlo w scenie
        std::size_t compiledHash = 0; // zrodlo, z ktorego jest obecny pipeline
        std::size_t failedHash = 0;   // zrodlo z bledem (nie kompilujemy ponownie)
        std::shared_ptr<CompileJob> job;
        shader::SurfaceInfo info;
        std::vector<std::uint32_t> vertexSpirv, fragmentSpirv;
        std::vector<std::uint32_t> clusterSpirv; // wariant klastrowy (pusty: vertex() albo blad)
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipeline clusterPipeline = VK_NULL_HANDLE; // przebieg materialu z bufora widocznosci
        std::uint32_t clusterSlot = 0;               // ClusterInstance::material (1..63), 0 = brak
        double pipelineTime = -1e9; // kiedy zbudowano pipeline z nowego kodu (podejrzany przy TDR)
        bool transparent = false, doubleSided = false; // stan, z jakim zbudowano pipeline
        std::array<VkDescriptorSet, Renderer::kFramesInFlight> sets{};
        const scene::MaterialComponent* component = nullptr; // wazne tylko w biezacej klatce
        std::uint32_t offset = 0; // blok parametrow materialu w buforze klatki
        bool seen = false;
    };
    struct Caster {
        const GpuMesh* mesh;
        glm::mat4 model;
        glm::vec3 min, max;
    };
    // Pamiec Partu miedzy klatkami (indeks = numer encji): poprzednia macierz swiata (wektory ruchu, wykrycie
    // zmian), slot wirtualnej geometrii i stan, z jakim go wyslano.
    static constexpr std::uint32_t kNoSlot = 0xFFFFFFFFu;
    struct PartCache {
        entt::entity handle = entt::null;
        std::uint64_t stamp = 0;      // klatka ostatniego przeliczenia
        std::uint64_t movedStamp = 0; // klatka, w ktorej sie ruszyl (wektory ruchu klasyczne)
        glm::dmat4 world{1.0}, prevWorld{1.0};
        // Stan sceny przy przeliczeniu - sprawdzanie kroczace (pominiete zmiany).
        world::WorldPos position{0.0};
        glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
        glm::dvec3 scale{1.0};
        entt::entity parent = entt::null;
        geometry::PrimitiveShape shape = geometry::PrimitiveShape::Block;
        glm::vec3 color{0.0f};
        float drawDistance = 0.0f;
        UUID materialId{0};
        bool overrides = false;
        bool hasWorld = false;
        ClusterRenderer::InstanceId id = ClusterRenderer::kNoInstance;
        world::WorldPos instPosition{0.0}; // transformacja wyslana w instancji (poprzednia dla wektorow ruchu)
        glm::quat instRotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 instScale{1.0f};
        std::uint32_t paramSlot = kNoSlot; // blok parametrow Partu w klastrach (m_paramOwners)
        std::uint32_t classicSlot = kNoSlot; // indeks w m_classic
        std::uint32_t boundsSlot = kNoSlot;  // indeks w m_clusterBounds (Party w klastrach)
    };
    struct ClusterBounds { // AABB swiata Partu w klastrach (trawa: nearbyBounds)
        glm::dvec3 min, max;
        entt::entity handle;
    };
    struct Moving {
        const GpuMesh* mesh;
        glm::mat4 model, prevModel; // przestrzen renderowania tej klatki
    };
    struct DrawItem {
        const GpuMesh* mesh;
        glm::mat4 model;
        glm::vec4 color;
        GpuMaterial* material; // nullptr = domyslny wyglad
        const std::map<std::string, glm::vec4>* overrides; // wartosci parametrow tylko dla tego Partu
        float distance;
        std::uint32_t offset = 0;
    };

    void updateMaterials(scene::Scene& scene);
    void buildPipeline(GpuMaterial& m);
    bool ensureSets(GpuMaterial& m);
    void releaseMaterial(GpuMaterial& m);
    void ensureParamCapacity(std::uint32_t frame, VkDeviceSize bytes);
    std::uint32_t writeParams(std::uint32_t frame, const std::vector<std::byte>& data);
    void writeDescriptors(GpuMaterial& m, std::uint32_t frame);
    void draw(VkCommandBuffer cmd, const GpuMesh& mesh, const glm::mat4& model, const glm::vec4& color);
    void drawRange(VkCommandBuffer cmd, std::size_t begin, std::size_t end);
    void createPipelines();
    void destroyPipelines();
    struct PrepareContext;
    void processPart(scene::Scene& scene, entt::entity handle, const PrepareContext& ctx);
    void processTree(scene::Scene& scene, entt::entity handle, const PrepareContext& ctx);
    bool partChanged(const scene::Scene& scene, const PartCache& c) const;
    PartCache* cacheOf(entt::entity handle);
    void releasePart(PartCache& c);
    void setClassic(PartCache& c, bool classic);
    void setBounds(PartCache& c, const glm::dmat4& world, bool inClusters);
    void setParamSlot(PartCache& c, bool used);
    void writePartParams(const scene::Scene& scene, std::uint32_t frameIndex);
    std::uint64_t clusterModeKey(bool clusterPath) const;

    Renderer& m_renderer;
    JobSystem& m_jobs;
    TextureCache* m_textures;
    std::array<GpuMesh, static_cast<std::size_t>(geometry::PrimitiveShape::Count)> m_meshes{};
    VkDescriptorSetLayout m_materialSetLayout = VK_NULL_HANDLE; // set 1: parametry + tekstury
    VkDescriptorPool m_materialPool = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE; // set 0 frame + set 1 material + push constants
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_outlinePipeline = VK_NULL_HANDLE; // linie (jesli GPU wspiera fillModeNonSolid)
    VkPipeline m_shadowPipeline = VK_NULL_HANDLE;  // tylko glebia, do mapy cieni
    VkPipeline m_velocityPipeline = VK_NULL_HANDLE; // wektory ruchu (TAA)
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT; // MSAA, z jakim zbudowano pipeline'y
    std::unordered_map<std::uint64_t, GpuMaterial> m_materials; // klucz: UUID obiektu materialu
    // Bufor parametrow (UBO dynamiczny) - jeden na klatke w locie, rosnie w razie potrzeby.
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_params{};
    std::array<void*, Renderer::kFramesInFlight> m_paramsMapped{};
    VkDeviceSize m_paramsUsed = 0;
    std::vector<DrawItem> m_draws;
    std::size_t m_firstTransparent = 0;
    std::vector<Caster> m_casters;
    std::vector<Moving> m_moving;
    // Cienie w stronach (1.12): wszystkie klasyczne Party rzucajace cien i ich stan z poprzedniej klatki.
    struct PageCaster {
        glm::dmat4 world{1.0};
        glm::dvec3 min{0.0}, max{0.0};
        const GpuMesh* mesh = nullptr;
        std::uint64_t stamp = 0;
    };
    void trackPageCaster(entt::entity handle, const GpuMesh& mesh, const glm::dmat4& world, const glm::vec3& min,
                         const glm::vec3& max);
    bool m_pagesEnabled = false, m_pageLimitLogged = false;
    glm::vec3 m_pageSun{0.0f, 1.0f, 0.0f}, m_pageCamera{0.0f};
    float m_pageReach = 0.0f;
    std::vector<glm::vec4> m_transparentBounds;
    std::unordered_map<entt::entity, PageCaster> m_pageCasters;
    std::vector<Caster> m_pageDraws;
    ShadowDirtyBoxes m_shadowDirty;
    VkPipelineLayout m_pageLayout = VK_NULL_HANDLE;
    VkPipeline m_pageCull = VK_NULL_HANDLE, m_pagePipeline = VK_NULL_HANDLE;
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_pageCasterBuffer{};
    std::array<void*, Renderer::kFramesInFlight> m_pageCasterMapped{};
    std::array<std::uint32_t, Renderer::kFramesInFlight> m_pageCasterCapacity{};
    GpuBuffer m_pageCommands, m_pageList;
    std::uint32_t m_pageCapacity = 0;
    ClusterRenderer* m_clusters = nullptr;
    std::array<std::uint32_t, static_cast<std::size_t>(geometry::PrimitiveShape::Count)> m_clusterMeshes{};
    bool m_clusterPartsEnabled = true;
    bool m_clusterMaterialsEnabled = true;
    std::array<bool, 64> m_clusterSlots{}; // zajete numery przebiegow materialow (0 zarezerwowany)
    std::vector<PartCache> m_cache;           // indeks = numer encji
    std::vector<std::uint64_t> m_visited;    // klatka odwiedzenia encji (poddrzewa z dziennika zmian)
    std::vector<entt::entity> m_classic;     // Party rysowane klasycznie (lista co klatke)
    std::vector<ClusterBounds> m_clusterBounds;
    std::vector<entt::entity> m_revisit;     // ruchome w klastrach w poprzedniej klatce (zdjecie flagi ruchu)
    std::vector<entt::entity> m_stack;       // processTree
    // 1.8d: bloki parametrow Partow w klastrach z wlasnymi wartosciami (ClusterRenderer::kParamBlockSize B),
    // w buforze na klatke w locie; przepisywane tylko zmienione (przeliczony Part) albo wszystkie po zmianie
    // wartosci materialow / powiekszeniu bufora.
    std::vector<entt::entity> m_paramOwners; // slot -> Part (null = wolny)
    std::vector<std::uint32_t> m_paramFree;
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_partParams{};
    std::array<void*, Renderer::kFramesInFlight> m_partParamsMapped{};
    VkDeviceAddress m_partParamsAddress = 0;
    std::array<std::vector<std::uint32_t>, Renderer::kFramesInFlight> m_paramDirty{};
    std::array<bool, Renderer::kFramesInFlight> m_paramFull{};
    std::uint64_t m_materialParamsHash = 0;
    const scene::Scene* m_trackedScene = nullptr;
    std::uint64_t m_modeKey = ~0ull;         // stan decydujacy o klastrach/klasyce - zmiana = pelne przeliczenie
    entt::entity m_lastSelected = entt::null;
    std::size_t m_verifyCursor = 0;          // sprawdzanie kroczace pamieci Partow
    std::size_t m_clusterPartCount = 0, m_movingClusterParts = 0;
    std::uint64_t m_stamp = 0;
    world::WorldPos m_origin{0.0};
    bool m_wire = false;
    glm::mat4 m_selectedModel{1.0f};
    const GpuMesh* m_selectedMesh = nullptr;
    MeshRenderStats m_stats;
};

} // namespace kaput
