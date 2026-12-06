#include "kaput/render/TerrainRenderer.h"

#include "kaput/math/Frustum.h"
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
    glm::mat4 viewProj;
    glm::vec4 chunkOffset;
    glm::vec4 cameraPos;
    glm::vec4 sunDir;
    glm::vec4 skyFog;
};
static_assert(sizeof(TerrainPush) == 128, "push constants must fit the guaranteed 128 bytes");

constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

} // namespace

TerrainRenderer::TerrainRenderer(Renderer& renderer, double chunkSize)
    : m_renderer(renderer), m_chunkSize(chunkSize) {
    VkDevice dev = renderer.device();

    const VkPushConstantRange pushRange{kPushStages, 0, sizeof(TerrainPush)};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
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
    for (auto& [coord, e] : m_chunks) release(e);
    m_chunks.clear();

    VkDevice dev = m_renderer.device();
    if (m_wireframePipeline) vkDestroyPipeline(dev, m_wireframePipeline, nullptr);
    vkDestroyPipeline(dev, m_pipeline, nullptr);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
}

void TerrainRenderer::release(Entry& e) {
    m_renderer.destroyBuffer(e.vertices);
    m_renderer.destroyBuffer(e.indices);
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

void TerrainRenderer::render(const FrameContext& frame, const TerrainRenderParams& p) {
    VkCommandBuffer cmd = frame.cmd;
    const bool wireframe = p.wireframe && m_wireframePipeline;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframe ? m_wireframePipeline : m_pipeline);

    TerrainPush push{
        .viewProj = p.viewProj,
        .chunkOffset = glm::vec4(0.0f),
        .cameraPos = glm::vec4(p.cameraPos, 1.0f),
        .sunDir = glm::vec4(glm::normalize(p.sunDirection), 0.0f),
        .skyFog = glm::vec4(p.skyColor, p.fogDensity),
    };
    vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(TerrainPush), &push);

    const Frustum frustum = Frustum::fromMatrix(p.viewProj);
    const auto cs = static_cast<float>(m_chunkSize);

    m_stats = {};
    m_stats.chunks = m_chunks.size();
    for (auto& [coord, e] : m_chunks) {
        // Roznica liczona w double, dopiero wynik (maly) trafia do float.
        const glm::vec3 offset(e.origin - p.floatingOrigin);
        const glm::vec3 min = offset + glm::vec3(0.0f, e.minY, 0.0f);
        const glm::vec3 max = offset + glm::vec3(cs, e.maxY, cs);
        if (!frustum.intersectsAabb(min, max)) continue;

        const glm::vec4 chunkOffset(offset, 0.0f);
        vkCmdPushConstants(cmd, m_layout, kPushStages, offsetof(TerrainPush, chunkOffset), sizeof(glm::vec4),
                           &chunkOffset);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &e.vertices.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, e.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, e.indexCount, 1, 0, 0, 0);

        ++m_stats.drawnChunks;
        m_stats.triangles += e.indexCount / 3;
    }
}

} // namespace kaput
