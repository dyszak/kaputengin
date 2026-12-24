#include "kaput/render/TreeRenderer.h"

#include "kaput/render/vk/Pipeline.h"
#include "kaput/world/ForestProxy.h"
#include "kaput/world/Vegetation.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

// SPIR-V wygenerowany z engine/shaders przy budowaniu (kaput_compile_shaders).
#include "shaders/forest_proxy.frag.h"
#include "shaders/forest_proxy.vert.h"
#include "shaders/forest_proxy_bake.comp.h"
#include "shaders/shadow_page_forest.frag.h"
#include "shaders/shadow_page_forest.vert.h"
#include "shaders/tree_cull.comp.h"

namespace kaput {
namespace {

constexpr std::uint32_t kListCapacity = 65535; // komorek na liste (grupy dispatchu posredniego)
constexpr std::uint32_t kMaxChunks = 4096;     // zasieg widzenia do 32 chunkow = ~3500
constexpr std::uint32_t kProxyListCapacity = 32768; // tree_cull.comp: kProxyListCapacity
constexpr std::uint32_t kBakesPerFrame = 16;
constexpr std::uint32_t kPagePairs = 1u << 16; // pary (wezel kolumn, strona cieni)
constexpr VkDeviceSize kScratchBytes = 2ull * 128 * 128 * sizeof(std::uint32_t); // forest_proxy_bake.comp: Scratch
constexpr VkDeviceSize kProxyHeaderBytes = world::kForestProxyNodes * 16ull;
constexpr VkDeviceSize kProxyPageBytes = 256 * sizeof(std::uint32_t);
constexpr VkBufferUsageFlags kAddressed = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

struct GpuChunk { // common/forest.glsl: ForestChunk
    glm::vec4 offset;          // xyz: naroznik, w: komorek siatki terenu na bok
    std::uint32_t vertices[2]; // wierzcholki terenu
    std::uint32_t data[2];     // siatka lasu + wysokosci komorek
    std::int32_t coord[2];
    std::uint32_t cells;
    std::uint32_t finest; // najdrobniejszy poziom dalekiego lasu, 3 = brak
    glm::vec4 heights;    // zakres wysokosci z drzewami
};
static_assert(sizeof(GpuChunk) == 64);
struct GpuProxyChunk { // common/cluster.glsl: ForestProxyChunk
    glm::vec4 offset;
    std::uint32_t data[2];
    std::int32_t coord[2];
};
static_assert(sizeof(GpuProxyChunk) == 32);
struct BakePush { // forest_proxy_bake.comp: Push
    glm::uvec4 cfg;
    glm::vec4 params;
    std::uint32_t chunks[2], canopy[2], scratch[2], data[2], mask[2];
};
static_assert(sizeof(BakePush) == 72);
struct ProxyDrawPush { // forest_proxy.vert/frag: Push
    std::uint32_t list[2], proxies[2]; // takze common/shadow_page_forest.glsl
};
constexpr VkShaderStageFlags kDrawStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

struct CullPush { // tree_cull.comp: Push
    glm::vec4 camera; // xyz: kamera, w: liczba chunkow
    glm::vec4 params; // x: zasieg drzew, y: gestosc lasu, z: zasieg cieni
    glm::vec4 bounds; // x: najwyzsze drzewo, y: najszersza korona, z: przejscie na daleki las (0 = bez), w: jego koniec (m)
    glm::uvec4 cfg;   // x: etap (0 komorki, 3 instancje, 4-5 daleki las), y: pojemnosc listy, z: ziarno lasu, w: Hi-Z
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
    glm::uvec4 occluded; // wezly dalekiego lasu do przebiegu 2 (dispatch posredni, w: liczba)
    glm::uvec4 draw;     // VkDrawIndirectCommand przebiegu 2
};
static_assert(sizeof(CullHeader) == 64);
constexpr VkDeviceSize kStateBytes = sizeof(CullHeader) + sizeof(glm::uvec4) * (kListCapacity + 2ull * kProxyListCapacity);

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

