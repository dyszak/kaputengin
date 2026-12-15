#include "kaput/render/TreeRenderer.h"

#include "kaput/render/vk/Pipeline.h"
#include "kaput/world/Vegetation.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

// SPIR-V wygenerowany z engine/shaders przy budowaniu (kaput_compile_shaders).
#include "shaders/tree_cull.comp.h"

namespace kaput {
namespace {

constexpr std::uint32_t kListCapacity = 65535; // komorek na liste (grupy dispatchu posredniego)
constexpr std::uint32_t kMaxChunks = 1024;
constexpr VkBufferUsageFlags kAddressed = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

struct GpuChunk { // common/forest.glsl: ForestChunk
    glm::vec4 offset;          // xyz: naroznik, w: komorek siatki terenu na bok
    std::uint32_t vertices[2]; // wierzcholki terenu
    std::uint32_t data[2];     // siatka lasu + wysokosci komorek
    std::int32_t coord[2];
    std::uint32_t cells;
    std::uint32_t pad;
};
static_assert(sizeof(GpuChunk) == 48);

struct CullPush { // tree_cull.comp: Push
    glm::vec4 camera; // xyz: kamera, w: liczba chunkow
    glm::vec4 params; // x: zasieg drzew, y: gestosc lasu, z: zasieg cieni
    glm::vec4 bounds; // x: najwyzsze drzewo, y: najszersza korona (m)
    glm::uvec4 cfg;   // x: etap (0 komorki, 3 instancje), y: pojemnosc listy, z: ziarno lasu
    glm::uvec4 target; // etap 3: x pierwsza instancja, y pojemnosc, zw adres ClusterInstanceExtra
    std::uint32_t chunks[2];
    std::uint32_t instances[2];
    std::uint32_t header[2];
    std::uint32_t kinds[2];
    std::uint32_t state[2];
};
static_assert(sizeof(CullPush) == 120 && sizeof(CullPush) <= 128);
struct CullHeader { // tree_cull.comp: CullState (bez listy)
    glm::uvec4 list;     // VkDispatchIndirectCommand + -: komorki
    glm::uvec4 counters; // y: instancje drzew, z: drzewa w komorkach
    glm::uvec4 pad;
};
static_assert(sizeof(CullHeader) == 48);

void splitAddress(VkDeviceAddress a, std::uint32_t (&out)[2]) {
    out[0] = static_cast<std::uint32_t>(a & 0xffffffffu);
    out[1] = static_cast<std::uint32_t>(a >> 32);
}

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                   VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    const VkMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                             .srcStageMask = srcStage,
                             .srcAccessMask = srcAccess,
                             .dstStageMask = dstStage,
                             .dstAccessMask = dstAccess};
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace

TreeRenderer::TreeRenderer(Renderer& renderer, double chunkSize) : m_renderer(renderer), m_chunkSize(chunkSize) {
    VkDevice dev = renderer.device();
    const VkPushConstantRange cullRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullPush)};
    const VkDescriptorSetLayout frameLayout = renderer.frameSetLayout();
    const VkPipelineLayoutCreateInfo cullLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                    .setLayoutCount = 1,
                                                    .pSetLayouts = &frameLayout,
                                                    .pushConstantRangeCount = 1,
                                                    .pPushConstantRanges = &cullRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &cullLayoutInfo, nullptr, &m_cullLayout));
    const VkShaderModule cs = vk::createShaderModule(dev, kSpv_tree_cull_comp);
    const VkComputePipelineCreateInfo cullInfo{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = cs,
                  .pName = "main"},
        .layout = m_cullLayout,
    };
    KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cullInfo, nullptr, &m_cull));
    vkDestroyShaderModule(dev, cs, nullptr);

    m_state = renderer.createDeviceBuffer(sizeof(CullHeader) + sizeof(glm::uvec4) * kListCapacity,
                                          kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (std::uint32_t i = 0; i < Renderer::kFramesInFlight; ++i) {
        m_readback[i] = renderer.createReadbackBuffer(sizeof(CullHeader), &m_readbackMapped[i]);
        m_chunkList[i] = renderer.createMappedBuffer(sizeof(GpuChunk) * kMaxChunks, kAddressed, &m_chunkListMapped[i]);
    }
}

