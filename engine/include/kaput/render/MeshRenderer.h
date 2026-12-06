#pragma once

#include "kaput/geometry/Primitives.h"
#include "kaput/math/Frustum.h"
#include "kaput/render/Renderer.h"
#include "kaput/scene/Scene.h"

#include <array>
#include <cstddef>

namespace kaput {

struct MeshRenderStats {
    std::size_t parts = 0;
    std::size_t drawnParts = 0;
};

// Rysuje "Party" sceny (prymitywy: blok, kula, walec, klin, plaszczyzna)
// oraz obrys zaznaczonego obiektu.
class MeshRenderer {
public:
    explicit MeshRenderer(Renderer& renderer);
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

    void draw(VkCommandBuffer cmd, const GpuMesh& mesh, const glm::mat4& model, const glm::vec4& color);

    Renderer& m_renderer;
    std::array<GpuMesh, static_cast<std::size_t>(geometry::PrimitiveShape::Count)> m_meshes{};
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_outlinePipeline = VK_NULL_HANDLE; // linie (jesli GPU wspiera fillModeNonSolid)
    MeshRenderStats m_stats;
};

} // namespace kaput