    // Daleki las (1.11): wypiekanie kolumn i rysowanie przebiegu 2.
    const VkPushConstantRange bakeRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(BakePush)};
    const VkPipelineLayoutCreateInfo bakeLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                    .pushConstantRangeCount = 1,
                                                    .pPushConstantRanges = &bakeRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &bakeLayoutInfo, nullptr, &m_bakeLayout));
    const VkShaderModule bakeModule = vk::createShaderModule(dev, kSpv_forest_proxy_bake_comp);
    const VkComputePipelineCreateInfo bakeInfo{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = bakeModule,
                  .pName = "main"},
        .layout = m_bakeLayout,
    };
    KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &bakeInfo, nullptr, &m_bake));
    vkDestroyShaderModule(dev, bakeModule, nullptr);
    const VkPushConstantRange proxyRange{kDrawStages, 0, sizeof(ProxyDrawPush)};
    const VkPipelineLayoutCreateInfo proxyLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                     .setLayoutCount = 1,
                                                     .pSetLayouts = &frameLayout,
                                                     .pushConstantRangeCount = 1,
                                                     .pPushConstantRanges = &proxyRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &proxyLayoutInfo, nullptr, &m_proxyLayout));
    createProxyPipeline();
    if (renderer.context().clipDistance()) { // strony cieni (nie zaleza od MSAA)
        vk::GraphicsPipelineDesc page;
        page.vertexSpirv = kSpv_shadow_page_forest_vert;
        page.fragmentSpirv = kSpv_shadow_page_forest_frag;
        page.layout = m_proxyLayout;
        page.depthFormat = renderer.shadowFormat();
        page.cullMode = VK_CULL_MODE_NONE;
        page.depthClamp = renderer.context().depthClampSupported();
        m_pagePipeline = vk::createGraphicsPipeline(dev, page);
    }

    m_state = renderer.createDeviceBuffer(kStateBytes,
                                          kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (std::uint32_t i = 0; i < Renderer::kFramesInFlight; ++i) {
        m_readback[i] = renderer.createReadbackBuffer(sizeof(CullHeader), &m_readbackMapped[i]);
        m_chunkList[i] = renderer.createMappedBuffer((sizeof(GpuChunk) + sizeof(GpuProxyChunk)) * kMaxChunks, kAddressed, &m_chunkListMapped[i]);
    }
}

TreeRenderer::~TreeRenderer() {
    m_renderer.waitIdle();
    clear();
    VkDevice dev = m_renderer.device();
    vkDestroyPipeline(dev, m_cull, nullptr);
    vkDestroyPipelineLayout(dev, m_cullLayout, nullptr);
    vkDestroyPipeline(dev, m_bake, nullptr);
    vkDestroyPipelineLayout(dev, m_bakeLayout, nullptr);
    if (m_proxyPipeline) vkDestroyPipeline(dev, m_proxyPipeline, nullptr);
    if (m_pagePipeline) vkDestroyPipeline(dev, m_pagePipeline, nullptr);
    vkDestroyPipelineLayout(dev, m_proxyLayout, nullptr);
    m_renderer.destroyBuffer(m_pageList);
    m_renderer.destroyBuffer(m_clusterKinds);
    m_renderer.destroyBuffer(m_canopy);
    m_renderer.destroyBuffer(m_scratch);
    m_renderer.destroyBuffer(m_state);
    for (GpuBuffer& b : m_chunkList) m_renderer.destroyBuffer(b);
    for (GpuBuffer& b : m_readback) m_renderer.destroyBuffer(b);
}

