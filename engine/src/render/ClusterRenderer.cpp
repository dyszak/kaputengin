#include "kaput/render/ClusterRenderer.h"
#include "kaput/render/ScreenEffects.h"

#include "kaput/core/Log.h"
#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <functional>

#include "shaders/cluster.frag.h"
#include "shaders/cluster.vert.h"
#include "shaders/cluster_classify.comp.h"
#include "shaders/cluster_cull.comp.h"
#include "shaders/cluster_page.vert.h"
#include "shaders/cluster_raster.comp.h"
#include "shaders/cluster_resolve.frag.h"
#include "shaders/cluster_velocity.frag.h"
#include "shaders/cluster_resolve.vert.h"
#include "shaders/cluster_vis.frag.h"
#include "shaders/cluster_voxel.comp.h"

namespace kaput {

namespace {

constexpr VkShaderStageFlags kDrawStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr VkBufferUsageFlags kAddressed = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr std::uint32_t kVerticesPerCluster = geometry::kClusterMaxTriangles * 3;

struct GpuVertex { // common/cluster.glsl: ClusterVertex
    glm::vec4 a, b, c;
};
struct GpuAsset { // ClusterAsset
    glm::vec4 bounds;
    std::uint32_t rootNode, levelCount, flags, voxels; // voxels: pierwszy poziom puli | liczba poziomow << 24
    glm::vec4 extra;                                    // x = wysokosc drzewa dla wiatru
};
static_assert(sizeof(GpuAsset) == 48);
struct GpuInstance { // ClusterInstance
    glm::vec4 posScale;
    glm::vec4 rotation;
    glm::uvec4 info;
    glm::vec4 params;
};
static_assert(sizeof(GpuInstance) == 64);
struct GpuInstanceExtra { // ClusterInstanceExtra (za instancjami w tym samym buforze)
    glm::vec4 prevPosition; // w: blok parametrow (bity uint)
    glm::vec4 prevRotation;
    glm::vec4 prevScale;
};
static_assert(sizeof(GpuInstanceExtra) == 48);
// GpuInstance::info.x (common/cluster.glsl): zasob + flagi; yzw = skala (bity float), posScale.w = najwieksza skala.
constexpr std::uint32_t kMeshMask = 0x003FFFFFu, kInstanceWind = 0x00400000u, kInstanceMoving = 0x00800000u, kInstanceSmallCull = 0x40000000u,
                        kInstanceHidden = 0x80000000u;
constexpr std::uint32_t kVelocityPass = 64; // common/cluster.glsl: kClusterVelocityPass
constexpr std::size_t kInstanceLimit = 0x0FFFFFFFu;
constexpr std::uint32_t kMaxMaterial = 63; // bity 24..29 (clusterMaterial)

struct CullPush { // cluster_cull.comp: Push
    glm::vec4 camera;
    glm::vec4 view;
    glm::uvec4 cfg;
    glm::uvec4 caps;
    std::uint32_t instances[2], assets[2], nodes[2], groups[2], clusters[2], state[2];
    glm::vec4 raster;
};
static_assert(sizeof(CullPush) == 128 && offsetof(CullPush, raster) == 112);
struct DrawPush { // common/cluster_draw.glsl: Push
    std::uint32_t state[2], instances[2], clusters[2], vertices[2], indices[2], triangles[2], groups[2], vis[2];
    glm::vec4 params;
};
static_assert(sizeof(DrawPush) == 80 && offsetof(DrawPush, params) == 64);
struct ClassifyPush { // cluster_classify.comp: Push
    std::uint32_t vis[2], tiles[2];
    glm::uvec2 size;
    std::uint32_t state[2], instances[2];
    std::uint32_t listBase, pad;
};
static_assert(sizeof(ClassifyPush) == 48);
struct ResolvePush { // common/cluster_resolve.glsl: Push
    std::uint32_t tiles[2], vis[2], state[2], instances[2], clusters[2], vertices[2], indices[2], triangles[2], groups[2];
    std::uint32_t material[2]; // x: przebieg materialu (0 = wbudowane cieniowanie); std430: vec4 params od 80 B
    glm::vec4 params;
    std::uint32_t paramBlocks[2], voxels[2];
};
static_assert(sizeof(ResolvePush) == ClusterRenderer::kResolvePushSize && offsetof(ResolvePush, params) == 80);
struct VoxelPush { // cluster_voxel.comp: Push
    std::uint32_t state[2], instances[2], vis[2], pool[2];
    glm::vec4 params;
};
static_assert(sizeof(VoxelPush) == 48);
struct VoxelPoolHeader { // common/cluster.glsl: VoxelPool (przed poziomami)
    glm::uvec4 sections; // bajty: siatka, cegielki, woksele; liczba poziomow
};
constexpr std::uint32_t kTileSize = 16; // common/cluster.glsl: kClusterTileSize
constexpr int kDebugOverdraw = 5;       // common/cluster.glsl: kClusterDebugOverdraw

struct StateHeader { // common/cluster.glsl: ClusterState (bez list)
    glm::uvec4 commands[11];
    glm::uvec4 queues[ClusterRenderer::kStages];
    glm::uvec4 occluded;
    glm::uvec4 counters;
    glm::uvec4 counters2;
    glm::uvec4 generated;
    glm::uvec4 generatedInfo;
    glm::uvec4 voxelDispatch;
    glm::uvec4 voxelInfo;
    glm::uvec4 voxelPool;
    glm::uvec4 proxyInfo;
};
static_assert(sizeof(StateHeader) == 704);
constexpr std::uint32_t kSoftwareCommand = 10; // common/cluster.glsl: kClusterSoftwareCommand
constexpr std::uint32_t kShadowBackCommand = 6; // common/cluster.glsl: kClusterShadowBackCommand
constexpr VkDeviceSize kQueuesOffset = offsetof(StateHeader, queues);
constexpr VkDeviceSize kOccludedOffset = offsetof(StateHeader, occluded);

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

constexpr VkAccessFlags2 kStorageRW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

// Wysokosc BVH grup (liczba etapow przejscia: korzen + kolejne poziomy wezlow).
std::uint32_t bvhHeight(const geometry::ClusterMesh& m) {
    std::function<std::uint32_t(std::uint32_t)> height = [&](std::uint32_t n) -> std::uint32_t {
        const geometry::ClusterNode& node = m.nodes[n];
        if (node.group >= 0) return 1;
        std::uint32_t h = 0;
        for (std::uint32_t i = 0; i < node.childCount; ++i) h = std::max(h, height(node.childOffset + i));
        return h + 1;
    };
    std::uint32_t h = 1;
    for (std::uint32_t r = 0; r < m.levelCount && r < m.nodes.size(); ++r) h = std::max(h, height(r));
    return h;
}

} // namespace

ClusterRenderer::ClusterRenderer(Renderer& renderer) : m_renderer(renderer) {
    VkDevice dev = renderer.device();
    const VkDescriptorSetLayout frameLayout = renderer.frameSetLayout();
    const VkPushConstantRange drawRange{kDrawStages, 0, sizeof(DrawPush)};
    const VkPipelineLayoutCreateInfo layoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                .setLayoutCount = 1,
                                                .pSetLayouts = &frameLayout,
                                                .pushConstantRangeCount = 1,
                                                .pPushConstantRanges = &drawRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));
    const VkPushConstantRange cullRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullPush)};
    const VkPipelineLayoutCreateInfo cullLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                    .setLayoutCount = 1,
                                                    .pSetLayouts = &frameLayout,
                                                    .pushConstantRangeCount = 1,
                                                    .pPushConstantRanges = &cullRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &cullLayoutInfo, nullptr, &m_cullLayout));
    const VkShaderModule cs = vk::createShaderModule(dev, kSpv_cluster_cull_comp);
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

    const VkPushConstantRange classifyRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(ClassifyPush)};
    const VkPipelineLayoutCreateInfo classifyLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                        .pushConstantRangeCount = 1,
                                                        .pPushConstantRanges = &classifyRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &classifyLayoutInfo, nullptr, &m_classifyLayout));
    const VkShaderModule classifyModule = vk::createShaderModule(dev, kSpv_cluster_classify_comp);
    const VkComputePipelineCreateInfo classifyInfo{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = classifyModule,
                  .pName = "main"},
        .layout = m_classifyLayout,
    };
    KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &classifyInfo, nullptr, &m_classify));
    vkDestroyShaderModule(dev, classifyModule, nullptr);
    const VkPushConstantRange resolveRange{kDrawStages, 0, sizeof(ResolvePush)};
    const VkPipelineLayoutCreateInfo resolveLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                       .setLayoutCount = 1,
                                                       .pSetLayouts = &frameLayout,
                                                       .pushConstantRangeCount = 1,
                                                       .pPushConstantRanges = &resolveRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &resolveLayoutInfo, nullptr, &m_resolveLayout));
    if (renderer.context().int64Atomics()) {
        const VkPushConstantRange rasterRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(DrawPush)};
        const VkPipelineLayoutCreateInfo rasterLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                          .setLayoutCount = 1,
                                                          .pSetLayouts = &frameLayout,
                                                          .pushConstantRangeCount = 1,
                                                          .pPushConstantRanges = &rasterRange};
        KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &rasterLayoutInfo, nullptr, &m_rasterLayout));
        const VkShaderModule rasterModule = vk::createShaderModule(dev, kSpv_cluster_raster_comp);
        const VkComputePipelineCreateInfo rasterInfo{
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                      .module = rasterModule,
                      .pName = "main"},
            .layout = m_rasterLayout,
        };
        KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &rasterInfo, nullptr, &m_rasterPipeline));
        vkDestroyShaderModule(dev, rasterModule, nullptr);

        const VkPushConstantRange voxelRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(VoxelPush)};
        const VkPipelineLayoutCreateInfo voxelLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                         .setLayoutCount = 1,
                                                         .pSetLayouts = &frameLayout,
                                                         .pushConstantRangeCount = 1,
                                                         .pPushConstantRanges = &voxelRange};
        KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &voxelLayoutInfo, nullptr, &m_voxelLayout));
        const VkShaderModule voxelModule = vk::createShaderModule(dev, kSpv_cluster_voxel_comp);
        const VkComputePipelineCreateInfo voxelInfo{
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                      .module = voxelModule,
                      .pName = "main"},
            .layout = m_voxelLayout,
        };
        KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &voxelInfo, nullptr, &m_voxelPipeline));
        vkDestroyShaderModule(dev, voxelModule, nullptr);
    }
    createPipelines();

    const VkDeviceSize items =
        2ull * kQueueCapacity + 2ull * kDrawCapacity + 4ull * kShadowCapacity + kOccludedCapacity + 2ull * kVoxelCapacity;
    m_state = renderer.createDeviceBuffer(sizeof(StateHeader) + items * sizeof(glm::uvec2),
                                          kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (std::uint32_t i = 0; i < Renderer::kFramesInFlight; ++i)
        m_readback[i] = renderer.createReadbackBuffer(sizeof(StateHeader) + sizeof(glm::uvec4), &m_readbackMapped[i]);
}