TreeRenderer::~TreeRenderer() {
    m_renderer.waitIdle();
    clear();
    VkDevice dev = m_renderer.device();
    vkDestroyPipeline(dev, m_cull, nullptr);
    vkDestroyPipelineLayout(dev, m_cullLayout, nullptr);
    m_renderer.destroyBuffer(m_clusterKinds);
    m_renderer.destroyBuffer(m_state);
    for (GpuBuffer& b : m_chunkList) m_renderer.destroyBuffer(b);
    for (GpuBuffer& b : m_readback) m_renderer.destroyBuffer(b);
}

void TreeRenderer::onChunkReady(const world::ChunkMeshData& mesh) {
    onChunkUnloaded(mesh.coord);
    const int cells = static_cast<int>(std::lround(m_chunkSize / world::kForestCell));
    if (mesh.forest.size() != static_cast<std::size_t>((cells + 1) * (cells + 1))) return;
    // Bez instancji: siatka lasu i wysokosci komorek - drzewa liczy tree_cull.comp.
    std::vector<glm::vec4> data = mesh.forest;
    for (const glm::vec2 h : world::forestCellHeights(mesh, m_chunkSize)) data.emplace_back(h, 0.0f, 0.0f);
    Entry e;
    e.data = m_renderer.createBuffer(data.data(), data.size() * sizeof(glm::vec4), kAddressed);
    e.origin = world::chunkOrigin(mesh.coord, m_chunkSize);
    e.coord = mesh.coord;
    e.cells = static_cast<std::uint32_t>(cells);
    m_chunks.emplace(mesh.coord, std::move(e));
}

void TreeRenderer::setTerrain(world::ChunkCoord coord, VkDeviceAddress vertices, int resolution) {
    auto it = m_chunks.find(coord);
    if (it == m_chunks.end()) return;
    it->second.terrainVertices = vertices;
    it->second.terrainResolution = resolution;
}

void TreeRenderer::onChunkUnloaded(world::ChunkCoord coord) {
    auto it = m_chunks.find(coord);
    if (it == m_chunks.end()) return;
    m_renderer.destroyBuffer(it->second.data);
    m_chunks.erase(it);
}

void TreeRenderer::clear() {
    for (auto& [coord, e] : m_chunks) m_renderer.destroyBuffer(e.data);
    m_chunks.clear();
}

void TreeRenderer::setClusterKinds(std::span<const ClusterTreeKind> kinds) {
    m_renderer.destroyBuffer(m_clusterKinds);
    m_clusterTop = 0.0f;
    m_clusterCrown = 0.0f;
    if (kinds.empty()) return;
    struct GpuKind { // tree_cull.comp: ClusterTreeKind
        glm::vec4 sphere;
        glm::vec4 info; // x: zasob (bity uint), y: mnoznik zasiegu, z: gatunek (shadery)
    };
    std::vector<GpuKind> data;
    for (const ClusterTreeKind& k : kinds) {
        float mesh = 0.0f;
        std::memcpy(&mesh, &k.mesh, sizeof(mesh));
        data.push_back({k.sphere, glm::vec4(mesh, k.distanceScale, k.species, 0.0f)});
        // Obrys komorek: najwieksza skala drzewa z forestPlace (1.25), zapas na wiatr.
        m_clusterTop = std::max(m_clusterTop, k.top * 1.25f + 1.0f);
        m_clusterCrown = std::max(m_clusterCrown, k.halfWidth * 1.25f + 1.0f);
    }
    m_clusterKinds = m_renderer.createBuffer(data.data(), data.size() * sizeof(GpuKind), kAddressed);
}

