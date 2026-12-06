#include "kaput/render/TerrainRenderer.h"

#include "kaput/render/vk/Pipeline.h"

#include <array>
#include <cstddef>
#include <cstdint>

// SPIR-V wygenerowany z engine/shaders przy budowaniu (kaput_compile_shaders).
#include "shaders/terrain.frag.h"
#include "shaders/terrain.vert.h"

namespace kaput {
namespace {

struct TerrainPush {
    glm::vec4 chunkOffset;
};

} // namespace

TerrainRenderer::TerrainRenderer(Renderer& renderer, double chunkSize)
    : m_renderer(renderer), m_chunkSize(chunkSize) {
    VkDevice dev = renderer.device();

    const VkDescriptorSetLayout setLayout = renderer.frameSetLayout();
    const VkPushConstantRange pushRange{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(TerrainPush)};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &setLayout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pushRange,
    };
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));

    const std::array<VkVertexInputBindingDescription, 1> bindings{{
        {0, sizeof(world::TerrainVertex), VK_VERTEX_INPUT_RATE_VERTEX},
    }};
    const std::array<VkVertexInputAttributeDescription, 2> attributes{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(world::TerrainVertex, position))},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(world::TerrainVertex, normal))},
    }};

    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_terrain_vert;
    desc.fragmentSpirv = kSpv_terrain_frag;
    desc.layout = m_layout;
    desc.bindings = bindings;
    desc.attributes = attributes;
    desc.colorFormat = renderer.colorFormat();
    desc.depthFormat = renderer.depthFormat();
    m_pipeline = vk::createGraphicsPipeline(dev, desc);

    if (renderer.context().wireframeSupported()) {
        desc.polygonMode = VK_POLYGON_MODE_LINE;
        desc.cullMode = VK_CULL_MODE_NONE;
        m_wireframePipeline = vk::createGraphicsPipeline(dev, desc);
    }
}

TerrainRenderer::~TerrainRenderer() {
    m_renderer.waitIdle();
    clear();

    VkDevice dev = m_renderer.device();
    if (m_wireframePipeline) vkDestroyPipeline(dev, m_wireframePipeline, nullptr);
    vkDestroyPipeline(dev, m_pipeline, nullptr);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
}

void TerrainRenderer::release(Entry& e) {
    m_renderer.destroyBuffer(e.vertices);
    m_renderer.destroyBuffer(e.indices);
}

void TerrainRenderer::clear() {
    for (auto& [coord, e] : m_chunks) release(e);
    m_chunks.clear();
}

void TerrainRenderer::onChunkReady(world::ChunkMeshData&& data) {
    Entry& e = m_chunks[data.coord];
    release(e); // zmiana LOD: stare bufory zostana zwolnione, gdy GPU z nimi skonczy

    e.vertices = m_renderer.createBuffer(data.vertices.data(), data.vertices.size() * sizeof(world::TerrainVertex),
                                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    e.indices = m_renderer.createBuffer(data.indices.data(), data.indices.size() * sizeof(std::uint32_t),
                                        VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    e.indexCount = static_cast<std::uint32_t>(data.indices.size());
    e.origin = world::chunkOrigin(data.coord, m_chunkSize);
    e.minY = data.minY;
    e.maxY = data.maxY;
    e.lod = data.lod;
}

void TerrainRenderer::onChunkUnloaded(world::ChunkCoord coord) {
    auto it = m_chunks.find(coord);
    if (it == m_chunks.end()) return;
    release(it->second);
    m_chunks.erase(it);
}

void TerrainRenderer::render(const FrameContext& frame, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                             bool wireframe) {
    m_stats = {};
    m_stats.chunks = m_chunks.size();
    if (m_chunks.empty()) return;

    VkCommandBuffer cmd = frame.cmd;
    const bool wire = wireframe && m_wireframePipeline;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wire ? m_wireframePipeline : m_pipeline);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);

    const auto cs = static_cast<float>(m_chunkSize);
    for (auto& [coord, e] : m_chunks) {
        // Roznica liczona w double, dopiero wynik (maly) trafia do float.
        const glm::vec3 offset(e.origin - floatingOrigin);
        const glm::vec3 min = offset + glm::vec3(0.0f, e.minY, 0.0f);
        const glm::vec3 max = offset + glm::vec3(cs, e.maxY, cs);
        if (!frustum.intersectsAabb(min, max)) continue;

        const TerrainPush push{glm::vec4(offset, 0.0f)};
        vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), &push);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &e.vertices.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, e.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, e.indexCount, 1, 0, 0, 0);

        ++m_stats.drawnChunks;
        m_stats.triangles += e.indexCount / 3;
    }
}

} // namespace kaput