ClusterRenderer::~ClusterRenderer() {
    m_renderer.waitIdle();
    destroyPipelines();
    VkDevice dev = m_renderer.device();
    vkDestroyPipeline(dev, m_cull, nullptr);
    vkDestroyPipeline(dev, m_classify, nullptr);
    if (m_rasterPipeline) vkDestroyPipeline(dev, m_rasterPipeline, nullptr);
    if (m_rasterLayout) vkDestroyPipelineLayout(dev, m_rasterLayout, nullptr);
    if (m_voxelPipeline) vkDestroyPipeline(dev, m_voxelPipeline, nullptr);
    if (m_voxelLayout) vkDestroyPipelineLayout(dev, m_voxelLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_cullLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_classifyLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_resolveLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
    for (GpuBuffer* b : {&m_vertices, &m_indices, &m_triangles, &m_clusters, &m_groups, &m_nodes, &m_assets, &m_state,
                         &m_vis, &m_tiles, &m_voxelPool})
        m_renderer.destroyBuffer(*b);
    m_renderer.destroyBuffer(m_instanceBuffer);
    for (GpuBuffer& b : m_instanceStaging) m_renderer.destroyBuffer(b);
    for (GpuBuffer& b : m_readback) m_renderer.destroyBuffer(b);
}

void ClusterRenderer::createPipelines() {
    VkDevice dev = m_renderer.device();
    m_samples = m_renderer.sampleCount();
    vk::GraphicsPipelineDesc main;
    main.vertexSpirv = kSpv_cluster_vert;
    main.fragmentSpirv = kSpv_cluster_frag;
    main.layout = m_layout;
    main.colorFormat = m_renderer.sceneColorFormat();
    main.depthFormat = m_renderer.depthFormat();
    main.samples = m_samples;
    main.cullMode = VK_CULL_MODE_NONE; // liscie dwustronne (siatki jednostronne odrzuca stozek normalnych)
    m_pipeline = vk::createGraphicsPipeline(dev, main);

    vk::GraphicsPipelineDesc shadow;
    shadow.vertexSpirv = kSpv_cluster_vert;
    // Bez shadera fragmentow: sama glebia (liscie z trojkatow, bez alpha testu).
    shadow.layout = m_layout;
    shadow.depthFormat = m_renderer.shadowFormat();
    shadow.cullMode = VK_CULL_MODE_NONE;
    shadow.depthBiasConstant = -1.0f; // reverse-Z: odsuwamy od slonca
    shadow.depthBiasSlope = -2.0f;
    shadow.depthClamp = m_renderer.context().depthClampSupported();
    m_shadowPipeline = vk::createGraphicsPipeline(dev, shadow);
    if (m_renderer.context().clipDistance()) {
        shadow.vertexSpirv = kSpv_cluster_page_vert;
        m_pagePipeline = vk::createGraphicsPipeline(dev, shadow);
    }

    if (m_renderer.context().int64Atomics()) {
        // Bufor widocznosci: bez zalacznikow (zapis atomowy do bufora), bez MSAA.
        vk::GraphicsPipelineDesc vis;
        vis.vertexSpirv = kSpv_cluster_vert;
        vis.fragmentSpirv = kSpv_cluster_vis_frag;
        vis.layout = m_layout;
        vis.cullMode = VK_CULL_MODE_NONE;
        vis.depthTest = false;
        vis.depthWrite = false;
        m_visPipeline = vk::createGraphicsPipeline(dev, vis);

        vk::GraphicsPipelineDesc resolve;
        resolve.vertexSpirv = kSpv_cluster_resolve_vert;
        resolve.fragmentSpirv = kSpv_cluster_resolve_frag;
        resolve.layout = m_resolveLayout;
        resolve.colorFormat = m_renderer.sceneColorFormat();
        resolve.depthFormat = m_renderer.depthFormat();
        resolve.samples = m_samples;
        resolve.cullMode = VK_CULL_MODE_NONE;
        m_resolvePipeline = vk::createGraphicsPipeline(dev, resolve);

        // Wektory ruchu ruchomych instancji (przebieg ruchu: format ScreenEffects, bez glebi, 1 probka).
        vk::GraphicsPipelineDesc velocity;
        velocity.vertexSpirv = kSpv_cluster_resolve_vert;
        velocity.fragmentSpirv = kSpv_cluster_velocity_frag;
        velocity.layout = m_resolveLayout;
        velocity.colorFormat = ScreenEffects::kVelocityFormat;
        velocity.cullMode = VK_CULL_MODE_NONE;
        velocity.depthTest = false;
        velocity.depthWrite = false;
        m_velocityPipeline = vk::createGraphicsPipeline(dev, velocity);
    }
}

void ClusterRenderer::destroyPipelines() {
    VkDevice dev = m_renderer.device();
    for (VkPipeline* p : {&m_pipeline, &m_shadowPipeline, &m_pagePipeline, &m_visPipeline, &m_resolvePipeline, &m_velocityPipeline}) {
        if (!*p) continue;
        VkPipeline old = *p;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
        *p = VK_NULL_HANDLE;
    }
}

std::uint32_t ClusterRenderer::addMesh(geometry::ClusterMesh mesh, bool backfaceCulling, bool foliage,
                                       geometry::VoxelMesh voxels) {
    Mesh m;
    m.height = bvhHeight(mesh);
    m.data = std::move(mesh);
    m.voxels = std::move(voxels);
    m.backface = backfaceCulling;
    m.foliage = foliage;
    m_meshes.push_back(std::move(m));
    m_poolDirty = true;
    m_fullUpload.fill(true); // indeksy zasobow instancji sa obcinane do liczby zasobow
    return static_cast<std::uint32_t>(m_meshes.size() - 1);
}

void ClusterRenderer::setInstanceGenerator(std::uint32_t capacity, InstanceGenerator generator) {
    m_generator = std::move(generator);
    m_generatedCapacity = m_generator ? std::min(capacity, static_cast<std::uint32_t>(kInstanceLimit / 2)) : 0u;
}

bool ClusterRenderer::canDraw() const {
    return m_cull && m_pipeline && m_clusters && !m_poolDirty && m_renderer.frameNumber() > m_poolFrame;
}

void ClusterRenderer::markDirty(InstanceId id) {
    for (std::uint32_t f = 0; f < Renderer::kFramesInFlight; ++f) {
        if (m_fullUpload[f]) continue;
        m_dirty[f].push_back(id);
        if (m_dirty[f].size() > m_instances.size() / 4 + 64) { // taniej przepisac calosc
            m_fullUpload[f] = true;
            m_dirty[f].clear();
        }
    }
}

ClusterRenderer::InstanceId ClusterRenderer::createInstance(const ClusterInstance& instance) {
    InstanceId id;
    if (!m_free.empty()) {
        id = m_free.back();
        m_free.pop_back();
        m_instances[id] = instance;
        m_alive[id] = 1;
    } else {
        // Wpis listy: instancja w 28 bitach (cluster.glsl: kClusterInstanceMask).
        if (m_instances.size() >= kInstanceLimit) return kNoInstance;
        id = static_cast<InstanceId>(m_instances.size());
        m_instances.push_back(instance);
        m_alive.push_back(1);
    }
    ++m_live;
    if (instance.moving) ++m_moving;
    if (instance.wind) ++m_windy;
    markDirty(id);
    addShadowDirty(instance);
    return id;
}

void ClusterRenderer::updateInstance(InstanceId id, const ClusterInstance& instance) {
    if (id >= m_instances.size() || !m_alive[id] || m_instances[id] == instance) return;
    m_moving += std::size_t(instance.moving) - std::size_t(m_instances[id].moving);
    m_windy += std::size_t(instance.wind) - std::size_t(m_instances[id].wind);
    const ClusterInstance& old = m_instances[id];
    if (old.position != instance.position || old.rotation != instance.rotation || old.scale != instance.scale ||
        old.mesh != instance.mesh || old.drawDistance != instance.drawDistance || old.wind != instance.wind) {
        addShadowDirty(old);
        addShadowDirty(instance);
    }
    m_instances[id] = instance;
    markDirty(id);
}

// Obrys instancji (kula zasobu + wychylenie na wietrze) - strony cieni pod nim sa nieaktualne.
void ClusterRenderer::addShadowDirty(const ClusterInstance& in) {
    if (in.mesh >= m_meshes.size()) return;
    const glm::vec4& b = m_meshes[in.mesh].data.bounds;
    const glm::vec3 s = glm::max(in.scale, glm::vec3(1e-4f));
    const glm::dvec3 center = in.position + glm::dvec3(glm::normalize(in.rotation) * (s * glm::vec3(b)));
    const float top = std::max(s.x, std::max(s.y, s.z));
    const double r = static_cast<double>(b.w * top) + (in.wind ? static_cast<double>(0.05f * (b.y + b.w) * top) + 0.3 : 0.0);
    m_shadowDirty.add(center - r, center + r);
}

void ClusterRenderer::destroyInstance(InstanceId id) {
    if (id >= m_instances.size() || !m_alive[id]) return;
    m_alive[id] = 0;
    m_free.push_back(id);
    --m_live;
    if (m_instances[id].moving) --m_moving;
    if (m_instances[id].wind) --m_windy;
    addShadowDirty(m_instances[id]);
    m_instances[id].wind = false;
    m_instances[id].moving = false;
    markDirty(id);
}

void ClusterRenderer::clearInstances() {
    m_instances.clear();
    m_alive.clear();
    m_free.clear();
    m_live = 0;
    m_moving = 0;
    m_windy = 0;
    m_shadowDirty.addAll();
    for (std::uint32_t f = 0; f < Renderer::kFramesInFlight; ++f) {
        m_dirty[f].clear();
        m_fullUpload[f] = true;
    }
}

void ClusterRenderer::rebuildPool() {
    ++m_poolVersion;
    // Jedna pula wszystkich zasobow; indeksy przesuniete na globalne (shader nie zna zasobu klastra).
    std::vector<GpuVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint8_t> triangles;
    std::vector<geometry::MeshCluster> clusters;
    std::vector<geometry::ClusterGroup> groups;
    std::vector<geometry::ClusterNode> nodes;
    std::vector<GpuAsset> assets;
    // Woksele (1.10): poziomy z globalnymi przesunieciami, siatki, cegielki (dataOffset globalny), woksele.
    std::vector<geometry::VoxelLevel> voxelLevels;
    std::vector<std::uint32_t> voxelGrid, voxelData;
    std::vector<geometry::VoxelBrick> voxelBricks;
    m_stages = 0;
    for (const Mesh& mesh : m_meshes) {
        const geometry::ClusterMesh& m = mesh.data;
        const auto vertexBase = static_cast<std::uint32_t>(vertices.size());
        const auto indexBase = static_cast<std::uint32_t>(indices.size());
        const auto triangleBase = static_cast<std::uint32_t>(triangles.size());
        const auto clusterBase = static_cast<std::uint32_t>(clusters.size());
        const auto groupBase = static_cast<std::uint32_t>(groups.size());
        const auto nodeBase = static_cast<std::uint32_t>(nodes.size());
        for (std::size_t i = 0; i < m.vertices.size(); ++i) {
            const geometry::Vertex& v = m.vertices[i];
            const glm::vec4 extra = i < m.extra.size() ? m.extra[i] : glm::vec4(0.0f, 0.0f, 0.0f, -1.0f);
            vertices.push_back({glm::vec4(v.position, v.uv.x), glm::vec4(v.normal, v.uv.y), extra});
        }
        for (std::uint32_t idx : m.clusterVertices) indices.push_back(idx + vertexBase);
        triangles.insert(triangles.end(), m.clusterTriangles.begin(), m.clusterTriangles.end());
        for (geometry::MeshCluster c : m.clusters) {
            c.vertexOffset += indexBase;
            c.triangleOffset += triangleBase;
            c.group += groupBase;
            if (c.refined >= 0) c.refined += static_cast<std::int32_t>(groupBase);
            clusters.push_back(c);
        }
        for (geometry::ClusterGroup g : m.groups) {
            g.clusterOffset += clusterBase;
            groups.push_back(g);
        }
        for (geometry::ClusterNode n : m.nodes) {
            if (n.group >= 0) n.group += static_cast<std::int32_t>(groupBase);
            else n.childOffset += nodeBase;
            nodes.push_back(n);
        }
        std::uint32_t voxelInfo = 0;
        if (!mesh.voxels.empty() && voxelLevels.size() < 0xFFFFFFu) {
            const geometry::VoxelMesh& vm = mesh.voxels;
            voxelInfo = static_cast<std::uint32_t>(voxelLevels.size()) | (static_cast<std::uint32_t>(vm.levels.size()) << 24);
            const auto gridBase = static_cast<std::uint32_t>(voxelGrid.size());
            const auto brickBase = static_cast<std::uint32_t>(voxelBricks.size());
            const auto dataBase = static_cast<std::uint32_t>(voxelData.size());
            for (geometry::VoxelLevel l : vm.levels) {
                l.gridOffset += gridBase;
                l.brickOffset += brickBase;
                voxelLevels.push_back(l);
            }
            for (std::uint32_t g : vm.grid) voxelGrid.push_back(g); // indeksy cegielek wzgledem poziomu
            for (geometry::VoxelBrick b : vm.bricks) {
                b.dataOffset += dataBase;
                voxelBricks.push_back(b);
            }
            voxelData.insert(voxelData.end(), vm.voxels.begin(), vm.voxels.end());
        }
        // Wysokosc drzewa = najwieksze ugiecie w danych wiatru (wysokosc x h^2, h = 1 na czubku; TreeGeometry). Nie z polozen:
        // powiekszone liscie grubszych poziomow wystaja ponad drzewo.
        float windHeight = 0.0f;
        for (std::size_t i = 0; i < std::min(m.extra.size(), m.vertices.size()); ++i)
            windHeight = std::max(windHeight, m.extra[i].x);
        assets.push_back({m.bounds, nodeBase, m.levelCount, (mesh.backface ? 1u : 0u) | (mesh.foliage ? 2u : 0u), voxelInfo,
                          glm::vec4(windHeight, 0.0f, 0.0f, 0.0f)});
        m_stages = std::max(m_stages, mesh.height);
    }
    m_stages = std::min(m_stages, kStages - 1);
    triangles.resize((triangles.size() + 3) & ~std::size_t(3), 0);
    for (GpuBuffer* b : {&m_vertices, &m_indices, &m_triangles, &m_clusters, &m_groups, &m_nodes, &m_assets, &m_voxelPool})
        m_renderer.destroyBuffer(*b);
    if (clusters.empty()) return;
    if (clusters.size() > (1u << 21)) // cluster.glsl: kClusterPageClusterMask
        log::error("Pula klastrow: {} (najwyzej 2097152 z wirtualnymi cieniami)", clusters.size());
    if (!voxelLevels.empty()) {
        auto align16 = [](std::size_t v) { return (v + 15) & ~std::size_t(15); };
        const std::size_t levelsEnd = sizeof(VoxelPoolHeader) + voxelLevels.size() * sizeof(geometry::VoxelLevel);
        const std::size_t gridAt = align16(levelsEnd);
        const std::size_t bricksAt = align16(gridAt + voxelGrid.size() * sizeof(std::uint32_t));
        const std::size_t dataAt = align16(bricksAt + voxelBricks.size() * sizeof(geometry::VoxelBrick));
        std::vector<std::uint8_t> pool(align16(dataAt + voxelData.size() * sizeof(std::uint32_t)), 0);
        const VoxelPoolHeader header{glm::uvec4(gridAt, bricksAt, dataAt, voxelLevels.size())};
        std::memcpy(pool.data(), &header, sizeof(header));
        std::memcpy(pool.data() + sizeof(header), voxelLevels.data(), voxelLevels.size() * sizeof(geometry::VoxelLevel));
        std::memcpy(pool.data() + gridAt, voxelGrid.data(), voxelGrid.size() * sizeof(std::uint32_t));
        std::memcpy(pool.data() + bricksAt, voxelBricks.data(), voxelBricks.size() * sizeof(geometry::VoxelBrick));
        std::memcpy(pool.data() + dataAt, voxelData.data(), voxelData.size() * sizeof(std::uint32_t));
        m_voxelPool = m_renderer.createBuffer(pool.data(), pool.size(), kAddressed);
    }
    auto upload = [&](const auto& v) {
        return m_renderer.createBuffer(v.data(), v.size() * sizeof(v[0]), kAddressed);
    };
    m_vertices = upload(vertices);
    m_indices = upload(indices);
    m_triangles = upload(triangles);
    m_clusters = upload(clusters);
    m_groups = upload(groups);
    m_nodes = upload(nodes);
    m_assets = upload(assets);
}

std::uint32_t ClusterRenderer::itemBase(std::uint32_t list) const { // jak cluster_cull.comp: itemBase
    const std::uint32_t q2 = 2 * kQueueCapacity;
    if (list == 0) return q2;
    if (list <= 4) return q2 + kDrawCapacity + (list - 1) * kShadowCapacity;
    if (list == 5) return q2 + kDrawCapacity + 4 * kShadowCapacity;
    if (list == 6) return q2 + 2 * kDrawCapacity + 4 * kShadowCapacity;
    return q2 + 2 * kDrawCapacity + 4 * kShadowCapacity + kOccludedCapacity; // 7: wpisy wokseli (po 2 elementy)
}

void ClusterRenderer::prepare(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const world::WorldPos& camera,
                              float proj, float znear, float screenHeight, const ClusterParams& params, bool occlusion) {
    m_ready = false;
    m_occlusion = false;
    m_stats = {};
    m_stats.meshes = m_meshes.size();
    m_stats.instances = m_live;
    const std::uint32_t fi = m_renderer.frameIndex();
    if (m_readbackValid[fi]) {
        m_renderer.invalidateMappedBuffer(m_readback[fi]);
        StateHeader h;
        std::memcpy(&h, m_readbackMapped[fi], sizeof(h));
        m_lastStats.clusters = h.counters.x;
        m_lastStats.triangles = h.counters.y;
        m_lastStats.occluded = h.counters.z;
        m_lastStats.nodes = h.counters.w;
        m_lastStats.visibleInstances = h.counters2.x;
        m_lastStats.shadowClusters = h.counters2.y;
        m_lastStats.shadowTriangles = h.counters2.z;
        m_lastStats.softwareClusters = h.counters2.w;
        m_lastStats.generatedInstances = std::min(h.generated.w, h.generatedInfo.y);
        m_lastStats.voxelInstances = h.voxelInfo.w;
        const std::size_t proxyEntries = std::min(h.proxyInfo.w, h.voxelPool.z);
        m_lastStats.voxelPixels = (std::size_t(h.voxelPool.z) - proxyEntries) * 32; // wpisy po 32 piksele (common/cluster.glsl)
        m_lastStats.proxyNodes = h.proxyInfo.z;
        m_lastStats.proxyPixels = proxyEntries * 32;
        m_lastStats.overflow = h.generatedInfo.z | (h.generated.w > h.generatedInfo.y ? 16u : 0u);
        m_readbackValid[fi] = false;
    }
    if (m_tilesReadback[fi]) {
        glm::uvec4 tiles;
        std::memcpy(&tiles, static_cast<const char*>(m_readbackMapped[fi]) + sizeof(StateHeader), sizeof(tiles));
        m_lastStats.tiles = tiles.y;
        m_tilesReadback[fi] = false;
    } else {
        m_lastStats.tiles = 0;
    }
    m_stats.visibleInstances = m_lastStats.visibleInstances;
    m_stats.nodes = m_lastStats.nodes;
    m_stats.clusters = m_lastStats.clusters;
    m_stats.triangles = m_lastStats.triangles;
    m_stats.shadowClusters = m_lastStats.shadowClusters;
    m_stats.shadowTriangles = m_lastStats.shadowTriangles;
    m_stats.softwareClusters = m_lastStats.softwareClusters;
    m_stats.occluded = m_lastStats.occluded;
    m_stats.tiles = m_lastStats.tiles;
    m_stats.generatedInstances = m_lastStats.generatedInstances;
    m_stats.voxelInstances = m_lastStats.voxelInstances;
    m_stats.voxelPixels = m_lastStats.voxelPixels;
    m_stats.proxyNodes = m_lastStats.proxyNodes;
    m_stats.proxyPixels = m_lastStats.proxyPixels;
    m_stats.overflow = m_lastStats.overflow;
    m_generated = false;
    m_visibility = false;
    m_wantVisibility = params.visibilityBuffer && m_renderer.context().int64Atomics();
    if (m_samples != m_renderer.sampleCount()) { // zmiana MSAA
        destroyPipelines();
        createPipelines();
    }
    if (m_poolDirty) { // wyslanie puli wykona sie na poczatku nastepnej klatki
        rebuildPool();
        m_poolDirty = false;
        m_poolFrame = m_renderer.frameNumber();
    }
    const bool generate = m_generator && m_generatedCapacity > 0;
    if (!m_clusters || (m_live == 0 && !generate) || m_renderer.frameNumber() <= m_poolFrame) return;

    // Instancje (wzgledem floating origin): bufor posredni per klatka w locie (mapowany), z niego kopie do bufora
    // instancji na GPU. Przepisywane tylko zmienione sloty - calosc po zmianie origin, powiekszeniu buforow albo
    // wielu zmianach.
    const auto count = static_cast<std::uint32_t>(m_instances.size());
    bool full = m_fullUpload[fi] || m_uploadOrigin[fi] != floatingOrigin;
    if (m_instanceCapacity[fi] < count || !m_instanceStaging[fi]) {
        m_renderer.destroyBuffer(m_instanceStaging[fi]);
        const std::uint32_t capacity = std::max(count + count / 2, 1024u);
        // Instancje, za nimi poprzednie transformacje (wektory ruchu, ClusterPrevInstances).
        m_instanceStaging[fi] = m_renderer.createMappedBuffer((sizeof(GpuInstance) + sizeof(GpuInstanceExtra)) * capacity,
                                                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &m_instanceMapped[fi]);
        m_instanceCapacity[fi] = capacity;
        full = true;
    }
    if (m_cpuCapacity < count || m_totalCapacity != m_cpuCapacity + m_generatedCapacity || !m_instanceBuffer) {
        m_renderer.destroyBuffer(m_instanceBuffer);
        m_cpuCapacity = std::max({m_cpuCapacity, count + count / 2, 1024u});
        m_totalCapacity = m_cpuCapacity + m_generatedCapacity;
        m_instanceBuffer = m_renderer.createDeviceBuffer((sizeof(GpuInstance) + sizeof(GpuInstanceExtra)) * m_totalCapacity,
                                                         kAddressed | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        // Pozostale klatki tez musza przepisac calosc (nowy bufor jest pusty).
        m_fullUpload.fill(true);
        for (auto& d : m_dirty) d.clear();
        full = true;
    }
    auto* gpu = static_cast<GpuInstance*>(m_instanceMapped[fi]);
    auto* gpuExtra = reinterpret_cast<GpuInstanceExtra*>(gpu + m_instanceCapacity[fi]);
    const auto lastMesh = static_cast<std::uint32_t>(m_meshes.size() - 1);
    auto pack = [&](std::uint32_t i) {
        const ClusterInstance& in = m_instances[i];
        const glm::quat q = glm::normalize(in.rotation);
        const glm::vec3 s = glm::max(in.scale, glm::vec3(1e-4f));
        std::uint32_t info = (std::min(in.mesh, lastMesh) & kMeshMask) | (std::min(in.material, kMaxMaterial) << 24);
        if (in.smallObjectCulling) info |= kInstanceSmallCull;
        if (!m_alive[i]) info |= kInstanceHidden;
        if (in.moving) info |= kInstanceMoving;
        if (in.wind) info |= kInstanceWind;
        glm::uvec4 bits(info, 0u, 0u, 0u);
        std::memcpy(&bits.y, &s, sizeof(s));
        gpu[i] = {glm::vec4(glm::vec3(in.position - floatingOrigin), std::max(s.x, std::max(s.y, s.z))),
                  glm::vec4(q.x, q.y, q.z, q.w), bits, glm::vec4(in.params, std::max(in.drawDistance, 0.0f))};
        const glm::quat pq = in.moving ? glm::normalize(in.prevRotation) : q;
        float block = 0.0f;
        std::memcpy(&block, &in.paramBlock, sizeof(block));
        gpuExtra[i] = {glm::vec4(in.moving ? glm::vec3(in.prevPosition - floatingOrigin) : glm::vec3(gpu[i].posScale), block),
                       glm::vec4(pq.x, pq.y, pq.z, pq.w),
                       glm::vec4(in.moving ? glm::max(in.prevScale, glm::vec3(1e-4f)) : s, 0.0f)};
    };
    std::vector<VkBufferCopy> copies;
    const VkDeviceSize stagingExtras = sizeof(GpuInstance) * m_instanceCapacity[fi];
    const VkDeviceSize deviceExtras = sizeof(GpuInstance) * m_totalCapacity;
    auto copyRange = [&](std::uint32_t first, std::uint32_t n) {
        if (n == 0) return;
        copies.push_back({sizeof(GpuInstance) * first, sizeof(GpuInstance) * first, sizeof(GpuInstance) * n});
        copies.push_back({stagingExtras + sizeof(GpuInstanceExtra) * first, deviceExtras + sizeof(GpuInstanceExtra) * first,
                          sizeof(GpuInstanceExtra) * n});
    };
    if (full) {
        for (std::uint32_t i = 0; i < count; ++i) pack(i);
        copyRange(0, count);
        m_stats.uploadedInstances = count;
    } else {
        for (const InstanceId id : m_dirty[fi])
            if (id < count) {
                pack(id);
                copyRange(id, 1);
            }
        m_stats.uploadedInstances = m_dirty[fi].size();
    }
    m_dirty[fi].clear();
    m_fullUpload[fi] = false;
    m_uploadOrigin[fi] = floatingOrigin;
    m_renderer.flushMappedBuffer(m_instanceStaging[fi]);
    m_frameInstances = m_renderer.bufferAddress(m_instanceBuffer);
    m_frameExtras = m_frameInstances + deviceExtras;

    // Poprzednia klatka mogla jeszcze czytac listy i polecenia.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  0, VK_PIPELINE_STAGE_2_COPY_BIT, 0);
    if (!copies.empty())
        vkCmdCopyBuffer(cmd, m_instanceStaging[fi].buffer, m_instanceBuffer.buffer, static_cast<std::uint32_t>(copies.size()),
                        copies.data());
    StateHeader header{};
    for (glm::uvec4& c : header.commands) c = glm::uvec4(kVerticesPerCluster, 0u, 0u, 0u);
    for (std::uint32_t k = 0; k < 4; ++k) header.commands[kShadowBackCommand + k].w = kShadowCapacity / 2; // 2. polowa
    if (m_renderer.virtualShadows()) // strony: jedna lista na cala pojemnosc czterech kaskad
        header.commands[kShadowBackCommand].w = kShadowCapacity * 2;
    header.commands[kSoftwareCommand] = glm::uvec4(0u, 0u, 1u, 0u); // dispatch rastra programowego (w = licznik)
    for (glm::uvec4& q : header.queues) q = glm::uvec4(0u, 1u, 1u, 0u);
    header.occluded = glm::uvec4(0u, 1u, 1u, 0u);
    header.generated = glm::uvec4(0u, 1u, 1u, 0u);
    header.generatedInfo = glm::uvec4(m_cpuCapacity, generate ? m_generatedCapacity : 0u, 0u, 0u);
    // Woksele (1.10) tylko z buforem widocznosci (rasterize - te same warunki co raster programowy).
    const VkExtent2D sceneExt = m_renderer.sceneExtent();
    m_voxels = params.voxels && m_wantVisibility && m_visPipeline && m_resolvePipeline && m_voxelPipeline && m_voxelPool &&
               sceneExt.width > 0 && sceneExt.height > 0;
    m_proxies = params.forestProxies != 0 && generate && m_wantVisibility && m_visPipeline && m_resolvePipeline &&
                m_voxelPipeline && sceneExt.width > 0 && sceneExt.height > 0;
    header.proxyInfo = glm::uvec4(static_cast<std::uint32_t>(params.forestProxies & 0xffffffffu),
                                  static_cast<std::uint32_t>(params.forestProxies >> 32), 0u, 0u);
    const float voxelThreshold = std::max(params.voxelPixels, 0.05f) / std::max(screenHeight, 1.0f);
    std::uint32_t voxelThresholdBits = 0;
    std::memcpy(&voxelThresholdBits, &voxelThreshold, sizeof(voxelThresholdBits));
    header.voxelDispatch = glm::uvec4(0u, 0u, 1u, 0u); // x, y = atomicMax w etapie 0 (pusta lista - zero grup)
    const std::uint32_t voxelLevels = (1u + params.voxelMinLevel) | (params.voxelNearLevel << 8) | (params.voxelNearVisible << 16);
    header.voxelInfo = glm::uvec4(kVoxelCapacity, voxelThresholdBits, m_voxels ? voxelLevels : 0u, 0u);
    if (m_voxelPool) {
        const VkDeviceAddress pool = m_renderer.bufferAddress(m_voxelPool);
        header.voxelPool = glm::uvec4(static_cast<std::uint32_t>(pool & 0xffffffffu), static_cast<std::uint32_t>(pool >> 32), 0u,
                                      itemBase(7));
    } else {
        header.voxelPool = glm::uvec4(0u, 0u, 0u, itemBase(7));
    }
    vkCmdUpdateBuffer(cmd, m_state.buffer, 0, sizeof(header), &header);
    // Instancje czytaja takze shadery rysowania (pozniej w klatce).
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  kStorageRW);

    // Instancje generowane na GPU (las) - za instancjami CPU.
    if (generate) {
        GeneratedInstances target;
        target.instances = m_frameInstances;
        target.extras = m_frameExtras;
        target.header = m_renderer.bufferAddress(m_state) + offsetof(StateHeader, generated);
        target.base = m_cpuCapacity;
        target.capacity = m_generatedCapacity;
        target.state = m_proxies ? m_renderer.bufferAddress(m_state) : 0;
        m_generator(cmd, target);
        m_generated = true;
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                          VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | kStorageRW);
    }

    // Prog bledu: piksele -> ulamek wysokosci obrazu.
    CullPush push{};
    push.camera = glm::vec4(glm::vec3(camera - floatingOrigin), std::max(params.errorPixels, 0.05f) / std::max(screenHeight, 1.0f));
    push.view = glm::vec4(proj, znear, static_cast<float>(count), params.shadowDistance);
    push.cfg = glm::uvec4(0u, 0u, occlusion ? 1u : 0u, kQueueCapacity);
    float shadowError = std::max(params.shadowError, 0.0f);
    std::uint32_t shadowErrorBits = 0;
    std::memcpy(&shadowErrorBits, &shadowError, sizeof(shadowErrorBits));
    push.caps = glm::uvec4(kDrawCapacity, kShadowCapacity, kOccludedCapacity, shadowErrorBits);
    // Raster programowy tylko z buforem widocznosci (rasterize musi sie wykonac - te same warunki).
    const VkExtent2D ext = m_renderer.sceneExtent();
    m_software = m_wantVisibility && params.softwareRaster && m_visPipeline && m_resolvePipeline && m_rasterPipeline &&
                 ext.width > 0 && ext.height > 0;
    push.raster = glm::vec4(std::max(m_softwarePixels, 0.0f) * 2.0f / std::max(screenHeight, 1.0f),
                            m_software ? 1.0f : 0.0f, std::max(params.minObjectSize, 0.0f),
                            std::max(params.foliageShadowError, 1.0f));
    splitAddress(m_frameInstances, push.instances);
    splitAddress(m_renderer.bufferAddress(m_assets), push.assets);
    splitAddress(m_renderer.bufferAddress(m_nodes), push.nodes);
    splitAddress(m_renderer.bufferAddress(m_groups), push.groups);
    splitAddress(m_renderer.bufferAddress(m_clusters), push.clusters);
    splitAddress(m_renderer.bufferAddress(m_state), push.state);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);

    // Etap 0: instancje -> korzenie BVH grup; potem jeden dispatch na poziom drzewa (kolejka s -> s + 1).
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    if (count > 0) vkCmdDispatch(cmd, (count + 63) / 64, 1, 1);
    if (m_generated) { // instancje generowane: dispatch posredni z naglowka (cfg.y = 1)
        push.cfg.y = 1;
        vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatchIndirect(cmd, m_state.buffer, offsetof(StateHeader, generated));
        push.cfg.y = 0;
    }
    push.cfg.x = 1;
    for (std::uint32_t s = 0; s < m_stages; ++s) {
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | kStorageRW);
        push.cfg.y = s;
        vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatchIndirect(cmd, m_state.buffer, kQueuesOffset + sizeof(glm::uvec4) * s);
    }
    static_assert(sizeof(push) == sizeof(m_cullPush));
    std::memcpy(m_cullPush.data(), &push, sizeof(push));
    m_occlusion = occlusion;
    m_shadows = params.shadowDistance > 0.0f;
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | kStorageRW);
    if (!occlusion) copyStats(cmd);
    m_ready = true;
}