void TreeRenderer::prepare(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const world::WorldPos& camera,
                           const TreeParams& params) {
    m_pending = false;
    m_stats = {};
    // Wyniki z klatki, ktora ostatnio uzywala tego frameIndex (juz zakonczona).
    const std::uint32_t fi = m_renderer.frameIndex();
    if (m_readbackValid[fi]) {
        m_renderer.invalidateMappedBuffer(m_readback[fi]);
        CullHeader h;
        std::memcpy(&h, m_readbackMapped[fi], sizeof(h));
        m_lastStats.cells = h.list.x;
        m_lastStats.visible = h.counters.y;
        m_lastStats.present = h.counters.z;
        m_readbackValid[fi] = false;
    }
    if (m_chunks.empty() || !hasClusterKinds() || params.distance <= 0.0f || params.density <= 0.0f) return;

    // Chunki z lasem w zasiegu i z siatka terenu na GPU.
    const double reach = params.distance + 40.0;
    auto* chunks = static_cast<GpuChunk*>(m_chunkListMapped[fi]);
    std::uint32_t count = 0, maxCells = 0;
    for (auto& [coord, e] : m_chunks) {
        if (count >= kMaxChunks) break;
        if (e.terrainVertices == 0 || e.terrainResolution <= 0) continue;
        const double cx = std::clamp(camera.x, e.origin.x, e.origin.x + m_chunkSize);
        const double cz = std::clamp(camera.z, e.origin.z, e.origin.z + m_chunkSize);
        if (glm::length(glm::dvec2(cx - camera.x, cz - camera.z)) > reach) continue;
        GpuChunk& c = chunks[count++];
        c.offset = glm::vec4(glm::vec3(e.origin - floatingOrigin), static_cast<float>(e.terrainResolution));
        splitAddress(e.terrainVertices, c.vertices);
        splitAddress(m_renderer.bufferAddress(e.data), c.data);
        c.coord[0] = e.coord.x;
        c.coord[1] = e.coord.z;
        c.cells = e.cells;
        c.pad = 0;
        maxCells = std::max(maxCells, e.cells * e.cells);
        m_stats.trees += static_cast<std::size_t>(e.cells) * e.cells * world::kForestCellTrees * world::kForestCellTrees;
    }
    m_stats.chunks = count;
    if (count == 0) return;
    m_renderer.flushMappedBuffer(m_chunkList[fi]);
    m_stats.cells = m_lastStats.cells;
    m_stats.visible = m_lastStats.visible;
    m_stats.present = m_lastStats.present;

    // Poprzednia klatka mogla jeszcze czytac liste komorek.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_COPY_BIT,
                  0, VK_PIPELINE_STAGE_2_COPY_BIT, 0);
    const CullHeader header{glm::uvec4(0, 1, 1, 0), glm::uvec4(0), glm::uvec4(0)};
    vkCmdUpdateBuffer(cmd, m_state.buffer, 0, sizeof(header), &header);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    CullPush push{};
    push.camera = glm::vec4(glm::vec3(camera - floatingOrigin), static_cast<float>(count));
    push.params = glm::vec4(params.distance, params.density, params.shadowDistance, 0.0f);
    push.bounds = glm::vec4(m_clusterTop, m_clusterCrown, 0.0f, 0.0f);
    push.cfg = glm::uvec4(0u, kListCapacity, m_seed, 0u);
    splitAddress(m_renderer.bufferAddress(m_chunkList[fi]), push.chunks);
    splitAddress(m_renderer.bufferAddress(m_clusterKinds), push.kinds);
    splitAddress(m_renderer.bufferAddress(m_state), push.state);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    // Etap 0: komorki (watek na komorke, grupa na chunk).
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (maxCells + 63) / 64, count, 1);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    static_assert(sizeof(push) == sizeof(m_cullPush));
    std::memcpy(m_cullPush.data(), &push, sizeof(push));
    m_pending = true;
}

void TreeRenderer::generateClusterInstances(VkCommandBuffer cmd, const ClusterRenderer::GeneratedInstances& target) {
    if (!m_pending) return;
    m_pending = false;
    CullPush push;
    std::memcpy(&push, m_cullPush.data(), sizeof(push));
    push.cfg.x = 3;
    push.target = glm::uvec4(target.base, target.capacity, static_cast<std::uint32_t>(target.extras),
                             static_cast<std::uint32_t>(target.extras >> 32));
    splitAddress(target.instances, push.instances);
    splitAddress(target.header, push.header);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatchIndirect(cmd, m_state.buffer, 0);
    copyStats(cmd);
}

void TreeRenderer::copyStats(VkCommandBuffer cmd) {
    // Statystyki (odczyt w prepare za kFramesInFlight klatek): naglowek stanu.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    const std::uint32_t fi = m_renderer.frameIndex();
    const VkBufferCopy header{0, 0, sizeof(CullHeader)};
    vkCmdCopyBuffer(cmd, m_state.buffer, m_readback[fi].buffer, 1, &header);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_HOST_READ_BIT);
    m_readbackValid[fi] = true;
}

} // namespace kaput
