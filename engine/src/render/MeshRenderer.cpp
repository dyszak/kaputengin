#include "kaput/render/MeshRenderer.h"

#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <cstddef>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>

#include "shaders/mesh.frag.h"
#include "shaders/mesh.vert.h"

namespace kaput {
namespace {

struct MeshPush {
    glm::mat4 model;
    glm::vec4 color;
};

constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
const glm::vec4 kSelectionColor{0.10f, 0.65f, 1.0f, 2.0f}; // a > 1.5 = bez oswietlenia

} // namespace

MeshRenderer::MeshRenderer(Renderer& renderer) : m_renderer(renderer) {
    VkDevice dev = renderer.device();

    for (std::size_t i = 0; i < m_meshes.size(); ++i) {
        const geometry::MeshData data = geometry::makePrimitive(static_cast<geometry::PrimitiveShape>(i));
        m_meshes[i].vertices = renderer.createBuffer(
            data.vertices.data(), data.vertices.size() * sizeof(geometry::Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        m_meshes[i].indices = renderer.createBuffer(data.indices.data(), data.indices.size() * sizeof(std::uint32_t),
                                                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        m_meshes[i].indexCount = static_cast<std::uint32_t>(data.indices.size());
    }

    const VkDescriptorSetLayout setLayout = renderer.frameSetLayout();
    const VkPushConstantRange pushRange{kPushStages, 0, sizeof(MeshPush)};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &setLayout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pushRange,
    };
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));

    const std::array<VkVertexInputBindingDescription, 1> bindings{{
        {0, sizeof(geometry::Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
    }};
    const std::array<VkVertexInputAttributeDescription, 2> attributes{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(geometry::Vertex, position))},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(geometry::Vertex, normal))},
    }};

    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_mesh_vert;
    desc.fragmentSpirv = kSpv_mesh_frag;
    desc.layout = m_layout;
    desc.bindings = bindings;
    desc.attributes = attributes;
    desc.colorFormat = renderer.colorFormat();
    desc.depthFormat = renderer.depthFormat();
    m_pipeline = vk::createGraphicsPipeline(dev, desc);

    if (renderer.context().wireframeSupported()) {
        desc.polygonMode = VK_POLYGON_MODE_LINE;
        desc.cullMode = VK_CULL_MODE_NONE;
        desc.depthWrite = false;
        m_outlinePipeline = vk::createGraphicsPipeline(dev, desc);
    }
}

MeshRenderer::~MeshRenderer() {
    m_renderer.waitIdle();
    for (auto& m : m_meshes) {
        m_renderer.destroyBuffer(m.vertices);
        m_renderer.destroyBuffer(m.indices);
    }
    VkDevice dev = m_renderer.device();
    if (m_outlinePipeline) vkDestroyPipeline(dev, m_outlinePipeline, nullptr);
    vkDestroyPipeline(dev, m_pipeline, nullptr);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
}

void MeshRenderer::draw(VkCommandBuffer cmd, const GpuMesh& mesh, const glm::mat4& model, const glm::vec4& color) {
    const MeshPush push{model, color};
    vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &mesh.vertices.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, mesh.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, mesh.indexCount, 1, 0, 0, 0);
}

void MeshRenderer::render(const FrameContext& frame, scene::Scene& scene, const Frustum& frustum,
                          const world::WorldPos& floatingOrigin, entt::entity selected, bool wireframe) {
    m_stats = {};
    VkCommandBuffer cmd = frame.cmd;
    const bool wire = wireframe && m_outlinePipeline;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wire ? m_outlinePipeline : m_pipeline);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);

    // Przesuniecie do przestrzeni renderowania: liczone w double, potem float.
    const glm::dmat4 toRender = glm::translate(glm::dmat4(1.0), -floatingOrigin);
    glm::mat4 selectedModel{1.0f};
    const GpuMesh* selectedMesh = nullptr;

    for (auto [handle, part] : scene.registry().view<scene::PartComponent>().each()) {
        ++m_stats.parts;
        const glm::mat4 model(toRender * scene.worldMatrix({handle, &scene}));

        // AABB z 8 naroznikow jednostkowego szescianu.
        glm::vec3 mn(std::numeric_limits<float>::max()), mx(std::numeric_limits<float>::lowest());
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 corner((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f);
            const glm::vec3 p(model * glm::vec4(corner, 1.0f));
            mn = glm::min(mn, p);
            mx = glm::max(mx, p);
        }
        if (!frustum.intersectsAabb(mn, mx)) continue;

        const GpuMesh& mesh = m_meshes[static_cast<std::size_t>(part.shape)];
        draw(cmd, mesh, model, glm::vec4(part.color, 1.0f));
        ++m_stats.drawnParts;

        if (handle == selected) {
            selectedModel = model;
            selectedMesh = &mesh;
        }
    }

    // Obrys zaznaczenia: siatka w kolorze akcentu, lekko powiekszona.
    if (selectedMesh && m_outlinePipeline) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_outlinePipeline);
        draw(cmd, *selectedMesh, selectedModel * glm::scale(glm::mat4(1.0f), glm::vec3(1.002f)), kSelectionColor);
    }
}

} // namespace kaput