void ClusterRenderer::copyStats(VkCommandBuffer cmd) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    const std::uint32_t fi = m_renderer.frameIndex();
    const VkBufferCopy region{0, 0, sizeof(StateHeader)};
    vkCmdCopyBuffer(cmd, m_state.buffer, m_readback[fi].buffer, 1, &region);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_HOST_READ_BIT);
    m_readbackValid[fi] = true;
}

void ClusterRenderer::cullOccluded(VkCommandBuffer cmd) {
    if (!m_ready || !m_occlusion) return;
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | kStorageRW);
    CullPush push;
    std::memcpy(&push, m_cullPush.data(), sizeof(push));
    push.cfg.x = 2;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatchIndirect(cmd, m_state.buffer, kOccludedOffset);
    copyStats(cmd);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

void ClusterRenderer::draw(VkCommandBuffer cmd, std::uint32_t list, float cascade, VkPipeline pipeline) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &frameSet, 0, nullptr);
    DrawPush push{};
    splitAddress(m_renderer.bufferAddress(m_state), push.state);
    splitAddress(m_frameInstances, push.instances);
    splitAddress(m_renderer.bufferAddress(m_clusters), push.clusters);
    splitAddress(m_renderer.bufferAddress(m_vertices), push.vertices);
    splitAddress(m_renderer.bufferAddress(m_indices), push.indices);
    splitAddress(m_renderer.bufferAddress(m_triangles), push.triangles);
    splitAddress(m_renderer.bufferAddress(m_groups), push.groups);
    if (m_vis) splitAddress(m_renderer.bufferAddress(m_vis), push.vis);
    push.params = glm::vec4(static_cast<float>(itemBase(list)), cascade, static_cast<float>(m_debugView),
                            static_cast<float>(m_visExtent.width));
    vkCmdPushConstants(cmd, m_layout, kDrawStages, 0, sizeof(push), &push);
    vkCmdDrawIndirect(cmd, m_state.buffer, sizeof(glm::uvec4) * list, 1, sizeof(VkDrawIndirectCommand));
}