void TreeRenderer::onChunkReady(const world::ChunkMeshData& mesh) {
    const int cells = static_cast<int>(std::lround(m_chunkSize / world::kForestCell));
    if (mesh.forest.size() != static_cast<std::size_t>((cells + 1) * (cells + 1))) {
        onChunkUnloaded(mesh.coord);
        return;
    }
    // Bez instancji: siatka lasu i wysokosci komorek - drzewa liczy tree_cull.comp.
    std::vector<glm::vec4> data = mesh.forest;
    glm::vec2 heights(1e9f, -1e9f);
    for (const glm::vec2 h : world::forestCellHeights(mesh, m_chunkSize)) {
        data.emplace_back(h, 0.0f, 0.0f);
        heights = {std::min(heights.x, h.x), std::max(heights.y, h.y)};
    }
    // Zmiana LOD terenu: daleki las (kolumny) zostaje, dopoki nie powstanie nowy na nowej siatce.
    Entry& e = m_chunks[mesh.coord];
    m_renderer.destroyBuffer(e.data);
    e.terrainVertices = 0;
    e.terrainResolution = 0;
    e.heights = heights;
    e.mask = cells == 8 ? mesh.forestCells : 0;
    e.version = ++m_version;
    e.data = m_renderer.createBuffer(data.data(), data.size() * sizeof(glm::vec4), kAddressed);
    e.origin = world::chunkOrigin(mesh.coord, m_chunkSize);
    e.coord = mesh.coord;
    e.cells = static_cast<std::uint32_t>(cells);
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
    destroyProxy(it->second);
    m_chunks.erase(it);
}

