#include "kaput/render/TreeRenderer.h"

#include "kaput/geometry/TreeGenerator.h"
#include "kaput/render/ScreenEffects.h"
#include "kaput/render/vk/Pipeline.h"
#include "kaput/world/Vegetation.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

// SPIR-V wygenerowany z engine/shaders przy budowaniu (kaput_compile_shaders).
#include "shaders/tree.frag.h"
#include "shaders/tree.vert.h"
#include "shaders/tree_capture.frag.h"
#include "shaders/tree_capture.vert.h"
#include "shaders/tree_cull.comp.h"
#include "shaders/tree_impostor.frag.h"
#include "shaders/tree_impostor.vert.h"
#include "shaders/tree_shadow.frag.h"
#include "shaders/tree_shadow.vert.h"
#include "shaders/tree_velocity.frag.h"
#include "shaders/tree_velocity.vert.h"

namespace kaput {
namespace {

using geometry::TreeVertex;

constexpr std::uint32_t K = geometry::kTreeKinds;
constexpr std::uint32_t kCascades = 4;
// Kubelki (tree_cull.comp): [0, K) pelne, [K, 2K) uproszczone, 2K impostory, 2K + 1 + c*K + k cienie.
constexpr std::uint32_t kImpostorBucket = 2 * K;
constexpr std::uint32_t kShadowBucket = 2 * K + 1;
constexpr std::uint32_t kBuckets = kShadowBucket + kCascades * K;
// Drugi komplet kubelkow kadru (pelne, uproszczone, impostory) dla drzew odslonietych w przebiegu 2 Hi-Z.
constexpr std::uint32_t kOccludedBucket = kBuckets;
constexpr std::uint32_t kAllBuckets = kBuckets + kShadowBucket;
constexpr std::uint32_t kListCapacity = 65535; // komorek na liste (grupy dispatchu posredniego)
// Pojemnosc kubelka (instancji): pelne / uproszczone (na rodzaj), impostory (wszystkie), cienie (na kaskade i rodzaj).
const glm::uvec4 kCaps(4096, 12288, 262144, 8192);
constexpr std::uint32_t kMaxChunks = 1024;
constexpr double kTilePeriod = 2952.0; // jak TerrainRenderer (powiewy wiatru zgodne z trawa)

// Atlas impostorow: warstwa na rodzaj, 8 kierunkow w siatce 4 x 2 komorek.
constexpr std::uint32_t kCell = 256;
constexpr std::uint32_t kAtlasWidth = kCell * 4, kAtlasHeight = kCell * 2;
constexpr std::uint32_t kAtlasMips = 5;
constexpr VkFormat kAtlasFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr int kViews = 8;

constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

struct GpuTreeDraw { // common/tree.glsl: TreeDraw
    glm::vec4 pos, info;
};
static_assert(sizeof(GpuTreeDraw) == 32);
struct GpuChunk { // common/forest.glsl: ForestChunk
    glm::vec4 offset;          // xyz: naroznik, w: komorek siatki terenu na bok
    std::uint32_t vertices[2]; // wierzcholki terenu
    std::uint32_t data[2];     // siatka lasu + wysokosci komorek
    std::int32_t coord[2];
    std::uint32_t cells;
    std::uint32_t pad;
};
static_assert(sizeof(GpuChunk) == 48);

struct DrawPush { // common/tree.glsl: Push
    std::uint32_t draws[2];
    std::uint32_t kinds[2];
    glm::vec4 params; // x: wiatr, y: kaskada, z: zasieg, w: poczatek kubelka
    glm::vec4 tile;
};
static_assert(sizeof(DrawPush) == 48);
struct CapturePush { // tree_capture.*: Capture
    glm::mat4 viewProj;
    glm::vec4 mode;
};
static_assert(sizeof(CapturePush) == 80);
struct CullPush { // tree_cull.comp: Push
    glm::vec4 camera;
    glm::vec4 lod;
    glm::vec4 shadow;
    glm::uvec4 occ; // x: Hi-Z z poprzedniej klatki, y: etap, z: pojemnosc listy, w: ziarno lasu
    glm::uvec4 caps;
    std::uint32_t chunks[2];
    std::uint32_t draws[2];
    std::uint32_t commands[2];
    std::uint32_t kinds[2];
    std::uint32_t state[2];
};
static_assert(sizeof(CullPush) == 120 && sizeof(CullPush) <= 128);
struct CullHeader { // tree_cull.comp: CullState (bez list)
    glm::uvec4 lists[2]; // VkDispatchIndirectCommand + liczba: komorki, drugi przebieg
    glm::uvec4 counters; // x: zasloniete po przebiegu 2, y: drzewa w kadrze, z: drzewa w komorkach
    glm::uvec4 pad;
};
static_assert(sizeof(CullHeader) == 64);
constexpr VkDeviceSize kReadbackSize = sizeof(CullHeader) + sizeof(VkDrawIndexedIndirectCommand) * kAllBuckets;

void splitAddress(VkDeviceAddress a, std::uint32_t (&out)[2]) {
    out[0] = static_cast<std::uint32_t>(a & 0xffffffffu);
    out[1] = static_cast<std::uint32_t>(a >> 32);
}

std::uint32_t bucketBase(std::uint32_t bucket) {
    if (bucket >= kOccludedBucket) return bucketBase(kBuckets - 1) + kCaps.w + bucketBase(bucket - kOccludedBucket);
    const std::uint32_t lod1Base = K * kCaps.x;
    const std::uint32_t impostorBase = lod1Base + K * kCaps.y;
    const std::uint32_t shadowBase = impostorBase + kCaps.z;
    if (bucket < K) return bucket * kCaps.x;
    if (bucket < 2 * K) return lod1Base + (bucket - K) * kCaps.y;
    if (bucket == kImpostorBucket) return impostorBase;
    return shadowBase + (bucket - kShadowBucket) * kCaps.w;
}

const std::array<VkVertexInputBindingDescription, 1> kBindings{{
    {0, sizeof(TreeVertex), VK_VERTEX_INPUT_RATE_VERTEX},
}};
const std::array<VkVertexInputAttributeDescription, 4> kAttributes{{
    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(TreeVertex, position))},
    {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(TreeVertex, normal))},
    {2, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(TreeVertex, uv))},
    {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<std::uint32_t>(offsetof(TreeVertex, wind))},
}};

void barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, std::uint32_t baseMip, std::uint32_t mips,
             VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
             VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    const VkImageMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                  .srcStageMask = srcStage,
                                  .srcAccessMask = srcAccess,
                                  .dstStageMask = dstStage,
                                  .dstAccessMask = dstAccess,
                                  .oldLayout = from,
                                  .newLayout = to,
                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .image = image,
                                  .subresourceRange = {aspect, baseMip, mips, 0, VK_REMAINING_ARRAY_LAYERS}};
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .imageMemoryBarrierCount = 1,
                               .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cmd, &dep);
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

VkImageAspectFlags depthAspect(VkFormat f) {
    return f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D16_UNORM ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                 : (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
}

} // namespace

TreeRenderer::TreeRenderer(Renderer& renderer, double chunkSize) : m_renderer(renderer), m_chunkSize(chunkSize) {
    VkDevice dev = renderer.device();
    createMeshes();
    createAtlas();

    const std::array<VkDescriptorSetLayoutBinding, 2> bindings{{
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    }};
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = static_cast<std::uint32_t>(bindings.size()),
                                                  .pBindings = bindings.data()};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &m_setLayout));
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .maxSets = 1,
                                              .poolSizeCount = 1,
                                              .pPoolSizes = &poolSize};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_pool));
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool = m_pool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts = &m_setLayout};
    KAPUT_VK_CHECK(vkAllocateDescriptorSets(dev, &alloc, &m_set));
    const std::array<VkDescriptorImageInfo, 2> images{{
        {m_sampler, m_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {m_sampler, m_normal.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
    }};
    const VkWriteDescriptorSet write{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .dstSet = m_set,
                                     .dstBinding = 0,
                                     .descriptorCount = 2,
                                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                     .pImageInfo = images.data()};
    vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);

    const std::array<VkDescriptorSetLayout, 2> setLayouts{renderer.frameSetLayout(), m_setLayout};
    const VkPushConstantRange pushRange{kPushStages, 0, sizeof(CapturePush)};
    const VkPipelineLayoutCreateInfo layoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                .pSetLayouts = setLayouts.data(),
                                                .pushConstantRangeCount = 1,
                                                .pPushConstantRanges = &pushRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));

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
    createPipelines();

    constexpr VkBufferUsageFlags kAddressed = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    m_draws = renderer.createDeviceBuffer(sizeof(GpuTreeDraw) * bucketBase(kAllBuckets), kAddressed); // za ostatnim kubelkiem
    m_commands = renderer.createDeviceBuffer(sizeof(VkDrawIndexedIndirectCommand) * kAllBuckets,
                                             kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    m_state = renderer.createDeviceBuffer(sizeof(CullHeader) + sizeof(glm::uvec4) * 2 * kListCapacity,
                                          kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (std::uint32_t i = 0; i < Renderer::kFramesInFlight; ++i)
        m_readback[i] = renderer.createReadbackBuffer(kReadbackSize, &m_readbackMapped[i]);
    for (std::uint32_t i = 0; i < Renderer::kFramesInFlight; ++i)
        m_chunkList[i] = renderer.createMappedBuffer(sizeof(GpuChunk) * kMaxChunks, kAddressed, &m_chunkListMapped[i]);
}

TreeRenderer::~TreeRenderer() {
    m_renderer.waitIdle();
    clear();
    destroyPipelines();
    VkDevice dev = m_renderer.device();
    vkDestroyPipeline(dev, m_cull, nullptr);
    vkDestroyPipelineLayout(dev, m_cullLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
    vkDestroyDescriptorPool(dev, m_pool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
    for (GpuBuffer* b : {&m_vertices, &m_indices, &m_kinds, &m_clusterKinds, &m_draws, &m_commands, &m_state}) m_renderer.destroyBuffer(*b);
    for (GpuBuffer& b : m_chunkList) m_renderer.destroyBuffer(b);
    for (GpuBuffer& b : m_readback) m_renderer.destroyBuffer(b);
    destroyAtlas(m_color);
    destroyAtlas(m_normal);
    vkDestroyImageView(dev, m_captureDepthView, nullptr);
    vmaDestroyImage(m_renderer.context().allocator(), m_captureDepth, m_captureDepthAlloc);
    vkDestroySampler(dev, m_sampler, nullptr);
}

void TreeRenderer::createMeshes() {
    std::vector<TreeVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<KindInfo> kinds(K);
    m_ranges.clear();
    for (std::uint32_t kind = 0; kind < K; ++kind) {
        for (int lod = 0; lod < geometry::kTreeLods; ++lod) {
            const geometry::TreeMesh mesh = geometry::generateTree(static_cast<int>(kind), lod);
            m_ranges.push_back({static_cast<std::uint32_t>(indices.size()), static_cast<std::uint32_t>(mesh.indices.size()),
                                static_cast<std::int32_t>(vertices.size())});
            vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
            indices.insert(indices.end(), mesh.indices.begin(), mesh.indices.end());
            if (lod != 0) continue;
            // Granice rodzaju (pelna siatka - najwieksza): promien w poziomie (drzewo sie obraca) i kula.
            float halfWidth = 0.0f;
            const float midY = (mesh.boundsMin.y + mesh.boundsMax.y) * 0.5f;
            float radius = 0.0f;
            for (const TreeVertex& v : mesh.vertices) {
                halfWidth = std::max(halfWidth, glm::length(glm::vec2(v.position.x, v.position.z)));
                radius = std::max(radius, glm::length(v.position - glm::vec3(0.0f, midY, 0.0f)));
            }
            const geometry::TreeSpecies species = geometry::treeSpecies(static_cast<int>(kind));
            kinds[kind].size = glm::vec4(halfWidth * 1.05f, mesh.boundsMin.y, mesh.boundsMax.y, radius);
            kinds[kind].info = glm::vec4(static_cast<float>(species),
                                         species == geometry::TreeSpecies::Bush ? 0.25f : 1.0f, 0.0f, 0.0f);
        }
    }
    // Czworokat impostora: x -1..1, y 0..1 (tree_impostor.vert).
    m_ranges.push_back({static_cast<std::uint32_t>(indices.size()), 6, static_cast<std::int32_t>(vertices.size())});
    for (const glm::vec2 c : {glm::vec2(-1, 0), glm::vec2(1, 0), glm::vec2(1, 1), glm::vec2(-1, 1)})
        vertices.push_back({glm::vec3(c, 0.0f), glm::vec3(0, 0, 1), c, glm::vec4(0.0f)});
    for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) indices.push_back(i);

    m_vertices = m_renderer.createBuffer(vertices.data(), vertices.size() * sizeof(TreeVertex),
                                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    m_indices = m_renderer.createBuffer(indices.data(), indices.size() * sizeof(std::uint32_t),
                                        VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    m_kinds = m_renderer.createBuffer(kinds.data(), kinds.size() * sizeof(KindInfo),
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    m_kindData.assign(kinds.begin(), kinds.end());
    m_maxTreeTop = 0.0f;
    m_maxCrown = 0.0f;
    for (const KindInfo& k : kinds) { // najwieksza skala 1.25 (world::placeTree), wiatr +5%
        m_maxTreeTop = std::max(m_maxTreeTop, k.size.z * 1.25f * 1.05f + 0.5f);
        m_maxCrown = std::max(m_maxCrown, k.size.x * 1.25f * 1.05f + 0.5f);
    }
}

void TreeRenderer::createAtlas() {
    VkDevice dev = m_renderer.device();
    VmaAllocator allocator = m_renderer.context().allocator();
    auto make = [&](AtlasImage& a) {
        const VkImageCreateInfo info{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                     .imageType = VK_IMAGE_TYPE_2D,
                                     .format = kAtlasFormat,
                                     .extent = {kAtlasWidth, kAtlasHeight, 1},
                                     .mipLevels = kAtlasMips,
                                     .arrayLayers = K,
                                     .samples = VK_SAMPLE_COUNT_1_BIT,
                                     .tiling = VK_IMAGE_TILING_OPTIMAL,
                                     .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        KAPUT_VK_CHECK(vmaCreateImage(allocator, &info, &alloc, &a.image, &a.allocation, nullptr));
        const VkImageViewCreateInfo view{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                         .image = a.image,
                                         .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                                         .format = kAtlasFormat,
                                         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, kAtlasMips, 0, K}};
        KAPUT_VK_CHECK(vkCreateImageView(dev, &view, nullptr, &a.view));
        a.layerViews.resize(K);
        for (std::uint32_t layer = 0; layer < K; ++layer) {
            const VkImageViewCreateInfo lv{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                           .image = a.image,
                                           .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                           .format = kAtlasFormat,
                                           .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1}};
            KAPUT_VK_CHECK(vkCreateImageView(dev, &lv, nullptr, &a.layerViews[layer]));
        }
    };
    make(m_color);
    make(m_normal);

    const VkFormat depthFormat = m_renderer.depthFormat();
    const VkImageCreateInfo depthInfo{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                      .imageType = VK_IMAGE_TYPE_2D,
                                      .format = depthFormat,
                                      .extent = {kAtlasWidth, kAtlasHeight, 1},
                                      .mipLevels = 1,
                                      .arrayLayers = 1,
                                      .samples = VK_SAMPLE_COUNT_1_BIT,
                                      .tiling = VK_IMAGE_TILING_OPTIMAL,
                                      .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateImage(allocator, &depthInfo, &alloc, &m_captureDepth, &m_captureDepthAlloc, nullptr));
    const VkImageViewCreateInfo depthView{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                          .image = m_captureDepth,
                                          .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                          .format = depthFormat,
                                          .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    KAPUT_VK_CHECK(vkCreateImageView(dev, &depthView, nullptr, &m_captureDepthView));

    const VkSamplerCreateInfo samplerInfo{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                          .magFilter = VK_FILTER_LINEAR,
                                          .minFilter = VK_FILTER_LINEAR,
                                          .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
                                          .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                          .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                          .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                          .maxLod = VK_LOD_CLAMP_NONE};
    KAPUT_VK_CHECK(vkCreateSampler(dev, &samplerInfo, nullptr, &m_sampler));
    m_captured = false;
}

void TreeRenderer::destroyAtlas(AtlasImage& a) {
    VkDevice dev = m_renderer.device();
    for (VkImageView v : a.layerViews) vkDestroyImageView(dev, v, nullptr);
    a.layerViews.clear();
    if (a.view) vkDestroyImageView(dev, a.view, nullptr);
    if (a.image) vmaDestroyImage(m_renderer.context().allocator(), a.image, a.allocation);
    a = {};
}

void TreeRenderer::createPipelines() {
    VkDevice dev = m_renderer.device();
    m_samples = m_renderer.sampleCount();

    vk::GraphicsPipelineDesc main;
    main.vertexSpirv = kSpv_tree_vert;
    main.fragmentSpirv = kSpv_tree_frag;
    main.layout = m_layout;
    main.bindings = kBindings;
    main.attributes = kAttributes;
    main.colorFormat = m_renderer.sceneColorFormat();
    main.depthFormat = m_renderer.depthFormat();
    main.samples = m_samples;
    main.cullMode = VK_CULL_MODE_NONE; // karty lisci dwustronne
    m_pipeline = vk::createGraphicsPipeline(dev, main);

    vk::GraphicsPipelineDesc impostor = main;
    impostor.vertexSpirv = kSpv_tree_impostor_vert;
    impostor.fragmentSpirv = kSpv_tree_impostor_frag;
    impostor.attributes = std::span(kAttributes).first(1);
    m_impostorPipeline = vk::createGraphicsPipeline(dev, impostor);

    vk::GraphicsPipelineDesc shadow;
    shadow.vertexSpirv = kSpv_tree_shadow_vert;
    shadow.fragmentSpirv = kSpv_tree_shadow_frag;
    shadow.layout = m_layout;
    shadow.bindings = kBindings;
    shadow.attributes = kAttributes;
    shadow.depthFormat = m_renderer.shadowFormat();
    shadow.cullMode = VK_CULL_MODE_NONE;
    shadow.depthBiasConstant = -1.0f; // reverse-Z: odsuwamy od slonca
    shadow.depthBiasSlope = -2.0f;
    shadow.depthClamp = m_renderer.context().depthClampSupported();
    m_shadowPipeline = vk::createGraphicsPipeline(dev, shadow);

    vk::GraphicsPipelineDesc velocity;
    velocity.vertexSpirv = kSpv_tree_velocity_vert;
    velocity.fragmentSpirv = kSpv_tree_velocity_frag;
    velocity.layout = m_layout;
    velocity.bindings = kBindings;
    velocity.attributes = kAttributes;
    velocity.colorFormat = ScreenEffects::kVelocityFormat;
    velocity.cullMode = VK_CULL_MODE_NONE;
    velocity.depthTest = false;
    velocity.depthWrite = false;
    m_velocityPipeline = vk::createGraphicsPipeline(dev, velocity);

    vk::GraphicsPipelineDesc capture;
    capture.vertexSpirv = kSpv_tree_capture_vert;
    capture.fragmentSpirv = kSpv_tree_capture_frag;
    capture.layout = m_layout;
    capture.bindings = kBindings;
    capture.attributes = kAttributes;
    capture.colorFormat = kAtlasFormat;
    capture.depthFormat = m_renderer.depthFormat();
    capture.cullMode = VK_CULL_MODE_NONE;
    m_capturePipeline = vk::createGraphicsPipeline(dev, capture);
}

void TreeRenderer::destroyPipelines() {
    VkDevice dev = m_renderer.device();
    for (VkPipeline* p : {&m_pipeline, &m_impostorPipeline, &m_shadowPipeline, &m_velocityPipeline, &m_capturePipeline}) {
        if (!*p) continue;
        VkPipeline old = *p;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
        *p = VK_NULL_HANDLE;
    }
}

void TreeRenderer::onChunkReady(const world::ChunkMeshData& mesh) {
    onChunkUnloaded(mesh.coord);
    const int cells = static_cast<int>(std::lround(m_chunkSize / world::kForestCell));
    if (mesh.forest.size() != static_cast<std::size_t>((cells + 1) * (cells + 1))) return;
    // Bez instancji: siatka lasu i wysokosci komorek - drzewa liczy tree_cull.comp.
    std::vector<glm::vec4> data = mesh.forest;
    for (const glm::vec2 h : world::forestCellHeights(mesh, m_chunkSize)) data.emplace_back(h, 0.0f, 0.0f);
    Entry e;
    e.data = m_renderer.createBuffer(data.data(), data.size() * sizeof(glm::vec4),
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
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

void TreeRenderer::capture(VkCommandBuffer cmd) {
    constexpr VkPipelineStageFlags2 kAttachment = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr VkPipelineStageFlags2 kDepthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    const VkImageAspectFlags dAspect = depthAspect(m_renderer.depthFormat());
    for (AtlasImage* a : {&m_color, &m_normal})
        barrier(cmd, a->image, VK_IMAGE_ASPECT_COLOR_BIT, 0, kAtlasMips, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0, kAttachment,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    barrier(cmd, m_captureDepth, dAspect, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, 0, kDepthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    const std::array<VkDescriptorSet, 2> sets{m_renderer.frameSet(), m_set};
    const VkDeviceSize zero = 0;
    for (std::uint32_t kind = 0; kind < K; ++kind) {
        const KindInfo& k = m_kindData[kind];
        const float hw = k.size.x, minY = k.size.y, maxY = k.size.z;
        const float midY = (minY + maxY) * 0.5f, halfH = std::max((maxY - minY) * 0.5f, 0.01f);
        const Range& range = m_ranges[kind * geometry::kTreeLods];
        for (int mode = 0; mode < 2; ++mode) {
            AtlasImage& target = mode == 0 ? m_color : m_normal;
            // Glebia wspolna: poprzednie przechwycenie musi skonczyc z nia, zanim ja wyczyscimy.
            barrier(cmd, m_captureDepth, dAspect, 0, 1, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, kDepthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    kDepthStages,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
            const VkRenderingAttachmentInfo color{
                .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                .imageView = target.layerViews[kind],
                .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                // Tlo: kolor 0 (alfa = pokrycie w mipach), normalna zerowa (srednia w mipach tylko krotsza).
                .clearValue = {.color = {{mode == 0 ? 0.0f : 0.5f, mode == 0 ? 0.0f : 0.5f, mode == 0 ? 0.0f : 0.5f, 0.0f}}},
            };
            const VkRenderingAttachmentInfo depth{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                                  .imageView = m_captureDepthView,
                                                  .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                                  .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                                  .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                                  .clearValue = {.depthStencil = {0.0f, 0}}};
            const VkRenderingInfo info{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                       .renderArea = {{0, 0}, {kAtlasWidth, kAtlasHeight}},
                                       .layerCount = 1,
                                       .colorAttachmentCount = 1,
                                       .pColorAttachments = &color,
                                       .pDepthAttachment = &depth};
            vkCmdBeginRendering(cmd, &info);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_capturePipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets.data(), 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &m_vertices.buffer, &zero);
            vkCmdBindIndexBuffer(cmd, m_indices.buffer, 0, VK_INDEX_TYPE_UINT32);
            for (int view = 0; view < kViews; ++view) {
                const float theta = static_cast<float>(view) * 6.2831853f / kViews;
                const glm::vec3 e(std::sin(theta), 0.0f, std::cos(theta)); // od drzewa ku kamerze
                const glm::vec3 right = glm::normalize(glm::cross(-e, glm::vec3(0.0f, 1.0f, 0.0f)));
                // Rzut ortograficzny: x = prawo / hw, y = (y - srodek) / polowa wysokosci, glebia (reverse-Z) blizej = wiecej.
                glm::mat4 m(0.0f);
                m[0] = glm::vec4(right.x / hw, 0.0f, e.x * 0.5f / hw, 0.0f);
                m[1] = glm::vec4(0.0f, 1.0f / halfH, 0.0f, 0.0f);
                m[2] = glm::vec4(right.z / hw, 0.0f, e.z * 0.5f / hw, 0.0f);
                m[3] = glm::vec4(0.0f, -midY / halfH, 0.5f, 1.0f);
                const CapturePush push{m, glm::vec4(static_cast<float>(mode), k.info.x, 0.0f, 0.0f)};
                vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
                const auto cx = static_cast<float>((view % 4) * kCell), cy = static_cast<float>((view / 4) * kCell);
                // Ujemna wysokosc (Y w gore): wiersz 0 komorki = gora drzewa (tree_impostor: v = 1 - y).
                const VkViewport viewport{cx, cy + kCell, static_cast<float>(kCell), -static_cast<float>(kCell), 0.0f, 1.0f};
                const VkRect2D scissor{{static_cast<std::int32_t>(cx), static_cast<std::int32_t>(cy)}, {kCell, kCell}};
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                vkCmdSetScissor(cmd, 0, 1, &scissor);
                vkCmdDrawIndexed(cmd, range.indexCount, 1, range.firstIndex, range.vertexOffset, 0);
            }
            vkCmdEndRendering(cmd);
        }
    }

    // Mipmapy (blit w dol), potem odczyt w shaderach.
    constexpr VkPipelineStageFlags2 kCopy = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    for (AtlasImage* a : {&m_color, &m_normal}) {
        barrier(cmd, a->image, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAttachment, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kCopy,
                VK_ACCESS_2_TRANSFER_READ_BIT);
        barrier(cmd, a->image, VK_IMAGE_ASPECT_COLOR_BIT, 1, kAtlasMips - 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAttachment, 0, kCopy, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        auto w = static_cast<std::int32_t>(kAtlasWidth), h = static_cast<std::int32_t>(kAtlasHeight);
        for (std::uint32_t mip = 1; mip < kAtlasMips; ++mip) {
            const std::int32_t nw = std::max(w / 2, 1), nh = std::max(h / 2, 1);
            const VkImageBlit blit{.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, K},
                                   .srcOffsets = {{0, 0, 0}, {w, h, 1}},
                                   .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, K},
                                   .dstOffsets = {{0, 0, 0}, {nw, nh, 1}}};
            vkCmdBlitImage(cmd, a->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, a->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            barrier(cmd, a->image, VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kCopy, VK_ACCESS_2_TRANSFER_WRITE_BIT, kCopy,
                    VK_ACCESS_2_TRANSFER_READ_BIT);
            w = nw;
            h = nh;
        }
        barrier(cmd, a->image, VK_IMAGE_ASPECT_COLOR_BIT, 0, kAtlasMips, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kCopy, VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    m_captured = true;
}

void TreeRenderer::prepare(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const world::WorldPos& camera,
                           const TreeParams& params, bool occlusion) {
    m_ready = false;
    m_occlusion = false;
    m_stats = {};
    // Wyniki z klatki, ktora ostatnio uzywala tego frameIndex (juz zakonczona).
    const std::uint32_t fi = m_renderer.frameIndex();
    if (m_readbackValid[fi]) {
        m_renderer.invalidateMappedBuffer(m_readback[fi]);
        CullHeader h;
        std::memcpy(&h, m_readbackMapped[fi], sizeof(h));
        m_lastStats.cells = h.lists[0].x;
        m_lastStats.hiddenCells = h.lists[1].x;
        m_lastStats.occluded = h.counters.x;
        m_lastStats.visible = h.counters.y;
        m_lastStats.present = h.counters.z;
        m_readbackValid[fi] = false;
    }
    if (m_samples != m_renderer.sampleCount()) { // zmiana MSAA
        destroyPipelines();
        createPipelines();
    }
    m_clusterPending = false;
    const bool clusters = params.clusters && hasClusterKinds();
    if (m_chunks.empty() || params.distance <= 0.0f || params.density <= 0.0f) return;
    if (!clusters && !m_captured) capture(cmd);

    // Chunki z lasem w zasiegu (najdalszy rodzaj: drzewa, mnoznik 1) i z siatka terenu na GPU.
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
    m_stats.hiddenCells = m_lastStats.hiddenCells;
    m_stats.occluded = m_lastStats.occluded;
    m_stats.visible = m_lastStats.visible;
    m_stats.present = m_lastStats.present;

    // Poprzednia klatka mogla jeszcze czytac polecenia, wybrane drzewa i listy.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  0, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
    const bool multiDraw = m_renderer.context().multiDrawIndirect();
    std::array<VkDrawIndexedIndirectCommand, kAllBuckets> commands{};
    for (std::uint32_t bucket = 0; bucket < kAllBuckets; ++bucket) {
        const std::uint32_t b = bucket >= kOccludedBucket ? bucket - kOccludedBucket : bucket;
        std::uint32_t range;
        if (b < K) range = b * 2;
        else if (b < 2 * K) range = (b - K) * 2 + 1;
        else if (b == kImpostorBucket) range = static_cast<std::uint32_t>(m_ranges.size() - 1);
        else range = ((b - kShadowBucket) % K) * 2 + 1;
        const Range& r = m_ranges[range];
        // Z multiDrawIndirect poczatek kubelka to firstInstance (gl_InstanceIndex), bez - push constants.
        commands[bucket] = {r.indexCount, 0, r.firstIndex, r.vertexOffset, multiDraw ? bucketBase(bucket) : 0};
    }
    vkCmdUpdateBuffer(cmd, m_commands.buffer, 0, sizeof(commands), commands.data());
    const CullHeader header{{glm::uvec4(0, 1, 1, 0), glm::uvec4(0, 1, 1, 0)}, glm::uvec4(0), glm::uvec4(0)};
    vkCmdUpdateBuffer(cmd, m_state.buffer, 0, sizeof(header), &header);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    const float detail = std::max(params.detail, 0.1f);
    CullPush push{};
    push.camera = glm::vec4(glm::vec3(camera - floatingOrigin), static_cast<float>(count));
    push.lod = glm::vec4(kLod0Distance * detail, kLod1Distance * detail, params.distance, params.density);
    push.shadow = glm::vec4(params.shadowDistance, clusters ? m_clusterTop : m_maxTreeTop,
                            clusters ? m_clusterCrown : m_maxCrown, 0.0f);
    push.occ = glm::uvec4(occlusion && !clusters ? 1u : 0u, 0u, kListCapacity, m_seed);
    push.caps = kCaps;
    splitAddress(m_renderer.bufferAddress(m_chunkList[fi]), push.chunks);
    splitAddress(m_renderer.bufferAddress(m_draws), push.draws);
    splitAddress(m_renderer.bufferAddress(m_commands), push.commands);
    splitAddress(m_renderer.bufferAddress(m_kinds), push.kinds);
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
    if (clusters) { // drzewa policzy generateClusterInstances (w ClusterRenderer::prepare)
        static_assert(sizeof(push) == sizeof(m_cullPush));
        std::memcpy(m_cullPush.data(), &push, sizeof(push));
        m_clusterPending = true;
        return;
    }
    // Etap 1: drzewa widocznych komorek (grupa na komorke, liczba grup z etapu 0).
    push.occ.y = 1;
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatchIndirect(cmd, m_state.buffer, 0);
    static_assert(sizeof(push) == sizeof(m_cullPush));
    std::memcpy(m_cullPush.data(), &push, sizeof(push));
    m_occlusion = occlusion;
    if (!occlusion) copyStats(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);

    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    m_tile = glm::vec4(static_cast<float>(std::fmod(floatingOrigin.x, kTilePeriod)),
                       static_cast<float>(std::fmod(floatingOrigin.z, kTilePeriod)), 0.0f, 0.0f);
    m_ready = true;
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
        // Obrys komorek: najwieksza skala drzewa z forestPlace (1.25).
        m_clusterTop = std::max(m_clusterTop, k.top * 1.25f);
        m_clusterCrown = std::max(m_clusterCrown, k.halfWidth * 1.25f);
    }
    m_clusterKinds = m_renderer.createBuffer(data.data(), data.size() * sizeof(GpuKind),
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
}

void TreeRenderer::generateClusterInstances(VkCommandBuffer cmd, const ClusterRenderer::GeneratedInstances& target) {
    if (!m_clusterPending) return;
    m_clusterPending = false;
    CullPush push;
    std::memcpy(&push, m_cullPush.data(), sizeof(push));
    push.occ.y = 3;
    splitAddress(target.instances, push.draws);
    splitAddress(target.header, push.commands);
    splitAddress(m_renderer.bufferAddress(m_clusterKinds), push.kinds);
    push.caps = glm::uvec4(target.base, target.capacity, static_cast<std::uint32_t>(target.extras),
                           static_cast<std::uint32_t>(target.extras >> 32));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatchIndirect(cmd, m_state.buffer, 0);
    copyStats(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
}

void TreeRenderer::copyStats(VkCommandBuffer cmd, VkPipelineStageFlags2 after) {
    // Statystyki (odczyt w prepare za kFramesInFlight klatek): naglowek stanu i polecenia.
    memoryBarrier(cmd, after, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT);
    const std::uint32_t fi = m_renderer.frameIndex();
    const VkBufferCopy header{0, 0, sizeof(CullHeader)};
    vkCmdCopyBuffer(cmd, m_state.buffer, m_readback[fi].buffer, 1, &header);
    const VkBufferCopy cmds{0, sizeof(CullHeader), sizeof(VkDrawIndexedIndirectCommand) * kAllBuckets};
    vkCmdCopyBuffer(cmd, m_commands.buffer, m_readback[fi].buffer, 1, &cmds);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_HOST_READ_BIT);
    m_readbackValid[fi] = true;
}

void TreeRenderer::cullOccluded(VkCommandBuffer cmd) {
    if (!m_ready || !m_occlusion) return;
    // Lista 1 z etapow 0-1 (zapis compute) -> dispatch posredni, lista i liczniki.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    CullPush push;
    std::memcpy(&push, m_cullPush.data(), sizeof(push));
    push.occ.y = 2;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatchIndirect(cmd, m_state.buffer, sizeof(glm::uvec4));
    copyStats(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

void TreeRenderer::bindDraw(VkCommandBuffer cmd, VkPipeline pipeline, bool atlas) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const std::array<VkDescriptorSet, 2> sets{m_renderer.frameSet(), m_set};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, atlas ? 2 : 1, sets.data(), 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &m_vertices.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, m_indices.buffer, 0, VK_INDEX_TYPE_UINT32);
}

void TreeRenderer::drawBuckets(VkCommandBuffer cmd, std::uint32_t first, std::uint32_t count, float cascade) {
    DrawPush push{};
    splitAddress(m_renderer.bufferAddress(m_draws), push.draws);
    splitAddress(m_renderer.bufferAddress(m_kinds), push.kinds);
    push.tile = m_tile;
    if (m_renderer.context().multiDrawIndirect()) { // poczatki kubelkow w firstInstance polecen
        push.params = glm::vec4(m_params.wind, cascade, m_params.distance, 0.0f);
        vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
        vkCmdDrawIndexedIndirect(cmd, m_commands.buffer, first * sizeof(VkDrawIndexedIndirectCommand), count,
                                 sizeof(VkDrawIndexedIndirectCommand));
        return;
    }
    // Bez multiDrawIndirect: jedno polecenie na kubelek, poczatek kubelka w push constants.
    for (std::uint32_t b = first; b < first + count; ++b) {
        push.params = glm::vec4(m_params.wind, cascade, m_params.distance, static_cast<float>(bucketBase(b)));
        vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
        vkCmdDrawIndexedIndirect(cmd, m_commands.buffer, b * sizeof(VkDrawIndexedIndirectCommand), 1,
                                 sizeof(VkDrawIndexedIndirectCommand));
    }
}

void TreeRenderer::renderShadow(VkCommandBuffer cmd, std::uint32_t cascade) {
    if (!m_ready || m_params.shadowDistance <= 0.0f || cascade >= kCascades || !m_shadowPipeline) return;
    bindDraw(cmd, m_shadowPipeline, false);
    drawBuckets(cmd, kShadowBucket + cascade * K, K, static_cast<float>(cascade));
}

void TreeRenderer::render(VkCommandBuffer cmd) {
    if (!m_ready || !m_pipeline) return;
    bindDraw(cmd, m_pipeline, false);
    drawBuckets(cmd, 0, 2 * K, 0.0f);
    bindDraw(cmd, m_impostorPipeline, true);
    drawBuckets(cmd, kImpostorBucket, 1, 0.0f);
}

void TreeRenderer::renderOccluded(VkCommandBuffer cmd) {
    if (!m_ready || !m_occlusion || !m_pipeline) return;
    bindDraw(cmd, m_pipeline, false);
    drawBuckets(cmd, kOccludedBucket, 2 * K, 0.0f);
    bindDraw(cmd, m_impostorPipeline, true);
    drawBuckets(cmd, kOccludedBucket + kImpostorBucket, 1, 0.0f);
}

void TreeRenderer::renderVelocity(VkCommandBuffer cmd) {
    if (!m_ready || !m_velocityPipeline || m_params.wind <= 0.0f) return;
    bindDraw(cmd, m_velocityPipeline, false);
    drawBuckets(cmd, 0, 2 * K, 0.0f);
    if (m_occlusion) drawBuckets(cmd, kOccludedBucket, 2 * K, 0.0f);
}

} // namespace kaput