void ClusterRenderer::renderShadow(VkCommandBuffer cmd, std::uint32_t cascade) {
    if (!m_ready || !m_shadows || !m_shadowPipeline || cascade >= 4) return;
    draw(cmd, 1 + cascade, static_cast<float>(cascade), m_shadowPipeline);
    // Strona cienia po stronie slonca (ta sama lista, firstInstance = polowa pojemnosci).
    vkCmdDrawIndirect(cmd, m_state.buffer, sizeof(glm::uvec4) * (kShadowBackCommand + cascade), 1,
                      sizeof(VkDrawIndirectCommand));
}

void ClusterRenderer::renderShadowPages(VkCommandBuffer cmd) {
    if (!m_ready || !m_shadows || !m_pagePipeline) return;
    draw(cmd, 1, 0.0f, m_pagePipeline);
    vkCmdDrawIndirect(cmd, m_state.buffer, sizeof(glm::uvec4) * kShadowBackCommand, 1, sizeof(VkDrawIndirectCommand));
}

void ClusterRenderer::rasterize(VkCommandBuffer cmd) {
    if (!m_ready || !m_wantVisibility || !m_visPipeline || !m_resolvePipeline) return;
    const VkExtent2D ext = m_renderer.sceneExtent();
    if (ext.width == 0 || ext.height == 0) return;
    const std::uint32_t tilesX = (ext.width + kTileSize - 1) / kTileSize, tilesY = (ext.height + kTileSize - 1) / kTileSize;
    if (!m_vis || ext.width != m_visExtent.width || ext.height != m_visExtent.height) {
        m_renderer.destroyBuffer(m_vis);
        m_renderer.destroyBuffer(m_tiles);
        // Bufor widocznosci + liczniki overdraw (podglad 5) zaraz za nim.
        m_vis = m_renderer.createDeviceBuffer(VkDeviceSize(ext.width) * ext.height * (sizeof(std::uint64_t) + sizeof(std::uint32_t)),
                                              kAddressed | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        // Polecenie + lista kafli + maski materialow kafli (common/cluster.glsl: clusterTileMasks).
        m_tiles = m_renderer.createDeviceBuffer(sizeof(glm::uvec4) + 2 * VkDeviceSize(tilesX) * tilesY * sizeof(std::uint32_t),
                                                kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        m_visExtent = ext;
    }

    // Poprzednia klatka mogla jeszcze cieniowac z bufora i kafli.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  0, VK_PIPELINE_STAGE_2_COPY_BIT, 0);
    const VkDeviceSize visBytes = VkDeviceSize(ext.width) * ext.height * sizeof(std::uint64_t);
    vkCmdFillBuffer(cmd, m_vis.buffer, 0, m_debugView == kDebugOverdraw ? VK_WHOLE_SIZE : visBytes, 0);
    const glm::uvec4 command(6u, 0u, 0u, 0u);
    vkCmdUpdateBuffer(cmd, m_tiles.buffer, 0, sizeof(command), &command);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kStorageRW);

    // Rasteryzacja do bufora widocznosci: przebieg bez zalacznikow, viewport jak scena (Y w gore).
    const VkRenderingInfo rendering{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                    .renderArea = {{0, 0}, ext},
                                    .layerCount = 1};
    vkCmdBeginRendering(cmd, &rendering);
    const VkViewport viewport{0.0f, static_cast<float>(ext.height), static_cast<float>(ext.width),
                              -static_cast<float>(ext.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, ext};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    draw(cmd, 0, -1.0f, m_visPipeline);
    vkCmdEndRendering(cmd);

    // Raster programowy malych klastrow (druga polowa listy kadru) do tego samego bufora.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kStorageRW);
    if (m_software) {
        DrawPush raster{};
        splitAddress(m_renderer.bufferAddress(m_state), raster.state);
        splitAddress(m_frameInstances, raster.instances);
        splitAddress(m_renderer.bufferAddress(m_clusters), raster.clusters);
        splitAddress(m_renderer.bufferAddress(m_vertices), raster.vertices);
        splitAddress(m_renderer.bufferAddress(m_indices), raster.indices);
        splitAddress(m_renderer.bufferAddress(m_triangles), raster.triangles);
        splitAddress(m_renderer.bufferAddress(m_groups), raster.groups);
        splitAddress(m_renderer.bufferAddress(m_vis), raster.vis);
        raster.params = glm::vec4(static_cast<float>(itemBase(0) + kDrawCapacity / 2), static_cast<float>(kDrawCapacity / 2),
                                  static_cast<float>(m_debugView), static_cast<float>(ext.width));
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_rasterPipeline);
        const VkDescriptorSet frameSet = m_renderer.frameSet();
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_rasterLayout, 0, 1, &frameSet, 0, nullptr);
        vkCmdPushConstants(cmd, m_rasterLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(raster), &raster);
        vkCmdDispatchIndirect(cmd, m_state.buffer, sizeof(glm::uvec4) * kSoftwareCommand);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kStorageRW);
    }

    // Woksele dalekich instancji (1.10): wpisy pikseli z etapu 0, marsz promieni przez cegielki do tego samego bufora.
    // Na tej samej liscie wezly dalekiego lasu (1.11, TreeRenderer).
    if (m_voxels || m_proxies) {
        m_renderer.gpuPhase(GpuPhase::ClusterVoxels);
        VoxelPush voxel{};
        splitAddress(m_renderer.bufferAddress(m_state), voxel.state);
        splitAddress(m_frameInstances, voxel.instances);
        splitAddress(m_renderer.bufferAddress(m_vis), voxel.vis);
        if (m_voxelPool) splitAddress(m_renderer.bufferAddress(m_voxelPool), voxel.pool);
        voxel.params = glm::vec4(static_cast<float>(ext.width), 0.0f, 0.0f, 0.0f);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_voxelPipeline);
        const VkDescriptorSet frameSet = m_renderer.frameSet();
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_voxelLayout, 0, 1, &frameSet, 0, nullptr);
        vkCmdPushConstants(cmd, m_voxelLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(voxel), &voxel);
        vkCmdDispatchIndirect(cmd, m_state.buffer, offsetof(StateHeader, voxelDispatch));
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kStorageRW);
        m_renderer.gpuPhase(GpuPhase::ClusterRaster);
    }

    // Kafle z klastrami -> polecenie posrednie cieniowania.
    ClassifyPush classify{};
    splitAddress(m_renderer.bufferAddress(m_vis), classify.vis);
    splitAddress(m_renderer.bufferAddress(m_tiles), classify.tiles);
    classify.size = glm::uvec2(ext.width, ext.height);
    splitAddress(m_renderer.bufferAddress(m_state), classify.state);
    splitAddress(m_frameInstances, classify.instances);
    classify.listBase = itemBase(0);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_classify);
    vkCmdPushConstants(cmd, m_classifyLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(classify), &classify);
    vkCmdDispatch(cmd, tilesX, tilesY, 1);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                      VK_ACCESS_2_TRANSFER_READ_BIT);
    const std::uint32_t fi = m_renderer.frameIndex();
    const VkBufferCopy region{0, sizeof(StateHeader), sizeof(glm::uvec4)};
    vkCmdCopyBuffer(cmd, m_tiles.buffer, m_readback[fi].buffer, 1, &region);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_HOST_READ_BIT);
    m_tilesReadback[fi] = true;
    m_visibility = true;
    m_stats.visibilityBuffer = true;
}