void TreeRenderer::clear() {
    for (auto& [coord, e] : m_chunks) {
        m_renderer.destroyBuffer(e.data);
        destroyProxy(e);
    }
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

void TreeRenderer::setCanopyMaps(std::span<const geometry::CanopyMap> maps) {
    m_renderer.destroyBuffer(m_canopy);
    ++m_canopyVersion;
    if (maps.size() != static_cast<std::size_t>(geometry::kTreeGeometryKinds)) return;
    std::vector<glm::vec4> kinds;
    std::vector<glm::uvec2> texels;
    for (const geometry::CanopyMap& m : maps) {
        kinds.emplace_back(m.halfWidth, m.height, m.trunkRadius, m.crownBase);
        texels.insert(texels.end(), m.texels.begin(), m.texels.end());
    }
    const std::size_t head = kinds.size() * sizeof(glm::vec4);
    std::vector<std::uint8_t> data(head + texels.size() * sizeof(glm::uvec2));
    std::memcpy(data.data(), kinds.data(), head);
    std::memcpy(data.data() + head, texels.data(), texels.size() * sizeof(glm::uvec2));
    m_canopy = m_renderer.createBuffer(data.data(), data.size(), kAddressed);
}

void TreeRenderer::createProxyPipeline() {
    if (m_proxyPipeline) {
        VkDevice dev = m_renderer.device();
        const VkPipeline old = m_proxyPipeline;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
    }
    m_samples = m_renderer.sampleCount();
    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_forest_proxy_vert;
    desc.fragmentSpirv = kSpv_forest_proxy_frag;
    desc.layout = m_proxyLayout;
    desc.colorFormat = m_renderer.sceneColorFormat();
    desc.depthFormat = m_renderer.depthFormat();
    desc.samples = m_samples;
    desc.cullMode = VK_CULL_MODE_NONE;
    m_proxyPipeline = vk::createGraphicsPipeline(m_renderer.device(), desc);
}

void TreeRenderer::destroyProxy(Entry& e) {
    m_renderer.destroyBuffer(e.proxy);
    e.proxyBytes = 0;
    e.finest = world::kForestProxyNone;
}

// Tresc grubych stron cieni pod chunkiem zalezy od jego kolumn (albo ich braku - wtedy rzucaja go drzewa).
void TreeRenderer::columnsChanged(const Entry& e, std::uint32_t maxLevel) {
    const double side = static_cast<double>(m_clusterCrown) + 0.1 * static_cast<double>(m_clusterTop);
    m_shadowDirty.add(e.origin + glm::dvec3(-side, static_cast<double>(e.heights.x) - 12.0, -side),
                      e.origin + glm::dvec3(m_chunkSize + side, static_cast<double>(e.heights.y + m_clusterTop) + 10.0, m_chunkSize + side),
                      std::min(m_shadowLevel, vsm::kLevels - 1), maxLevel);
}

int TreeRenderer::wantedProxyLevel(const Entry& e, double nearest, double farthest, const TreeParams& params) const {
    using namespace world;
    const bool have = e.finest < kForestProxyNone;
    if (e.mask == 0 || nearest > params.proxyReach + (have ? 256.0 : 0.0)) return kForestProxyNone;
    // Kolumny tylko do cieni (w kadrze wylaczone): las konczy sie na zasiegu drzew - cien tylko z chunkow lezacych w nim w
    // calosci (bez cieni drzew, ktorych nie widac).
    if (params.proxySwitch <= 0.0f && farthest > params.distance + (have ? 64.0 : 0.0)) return kForestProxyNone;
    // Caly chunk blizej niz przejscie - rysuja go drzewa (zapas na ruch kamery i czekanie na wypieczenie); jego kolumny sa
    // potrzebne tylko grubym stronom cieni.
    const double start = std::min(std::max(params.proxySwitch, std::min(params.shadowDistance, params.distance)), params.distance);
    if (params.shadowLevel >= vsm::kLevels && farthest < start - (have ? 384.0 : 128.0)) return kForestProxyNone;
    // Poziom l wystarcza w calym chunku, gdy poziom l + 1 nie jest potrzebny nigdzie blizej (histereza przy oddalaniu).
    int level = 0;
    while (level + 1 < kForestProxyLevels) {
        const double margin = 64.0 + (have && e.finest <= level ? 256.0 : 0.0);
        if (nearest - margin < static_cast<double>(params.columnSwitch) * (2 << level)) break;
        ++level;
    }
    return level;
}

void TreeRenderer::bakeProxies(VkCommandBuffer cmd, const std::vector<std::pair<Entry*, std::uint32_t>>& bakes, float density) {
    if (!m_scratch) m_scratch = m_renderer.createDeviceBuffer(kScratchBytes * kBakesPerFrame, kAddressed | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (std::uint32_t i = 0; i < bakes.size(); ++i) {
        vkCmdFillBuffer(cmd, m_scratch.buffer, kScratchBytes * i, kScratchBytes / 2, 0u);
        vkCmdFillBuffer(cmd, m_scratch.buffer, kScratchBytes * i + kScratchBytes / 2, kScratchBytes / 2, 0xFFFFFFFFu);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_bake);
    const std::uint32_t fi = m_renderer.frameIndex();
    for (std::uint32_t stage = 0; stage < 2; ++stage) {
        for (std::uint32_t i = 0; i < bakes.size(); ++i) {
            const Entry& e = *bakes[i].first;
            BakePush push{};
            push.cfg = glm::uvec4(stage, m_seed, static_cast<std::uint32_t>(e.finest), bakes[i].second);
            push.params = glm::vec4(density, 0.0f, 0.0f, 0.0f);
            splitAddress(m_renderer.bufferAddress(m_chunkList[fi]), push.chunks);
            splitAddress(m_renderer.bufferAddress(m_canopy), push.canopy);
            splitAddress(m_renderer.bufferAddress(m_scratch) + kScratchBytes * i, push.scratch);
            splitAddress(m_renderer.bufferAddress(e.proxy), push.data);
            push.mask[0] = static_cast<std::uint32_t>(e.mask & 0xffffffffu);
            push.mask[1] = static_cast<std::uint32_t>(e.mask >> 32);
            vkCmdPushConstants(cmd, m_bakeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
            constexpr std::uint32_t kSplatSide = 64 + 8; // kandydaci chunka i pasa sasiadow (kMargin)
            vkCmdDispatch(cmd, stage == 0 ? (kSplatSide * kSplatSide + 255) / 256 : static_cast<std::uint32_t>(world::kForestProxyNodes), 1, 1);
        }
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                          VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }
}

void TreeRenderer::prepare(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const world::WorldPos& camera,
                           const TreeParams& params) {
    m_pending = false;
    m_proxyActive = false;
    m_proxySecond = false;
    m_columnsActive = false;
    m_pagesReady = false;
    m_shadowLevel = params.shadowLevel;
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
    const bool proxies = (params.proxySwitch > 0.0f || (params.shadowLevel < vsm::kLevels)) && m_canopy && m_chunkSize == world::kDefaultChunkSize;
    const bool active = !m_chunks.empty() && hasClusterKinds() && params.distance > 0.0f && params.density > 0.0f;
    if (m_hadProxies && !(active && proxies)) { // wylaczony: pamiec wraca od razu
        for (auto& [coord, e] : m_chunks) destroyProxy(e);
        m_renderer.destroyBuffer(m_scratch);
        m_shadowDirty.addAll();
    }
    m_hadProxies = active && proxies;
    if (!active) return;

    // Chunki z lasem i z siatka terenu na GPU: najpierw te w zasiegu drzew (etapy 0 i 3), potem tylko z dalekim lasem;
    // w obu grupach od najblizszych (gdyby lista byla pelna, wypadna najdalsze).
    const double reach = params.distance + 40.0;
    m_items.clear();
    for (auto& [coord, e] : m_chunks) {
        if (e.terrainVertices == 0 || e.terrainResolution <= 0) continue;
        const double cx = std::clamp(camera.x, e.origin.x, e.origin.x + m_chunkSize);
        const double cz = std::clamp(camera.z, e.origin.z, e.origin.z + m_chunkSize);
        Item item{&e, glm::length(glm::dvec2(cx - camera.x, cz - camera.z)), world::kForestProxyNone};
        if (proxies) {
            const double fx = std::max(std::abs(camera.x - e.origin.x), std::abs(camera.x - e.origin.x - m_chunkSize));
            const double fz = std::max(std::abs(camera.z - e.origin.z), std::abs(camera.z - e.origin.z - m_chunkSize));
            const double fy = std::max(std::abs(camera.y - e.origin.y - e.heights.x), std::abs(camera.y - e.origin.y - e.heights.y)) + 64.0;
            item.wanted = wantedProxyLevel(e, item.distance, glm::length(glm::dvec3(fx, fy, fz)), params);
            if (item.wanted == world::kForestProxyNone && e.finest != world::kForestProxyNone) {
                destroyProxy(e);
                columnsChanged(e, vsm::kLevels - 1);
            }
        }
        if (item.distance <= reach || item.wanted != world::kForestProxyNone) m_items.push_back(item);
    }
    std::sort(m_items.begin(), m_items.end(), [](const Item& a, const Item& b) { return a.distance < b.distance; });
    if (m_items.size() > kMaxChunks) m_items.resize(kMaxChunks);
    const auto count = static_cast<std::uint32_t>(m_items.size());
    if (count == 0) return;

    // Wypiekanie dalekiego lasu: najpierw chunki bez kolumn, potem nieaktualne; do konca wypiekania stare kolumny.
    std::vector<std::pair<Entry*, std::uint32_t>> bakes;
    if (proxies) {
        for (const bool missing : {true, false})
            for (std::uint32_t i = 0; i < count && bakes.size() < kBakesPerFrame; ++i) {
                Entry& e = *m_items[i].entry;
                if (m_items[i].wanted == world::kForestProxyNone || missing != (e.finest == world::kForestProxyNone)) continue;
                if (!missing && e.finest == m_items[i].wanted && e.bakedVersion == e.version && e.bakedDensity == params.density &&
                    e.bakedMaps == m_canopyVersion)
                    continue;
                if (std::any_of(bakes.begin(), bakes.end(), [&](const auto& b) { return b.first == &e; })) continue;
                // Ta sama siatka i gestosc: zmienia sie tylko poziom, ktorego najdrobniejsze strony juz (albo jeszcze) nie maja.
                const bool same = !missing && e.bakedVersion == e.version && e.bakedDensity == params.density && e.bakedMaps == m_canopyVersion;
                columnsChanged(e, same ? std::min(m_shadowLevel + static_cast<std::uint32_t>(std::max(e.finest, m_items[i].wanted)), vsm::kLevels) - 1
                                       : vsm::kLevels - 1);
                destroyProxy(e);
                e.finest = m_items[i].wanted;
                e.proxyBytes = kProxyHeaderBytes + kProxyPageBytes * static_cast<VkDeviceSize>(world::forestProxyPages(e.mask, e.finest));
                e.proxy = m_renderer.createDeviceBuffer(e.proxyBytes, kAddressed);
                e.bakedVersion = e.version;
                e.bakedDensity = params.density;
                e.bakedMaps = m_canopyVersion;
                bakes.emplace_back(&e, i);
            }
    }

    auto* chunks = static_cast<GpuChunk*>(m_chunkListMapped[fi]);
    auto* proxyChunks = reinterpret_cast<GpuProxyChunk*>(chunks + kMaxChunks);
    std::uint32_t nearCount = 0, maxCells = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const Entry& e = *m_items[i].entry;
        GpuChunk& c = chunks[i];
        const glm::vec3 offset(e.origin - floatingOrigin);
        c.offset = glm::vec4(offset, static_cast<float>(e.terrainResolution));
        splitAddress(e.terrainVertices, c.vertices);
        splitAddress(m_renderer.bufferAddress(e.data), c.data);
        c.coord[0] = e.coord.x;
        c.coord[1] = e.coord.z;
        c.cells = e.cells;
        c.finest = static_cast<std::uint32_t>(e.finest); // tylko zapis: lista jest w pamieci bez cache
        // Zapas: drzewa z pasa sasiednich chunkow stoja na przedluzonym brzegu siatki.
        c.heights = glm::vec4(e.heights.x - 12.0f, e.heights.y + m_clusterTop + 10.0f, 0.0f, 0.0f);
        GpuProxyChunk& p = proxyChunks[i];
        p.offset = glm::vec4(offset, static_cast<float>(e.finest));
        splitAddress(e.proxy ? m_renderer.bufferAddress(e.proxy) : 0, p.data);
        p.coord[0] = e.coord.x;
        p.coord[1] = e.coord.z;
        if (e.finest != world::kForestProxyNone) {
            ++m_stats.proxyChunks;
            m_stats.proxyBytes += e.proxyBytes;
        }
        if (m_items[i].distance > reach) continue;
        nearCount = i + 1;
        maxCells = std::max(maxCells, e.cells * e.cells);
        m_stats.trees += static_cast<std::size_t>(e.cells) * e.cells * world::kForestCellTrees * world::kForestCellTrees;
    }
    m_stats.chunks = nearCount;
    m_stats.proxyBakes = bakes.size();
    m_renderer.flushMappedBuffer(m_chunkList[fi]);
    m_stats.cells = m_lastStats.cells;
    m_stats.visible = m_lastStats.visible;
    m_stats.present = m_lastStats.present;
    if (!bakes.empty()) bakeProxies(cmd, bakes, params.density);

    // Poprzednia klatka mogla jeszcze czytac liste komorek.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  0, VK_PIPELINE_STAGE_2_COPY_BIT, 0);
    const CullHeader header{glm::uvec4(0, 1, 1, 0), glm::uvec4(0), glm::uvec4(0, 1, 1, 0), glm::uvec4(6, 0, 0, 0)};
    vkCmdUpdateBuffer(cmd, m_state.buffer, 0, sizeof(header), &header);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    m_proxyActive = params.proxySwitch > 0.0f && m_stats.proxyChunks > 0;
    m_columnsActive = (params.shadowLevel < vsm::kLevels) && m_stats.proxyChunks > 0;
    m_proxyList = m_renderer.bufferAddress(m_chunkList[fi]) + sizeof(GpuChunk) * kMaxChunks;
    CullPush push{};
    push.camera = glm::vec4(glm::vec3(camera - floatingOrigin), static_cast<float>(count));
    push.params = glm::vec4(params.distance, params.density, params.shadowDistance, 0.0f);
    push.bounds = glm::vec4(m_clusterTop, m_clusterCrown, m_proxyActive ? params.proxySwitch : 0.0f, params.proxyReach);
    push.cfg = glm::uvec4(0u, kListCapacity, m_seed, params.occlusion ? 1u : 0u);
    splitAddress(m_renderer.bufferAddress(m_chunkList[fi]), push.chunks);
    splitAddress(m_renderer.bufferAddress(m_clusterKinds), push.kinds);
    splitAddress(m_renderer.bufferAddress(m_state), push.state);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    // Etap 0: komorki (watek na komorke, grupa na chunk).
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    if (nearCount > 0) vkCmdDispatch(cmd, (maxCells + 63) / 64, nearCount, 1);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    static_assert(sizeof(push) == sizeof(m_cullPush));
    std::memcpy(m_cullPush.data(), &push, sizeof(push));
    m_listCount = count;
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
    // Etap 4: daleki las - wezly kolumn wszystkich chunkow (rozlaczne dane z etapem 3, bez bariery).
    if (m_proxyActive && target.state != 0) {
        push.cfg.x = 4;
        splitAddress(target.state, push.instances);
        splitAddress(m_proxyList, push.header);
        vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, (static_cast<std::uint32_t>(world::kForestProxyNodes) + 63) / 64, m_listCount, 1);
        m_proxySecond = true;
    }
    copyStats(cmd);
}

bool TreeRenderer::canCastColumns() const {
    return m_pagePipeline != VK_NULL_HANDLE && m_canopy && hasClusterKinds() && m_chunkSize == world::kDefaultChunkSize;
}

void TreeRenderer::prepareShadowPages(VkCommandBuffer cmd) {
    if (!m_columnsActive || !m_pagePipeline) return;
    if (!m_pageList)
        m_pageList = m_renderer.createDeviceBuffer(sizeof(glm::uvec4) + sizeof(glm::uvec2) * kPagePairs,
                                                   kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, 0,
                  VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
    const glm::uvec4 draw(18u, 0u, 0u, 0u); // trzy sciany pudelka wezla
    vkCmdUpdateBuffer(cmd, m_pageList.buffer, 0, sizeof(draw), &draw);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    CullPush push;
    std::memcpy(&push, m_cullPush.data(), sizeof(push));
    push.cfg.x = 6;
    push.cfg.y = kPagePairs;
    splitAddress(m_proxyList, push.header);
    splitAddress(m_renderer.bufferAddress(m_pageList), push.kinds);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (static_cast<std::uint32_t>(world::kForestProxyNodes) + 63) / 64, m_listCount, 1);
    m_pagesReady = true; // bariere przed rysowaniem daje VirtualShadowMap::finish
}

void TreeRenderer::renderShadowPages(VkCommandBuffer cmd) {
    if (!m_pagesReady) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pagePipeline);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_proxyLayout, 0, 1, &frameSet, 0, nullptr);
    ProxyDrawPush push{};
    splitAddress(m_renderer.bufferAddress(m_pageList), push.list);
    splitAddress(m_proxyList, push.proxies);
    vkCmdPushConstants(cmd, m_proxyLayout, kDrawStages, 0, sizeof(push), &push);
    vkCmdDrawIndirect(cmd, m_pageList.buffer, 0, 1, sizeof(VkDrawIndirectCommand));
}

