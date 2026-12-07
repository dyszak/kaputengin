#pragma once

#include "kaput/core/JobSystem.h"
#include "kaput/geometry/Primitives.h"
#include "kaput/math/Frustum.h"
#include "kaput/render/Renderer.h"
#include "kaput/scene/Scene.h"
#include "kaput/shader/SurfaceShader.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <unordered_map>

namespace kaput {

struct MeshRenderStats {
    std::size_t parts = 0;
    std::size_t drawnParts = 0;
    std::size_t materials = 0;       // materialy z gotowym shaderem
    std::size_t compilingMaterials = 0;
};

// Rysuje "Party" sceny (prymitywy: blok, kula, walec, klin, plaszczyzna) oraz obrys zaznaczonego obiektu.
// Party z materialem (MaterialComponent, docs/SHADERS.md) rysuje wlasnym shaderem: kod jest kompilowany
// w tle (JobSystem), pipeline tworzony w watku glownym; do tego czasu (i po bledzie) obowiazuje
// poprzednia wersja shadera albo wyglad domyslny.
class MeshRenderer {
public:
    MeshRenderer(Renderer& renderer, JobSystem& jobs);
    ~MeshRenderer();

    MeshRenderer(const MeshRenderer&) = delete;
    MeshRenderer& operator=(const MeshRenderer&) = delete;

    void render(const FrameContext& frame, scene::Scene& scene, const Frustum& frustum,
                const world::WorldPos& floatingOrigin, entt::entity selected, bool wireframe);

    [[nodiscard]] const MeshRenderStats& stats() const { return m_stats; }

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
        std::size_t compiledHash = 0; // zrodlo, z ktorego jest obecny pipeline
        std::size_t failedHash = 0;   // zrodlo z bledem (nie kompilujemy ponownie)
        std::shared_ptr<CompileJob> job;
        shader::SurfaceInfo info;
        std::vector<std::uint32_t> vertexSpirv, fragmentSpirv;
        VkPipeline pipeline = VK_NULL_HANDLE;
        bool transparent = false, doubleSided = false; // stan, z jakim zbudowano pipeline
        std::uint32_t uboSize = 0;
        std::array<GpuBuffer, Renderer::kFramesInFlight> ubo{};
        std::array<void*, Renderer::kFramesInFlight> uboMapped{};
        std::array<VkDescriptorSet, Renderer::kFramesInFlight> sets{};
        bool seen = false;
    };
    struct DrawItem {
        const GpuMesh* mesh;
        glm::mat4 model;
        glm::vec4 color;
        GpuMaterial* material; // nullptr = domyslny wyglad
        float distance;
    };

    void updateMaterials(scene::Scene& scene);
    void buildPipeline(GpuMaterial& m);
    void ensureUniforms(GpuMaterial& m);
    void releaseMaterial(GpuMaterial& m);
    void draw(VkCommandBuffer cmd, const GpuMesh& mesh, const glm::mat4& model, const glm::vec4& color);

    Renderer& m_renderer;
    JobSystem& m_jobs;
    std::array<GpuMesh, static_cast<std::size_t>(geometry::PrimitiveShape::Count)> m_meshes{};
    VkDescriptorSetLayout m_materialSetLayout = VK_NULL_HANDLE; // set 1: parametry materialu (UBO)
    VkDescriptorPool m_materialPool = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE; // set 0 frame + set 1 material + push constants
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_outlinePipeline = VK_NULL_HANDLE; // linie (jesli GPU wspiera fillModeNonSolid)
    std::unordered_map<std::uint64_t, GpuMaterial> m_materials; // klucz: UUID obiektu materialu
    std::vector<DrawItem> m_draws;
    MeshRenderStats m_stats;
};

} // namespace kaput
