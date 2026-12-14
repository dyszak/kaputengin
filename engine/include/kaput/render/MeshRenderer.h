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
    float prepareMs = 0.0f;          // czas CPU prepare (petla po Partach)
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

    // 1.8: Party z domyslnym wygladem (bez materialu), nieruchome od poprzedniej klatki, ida przez potok klastrow
    // (prymitywy jako zasoby klastrowe, instancje w slotach aktualizowanych tylko przy zmianie; odrzucanie
    // z odleglosci, kadr, Hi-Z i cienie na GPU). Ruchome (wektory ruchu), z materialem, w trybie siatki
    // i gdy klastry nie sa gotowe - klasycznie. clusters musi zyc dluzej niz uzycie (SceneRenderer).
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
    struct PartCache {
        entt::entity handle = entt::null;
        std::uint64_t stamp = 0; // klatka ostatniego uzycia
        glm::dmat4 world{1.0};
        world::WorldPos position{0.0};
        glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
        glm::dvec3 scale{1.0};
        bool hasWorld = false, root = false;
        ClusterRenderer::InstanceId id = ClusterRenderer::kNoInstance;
        geometry::PrimitiveShape shape = geometry::PrimitiveShape::Block;
        glm::vec3 color{0.0f};
        float drawDistance = 0.0f;
        std::uint32_t material = 0; // numer przebiegu materialu w klastrach
        bool selected = false;
        glm::dvec3 min{0.0}, max{0.0}; // AABB swiata (Party wirtualnej geometrii)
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
    ClusterRenderer* m_clusters = nullptr;
    std::array<std::uint32_t, static_cast<std::size_t>(geometry::PrimitiveShape::Count)> m_clusterMeshes{};
    bool m_clusterPartsEnabled = true;
    bool m_clusterMaterialsEnabled = true;
    std::array<bool, 64> m_clusterSlots{}; // zajete numery przebiegow materialow (0 zarezerwowany)
    std::vector<PartCache> m_cache;
    std::uint64_t m_stamp = 0;
    world::WorldPos m_origin{0.0};
    bool m_wire = false;
    glm::mat4 m_selectedModel{1.0f};
    const GpuMesh* m_selectedMesh = nullptr;
    MeshRenderStats m_stats;
};

} // namespace kaput