void TreeRenderer::cullOccluded(VkCommandBuffer cmd) {
    if (!m_proxySecond) return;
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    CullPush push;
    std::memcpy(&push, m_cullPush.data(), sizeof(push));
    push.cfg.x = 5;
    splitAddress(m_proxyList, push.header);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatchIndirect(cmd, m_state.buffer, offsetof(CullHeader, occluded));
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

void TreeRenderer::renderOccluded(VkCommandBuffer cmd) {
    if (!m_proxySecond) return;
    if (m_samples != m_renderer.sampleCount()) createProxyPipeline(); // zmiana MSAA
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_proxyPipeline);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_proxyLayout, 0, 1, &frameSet, 0, nullptr);
    ProxyDrawPush push{};
    splitAddress(m_renderer.bufferAddress(m_state) + sizeof(CullHeader) + sizeof(glm::uvec4) * (kListCapacity + VkDeviceSize(kProxyListCapacity)),
                 push.list);
    splitAddress(m_proxyList, push.proxies);
    vkCmdPushConstants(cmd, m_proxyLayout, kDrawStages, 0, sizeof(push), &push);
    vkCmdDrawIndirect(cmd, m_state.buffer, offsetof(CullHeader, draw), 1, sizeof(VkDrawIndirectCommand));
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