void ClusterRenderer::resolve(VkCommandBuffer cmd) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolvePipeline);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolveLayout, 0, 1, &frameSet, 0, nullptr);
    drawResolve(cmd, m_resolveLayout, 0);
}

bool ClusterRenderer::materialPassActive() const { return m_ready && m_visibility && m_debugView == 0; }

void ClusterRenderer::drawMaterialPass(VkCommandBuffer cmd, VkPipelineLayout layout, std::uint32_t material,
                                       VkDeviceAddress paramBlocks) {
    if (!materialPassActive() || material == 0 || material > kMaxMaterial) return;
    drawResolve(cmd, layout, material, paramBlocks);
}

bool ClusterRenderer::velocityCapable() const { return m_wantVisibility && m_visPipeline && m_velocityPipeline; }

void ClusterRenderer::renderVelocity(VkCommandBuffer cmd) {
    if (!m_ready || !m_visibility || !m_velocityPipeline || (m_moving == 0 && !hasWind())) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_velocityPipeline);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolveLayout, 0, 1, &frameSet, 0, nullptr);
    drawResolve(cmd, m_resolveLayout, kVelocityPass);
}

void ClusterRenderer::drawResolve(VkCommandBuffer cmd, VkPipelineLayout layout, std::uint32_t material,
                                  VkDeviceAddress paramBlocks) {
    ResolvePush push{};
    push.material[0] = material;
    splitAddress(m_renderer.bufferAddress(m_tiles), push.tiles);
    splitAddress(m_renderer.bufferAddress(m_vis), push.vis);
    splitAddress(m_renderer.bufferAddress(m_state), push.state);
    splitAddress(m_frameInstances, push.instances);
    splitAddress(m_renderer.bufferAddress(m_clusters), push.clusters);
    splitAddress(m_renderer.bufferAddress(m_vertices), push.vertices);
    splitAddress(m_renderer.bufferAddress(m_indices), push.indices);
    splitAddress(m_renderer.bufferAddress(m_triangles), push.triangles);
    // Przebiegi materialow i wektorow ruchu nie czytaja grup - w ich miejscu dodatkowe dane instancji.
    splitAddress(material == 0 ? m_renderer.bufferAddress(m_groups) : m_frameExtras, push.groups);
    splitAddress(paramBlocks, push.paramBlocks);
    if (m_voxelPool) splitAddress(m_renderer.bufferAddress(m_voxelPool), push.voxels);
    push.params = glm::vec4(static_cast<float>(itemBase(0)), static_cast<float>(m_visExtent.width),
                            static_cast<float>(m_debugView), static_cast<float>(kDrawCapacity / 2));
    vkCmdPushConstants(cmd, layout, kDrawStages, 0, sizeof(push), &push);
    vkCmdDrawIndirect(cmd, m_tiles.buffer, 0, 1, sizeof(VkDrawIndirectCommand));
}

void ClusterRenderer::render(VkCommandBuffer cmd) {
    if (!m_ready) return;
    if (m_visibility) resolve(cmd);
    else if (m_pipeline) draw(cmd, 0, -1.0f, m_pipeline);
}

void ClusterRenderer::renderOccluded(VkCommandBuffer cmd) {
    if (!m_ready || !m_occlusion || !m_pipeline) return;
    draw(cmd, 5, -1.0f, m_pipeline); // odsloniete w tej klatce: niewiele - rysowane bezposrednio
}

} // namespace kaput
