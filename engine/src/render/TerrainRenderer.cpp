#include "kaput/render/TerrainRenderer.h"

#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

// SPIR-V wygenerowany z engine/shaders przy budowaniu (kaput_compile_shaders).
#include "shaders/grass.frag.h"
#include "shaders/grass_cull.comp.h"
#include "shaders/grass_page.comp.h"
#include "shaders/grass_page.vert.h"
#include "shaders/grass_shadow.vert.h"
#include "shaders/grass.vert.h"
#include "shaders/grass_velocity.vert.h"
#include "shaders/velocity.frag.h"
#include "shaders/shadow_page_terrain.comp.h"
#include "shaders/shadow_page_terrain.vert.h"
#include "shaders/shadow_terrain.vert.h"
#include "shaders/terrain.frag.h"
#include "shaders/terrain.vert.h"

namespace kaput {
namespace {

struct TerrainPush {
    glm::vec4 chunkOffset; // w = kaskada (cienie)
    glm::vec4 tile;        // xy = naroznik chunka w swiecie modulo kTilePeriod, z = woda
    glm::vec4 layers;      // 1 = tekstura warstwy wczytana
    glm::vec4 meadow;      // x = wiatr laki (< 0 = bez), terrain.frag
};
static_assert(sizeof(TerrainPush) <= 128);

// Trawa: zgodne z grass_cull.comp (Push, Tile) i grass.vert (Push).
struct GrassTile {
    glm::vec4 offset;
    glm::vec4 world;
    glm::vec4 chunk;
    std::uint32_t addressLo = 0, addressHi = 0;
    std::uint32_t blades = 0, pad = 0;
};
static_assert(sizeof(GrassTile) == 64);
struct GrassCullPush {
    glm::vec4 camera; // w: liczba kafelkow
    glm::vec4 params; // x: zasieg, y: wysokosc, z: pojemnosc poziomu, w: zdzbel w wierszu
    std::uint32_t tiles[2];
    std::uint32_t blades[2];
    std::uint32_t draws[2];
    glm::vec2 lodDistances;
    std::uint32_t benders[2];
};
static_assert(sizeof(GrassCullPush) <= 128);
struct GrassDrawPushData {
    std::uint32_t blades[2];
    std::uint32_t base = 0;
    std::uint32_t verts = 0;
    glm::vec4 params; // x: wiatr, y: zasieg, z: kaskada cieni
    glm::vec4 lod;    // xy: przejscie do nizszego poziomu (m), z: cienie trawy wlaczone
};
static_assert(sizeof(GrassDrawPushData) <= sizeof(TerrainPush));
struct GpuBlade { // common/grass.glsl: Blade
    glm::vec4 root, shape, look, ground;
};
static_assert(sizeof(GpuBlade) == 64);

// Strony cieni (1.12): common/shadow_page_terrain.glsl, common/grass.glsl (KAPUT_GRASS_PAGES).
struct TerrainPageChunk {
    glm::vec4 offset, box;
    std::uint32_t vertices[2], pad[2];
};
static_assert(sizeof(TerrainPageChunk) == 48);
struct TerrainPagePush {
    std::uint32_t chunks[2], list[2];
    std::uint32_t capacity, pad;
};
struct GrassPagePushData {
    GrassDrawPushData draw;
    std::uint32_t pages[2], source[2];
};
static_assert(sizeof(GrassDrawPushData) == 48 && sizeof(GrassPagePushData) == 64);
constexpr std::uint32_t kPageTile = 8;              // komorek na bok kafla
constexpr std::uint32_t kPageCapacity = 1u << 17;   // pary (kafel, strona)
constexpr std::uint32_t kGrassPagePairs = 262144;   // na poziom szczegolowosci
constexpr VkShaderStageFlags kPageStages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT;

constexpr std::uint32_t kGrassCapacity = 131072; // zdzbel na poziom szczegolowosci
constexpr std::uint32_t kGrassMaxTiles = 4096;
constexpr std::array<std::uint32_t, 3> kGrassVerts{15, 9, 3}; // 3, 2, 1 segment
const glm::vec2 kGrassLodDistances(18.0f, 40.0f);              // granice poziomow (m)

void splitAddress(VkDeviceAddress a, std::uint32_t (&out)[2]) {
    out[0] = static_cast<std::uint32_t>(a & 0xffffffffu);
    out[1] = static_cast<std::uint32_t>(a >> 32);
}

constexpr double kGrassTile = 16.0; // m; dzieli rozmiar chunka
// Okres powtarzania wspolrzednych tekstur i szumu: wielokrotnosc skal z terrain.frag (3, 6, 8, 9, 12, 18, 41, 72, 246 m) -
// liczymy go w double, wiec tekstury sa dokladne takze tysiace km od poczatku swiata.
constexpr double kTilePeriod = 2952.0;
constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

const std::array<VkVertexInputBindingDescription, 1> kBindings{{
    {0, sizeof(world::TerrainVertex), VK_VERTEX_INPUT_RATE_VERTEX},
}};
const std::array<VkVertexInputAttributeDescription, 2> kAttributes{{
    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(world::TerrainVertex, position))},
    {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(world::TerrainVertex, normal))},
}};

} // namespace

struct TerrainRenderer::GrassDrawPush : GrassDrawPushData {};
struct TerrainRenderer::GrassPagePush : GrassPagePushData {};

TerrainRenderer::TerrainRenderer(Renderer& renderer, TextureCache& textures, double chunkSize)
    : m_renderer(renderer), m_textures(textures), m_chunkSize(chunkSize) {
    VkDevice dev = renderer.device();

    std::array<VkDescriptorSetLayoutBinding, kLayerTextures.size()> bindings{};
    for (std::uint32_t i = 0; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = static_cast<std::uint32_t>(bindings.size()),
                                                  .pBindings = bindings.data()};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &m_setLayout));
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                        static_cast<std::uint32_t>(kLayerTextures.size()) * Renderer::kFramesInFlight};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .maxSets = Renderer::kFramesInFlight,
                                              .poolSizeCount = 1,
                                              .pPoolSizes = &poolSize};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_pool));
    for (VkDescriptorSet& set : m_sets) {
        const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                                .descriptorPool = m_pool,
                                                .descriptorSetCount = 1,
                                                .pSetLayouts = &m_setLayout};
        KAPUT_VK_CHECK(vkAllocateDescriptorSets(dev, &alloc, &set));
    }

    const std::array<VkDescriptorSetLayout, 2> setLayouts{renderer.frameSetLayout(), m_setLayout};
    const VkPushConstantRange pushRange{kPushStages, 0, sizeof(TerrainPush)};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
        .pSetLayouts = setLayouts.data(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pushRange,
    };
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));
    createPipelines();

    // Trawa: compute (set 0 = dane klatki, bufory przez adresy w push constants) i bufory.
    const VkPushConstantRange cullRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GrassCullPush)};
    const VkDescriptorSetLayout frameLayout = renderer.frameSetLayout();
    const VkPipelineLayoutCreateInfo cullLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                    .setLayoutCount = 1,
                                                    .pSetLayouts = &frameLayout,
                                                    .pushConstantRangeCount = 1,
                                                    .pPushConstantRanges = &cullRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &cullLayoutInfo, nullptr, &m_grassCullLayout));
    const VkShaderModule cs = vk::createShaderModule(dev, kSpv_grass_cull_comp);
    const VkComputePipelineCreateInfo cullInfo{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = cs,
                  .pName = "main"},
        .layout = m_grassCullLayout,
    };
    KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cullInfo, nullptr, &m_grassCull));
    vkDestroyShaderModule(dev, cs, nullptr);

    const VkPushConstantRange pageRange{kPageStages, 0, sizeof(GrassPagePushData)};
    const VkPipelineLayoutCreateInfo pageLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                    .setLayoutCount = 1,
                                                    .pSetLayouts = &frameLayout,
                                                    .pushConstantRangeCount = 1,
                                                    .pPushConstantRanges = &pageRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &pageLayoutInfo, nullptr, &m_pageLayout));
    auto pageCompute = [&](std::span<const std::uint32_t> spirv) {
        const VkShaderModule module = vk::createShaderModule(dev, spirv);
        const VkComputePipelineCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                      .module = module,
                      .pName = "main"},
            .layout = m_pageLayout,
        };
        VkPipeline pipeline = VK_NULL_HANDLE;
        KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
        vkDestroyShaderModule(dev, module, nullptr);
        return pipeline;
    };
    m_pageCull = pageCompute(kSpv_shadow_page_terrain_comp);
    m_grassPageCull = pageCompute(kSpv_grass_page_comp);
    if (renderer.context().clipDistance()) { // nie zaleza od MSAA
        vk::GraphicsPipelineDesc page;
        page.vertexSpirv = kSpv_shadow_page_terrain_vert;
        page.layout = m_pageLayout;
        page.depthFormat = m_renderer.shadowFormat();
        page.cullMode = VK_CULL_MODE_NONE;
        page.depthBiasConstant = -1.0f; // reverse-Z: odsuwamy od slonca
        page.depthBiasSlope = -2.0f;
        page.depthClamp = renderer.context().depthClampSupported();
        m_pagePipeline = vk::createGraphicsPipeline(dev, page);
        page.vertexSpirv = kSpv_grass_page_vert;
        m_grassPagePipeline = vk::createGraphicsPipeline(dev, page);
    }

    constexpr VkBufferUsageFlags kAddressed =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    m_grassBlades = renderer.createDeviceBuffer(sizeof(GpuBlade) * kGrassCapacity * 3, kAddressed);
    m_grassDraws = renderer.createDeviceBuffer(sizeof(VkDrawIndirectCommand) * 3,
                                               kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                   VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    for (std::uint32_t i = 0; i < Renderer::kFramesInFlight; ++i)
    {
        m_grassTiles[i] = renderer.createMappedBuffer(sizeof(GrassTile) * kGrassMaxTiles, kAddressed,
                                                      &m_grassTilesMapped[i]);
        m_grassBenders[i] = renderer.createMappedBuffer(sizeof(glm::uvec4) + sizeof(glm::vec4) * 2 * kMaxGrassBenders,
                                                        kAddressed, &m_grassBendersMapped[i]);
    }
}

TerrainRenderer::~TerrainRenderer() {
    m_renderer.waitIdle();
    clear();
    destroyPipelines();
    VkDevice dev = m_renderer.device();
    vkDestroyPipeline(dev, m_grassCull, nullptr);
    vkDestroyPipelineLayout(dev, m_grassCullLayout, nullptr);
    for (VkPipeline p : {m_pageCull, m_grassPageCull, m_pagePipeline, m_grassPagePipeline})
        if (p) vkDestroyPipeline(dev, p, nullptr);
    vkDestroyPipelineLayout(dev, m_pageLayout, nullptr);
    for (GpuBuffer& b : m_pageChunks) m_renderer.destroyBuffer(b);
    m_renderer.destroyBuffer(m_pageList);
    m_renderer.destroyBuffer(m_grassPageList);
    m_renderer.destroyBuffer(m_grassBlades);
    m_renderer.destroyBuffer(m_grassDraws);
    for (GpuBuffer& b : m_grassTiles) m_renderer.destroyBuffer(b);
    for (GpuBuffer& b : m_grassBenders) m_renderer.destroyBuffer(b);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
    vkDestroyDescriptorPool(dev, m_pool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
}

void TerrainRenderer::createPipelines() {
    VkDevice dev = m_renderer.device();
    m_samples = m_renderer.sampleCount();
    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_terrain_vert;
    desc.fragmentSpirv = kSpv_terrain_frag;
    desc.layout = m_layout;
    desc.bindings = kBindings;
    desc.attributes = kAttributes;
    desc.colorFormat = m_renderer.sceneColorFormat();
    desc.depthFormat = m_renderer.depthFormat();
    desc.samples = m_samples;
    m_pipeline = vk::createGraphicsPipeline(dev, desc);

    if (m_renderer.context().wireframeSupported()) {
        vk::GraphicsPipelineDesc wire = desc;
        wire.polygonMode = VK_POLYGON_MODE_LINE;
        wire.cullMode = VK_CULL_MODE_NONE;
        m_wireframePipeline = vk::createGraphicsPipeline(dev, wire);
    }

    vk::GraphicsPipelineDesc shadow;
    shadow.vertexSpirv = kSpv_shadow_terrain_vert;
    shadow.layout = m_layout;
    shadow.bindings = kBindings;
    shadow.attributes = std::span(kAttributes).first(1);
    shadow.depthFormat = m_renderer.shadowFormat();
    shadow.cullMode = VK_CULL_MODE_NONE;
    shadow.depthBiasConstant = -1.0f; // reverse-Z: odsuwamy od slonca (mniejsza glebia)
    shadow.depthBiasSlope = -2.0f;
    shadow.depthClamp = m_renderer.context().depthClampSupported();
    m_shadowPipeline = vk::createGraphicsPipeline(dev, shadow);

    vk::GraphicsPipelineDesc grass;
    grass.vertexSpirv = kSpv_grass_vert;
    grass.fragmentSpirv = kSpv_grass_frag;
    grass.layout = m_layout;
    grass.colorFormat = m_renderer.sceneColorFormat();
    grass.depthFormat = m_renderer.depthFormat();
    grass.samples = m_samples;
    grass.cullMode = VK_CULL_MODE_NONE; // zdzbla dwustronne
    m_grassPipeline = vk::createGraphicsPipeline(dev, grass);

    vk::GraphicsPipelineDesc grassVelocity;
    grassVelocity.vertexSpirv = kSpv_grass_velocity_vert;
    grassVelocity.fragmentSpirv = kSpv_velocity_frag;
    grassVelocity.layout = m_layout;
    grassVelocity.colorFormat = ScreenEffects::kVelocityFormat;
    grassVelocity.cullMode = VK_CULL_MODE_NONE;
    grassVelocity.depthTest = false;
    grassVelocity.depthWrite = false;
    m_grassVelocityPipeline = vk::createGraphicsPipeline(dev, grassVelocity);

    vk::GraphicsPipelineDesc grassShadow;
    grassShadow.vertexSpirv = kSpv_grass_shadow_vert;
    grassShadow.layout = m_layout;
    grassShadow.depthFormat = m_renderer.shadowFormat();
    grassShadow.cullMode = VK_CULL_MODE_NONE;
    grassShadow.depthBiasConstant = -1.0f; // reverse-Z: odsuwamy od slonca
    grassShadow.depthBiasSlope = -2.0f;
    grassShadow.depthClamp = m_renderer.context().depthClampSupported();
    m_grassShadowPipeline = vk::createGraphicsPipeline(dev, grassShadow);
}

void TerrainRenderer::destroyPipelines() {
    VkDevice dev = m_renderer.device();
    for (VkPipeline* p : {&m_pipeline, &m_wireframePipeline, &m_shadowPipeline, &m_grassPipeline,
                          &m_grassVelocityPipeline, &m_grassShadowPipeline}) {
        if (!*p) continue;
        VkPipeline old = *p;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
        *p = VK_NULL_HANDLE;
    }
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
                                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                             VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    e.vertexAddress = m_renderer.bufferAddress(e.vertices);
    e.resolution = data.resolution;
    // Zakres wysokosci kafelkow trawy (odrzucanie kafelkow plazy/sniegu i dokladniejszy frustum culling).
    const int tilesPerChunk = static_cast<int>(m_chunkSize / kGrassTile);
    const double cell = m_chunkSize / data.resolution;
    const int vpr = data.resolution + 1;
    e.tileHeights.assign(static_cast<std::size_t>(tilesPerChunk * tilesPerChunk), glm::vec2(0.0f));
    for (int tz = 0; tz < tilesPerChunk; ++tz) {
        for (int tx = 0; tx < tilesPerChunk; ++tx) {
            auto range = [&](int t) {
                const int a = std::clamp(static_cast<int>(std::floor(t * kGrassTile / cell)), 0, data.resolution);
                const int b = std::clamp(static_cast<int>(std::ceil((t + 1) * kGrassTile / cell)), 0, data.resolution);
                return std::pair{a, b};
            };
            const auto [x0, x1] = range(tx);
            const auto [z0, z1] = range(tz);
            glm::vec2 h(std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest());
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    const float y = data.vertices[static_cast<std::size_t>(z * vpr + x)].position.y;
                    h = {std::min(h.x, y), std::max(h.y, y)};
                }
            e.tileHeights[static_cast<std::size_t>(tz * tilesPerChunk + tx)] = h;
        }
    }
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

bool TerrainRenderer::chunkVisible(const Entry& e, const Frustum& frustum, const world::WorldPos& origin) const {
    const glm::vec3 offset(e.origin - origin); // roznica w double, wynik (maly) do float
    const auto cs = static_cast<float>(m_chunkSize);
    return frustum.intersectsAabb(offset + glm::vec3(0.0f, e.minY, 0.0f), offset + glm::vec3(cs, e.maxY, cs));
}

void TerrainRenderer::render(const FrameContext& frame, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                             bool wireframe, bool water, float meadowWind) {
    if (m_samples != m_renderer.sampleCount()) { // zmiana MSAA
        destroyPipelines();
        createPipelines();
    }
    const TerrainRenderStats grass = m_stats; // trawa liczona wczesniej (prepareGrass)
    m_stats = {};
    m_stats.grassTiles = grass.grassTiles;
    m_stats.grassBlades = grass.grassBlades;
    m_stats.chunks = m_chunks.size();
    if (m_chunks.empty()) return;

    // Tekstury warstw (widok moze sie zmienic po wczytaniu / hot reload) - set biezacej klatki.
    const std::uint32_t frameIndex = m_renderer.frameIndex();
    std::array<VkDescriptorImageInfo, kLayerTextures.size()> images{};
    glm::vec4 layers(0.0f);
    for (std::size_t i = 0; i < kLayerTextures.size(); ++i) {
        const VkImageView view = m_textures.view(kLayerTextures[i]);
        images[i] = {m_renderer.sampler(), view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        layers[static_cast<int>(i)] = view != m_textures.white() ? 1.0f : 0.0f;
    }
    const VkWriteDescriptorSet write{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .dstSet = m_sets[frameIndex],
                                     .dstBinding = 0,
                                     .descriptorCount = static_cast<std::uint32_t>(images.size()),
                                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                     .pImageInfo = images.data()};
    vkUpdateDescriptorSets(m_renderer.device(), 1, &write, 0, nullptr);

    VkCommandBuffer cmd = frame.cmd;
    const bool wire = wireframe && m_wireframePipeline;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wire ? m_wireframePipeline : m_pipeline);
    const std::array<VkDescriptorSet, 2> sets{m_renderer.frameSet(), m_sets[frameIndex]};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets.data(), 0, nullptr);

    for (auto& [coord, e] : m_chunks) {
        if (!chunkVisible(e, frustum, floatingOrigin)) continue;
        const TerrainPush push{
            glm::vec4(glm::vec3(e.origin - floatingOrigin), 0.0f),
            glm::vec4(static_cast<float>(std::fmod(e.origin.x, kTilePeriod)),
                      static_cast<float>(std::fmod(e.origin.z, kTilePeriod)), water ? 1.0f : 0.0f,
                      m_grassReady && !wireframe ? m_grassDistance : 0.0f),
            layers, glm::vec4(wireframe ? -1.0f : meadowWind, 0.0f, 0.0f, 0.0f)};
        vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &e.vertices.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, e.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, e.indexCount, 1, 0, 0, 0);

        ++m_stats.drawnChunks;
        m_stats.triangles += e.indexCount / 3;
    }
}

void TerrainRenderer::prepareGrass(VkCommandBuffer cmd, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                                   const world::WorldPos& camera, const GrassParams& params,
                                   std::span<const glm::vec4> benders) {
    m_grassReady = false;
    m_stats.grassTiles = 0;
    m_stats.grassBlades = 0;
    if (m_chunks.empty() || params.distance <= 0.0f || params.density <= 0.0f || params.height <= 0.0f) return;
    // Gesta siatka: zdzbel w wierszu kafelka, wielokrotnosc 4 (rangi zdzbel co 2. i co 4.).
    const int perRow =
        std::max(4, static_cast<int>(std::lround(kGrassTile * std::sqrt(params.density) / 4.0)) * 4);
    const double spacing = kGrassTile / perRow;
    const double maxDist = params.distance;
    const int tilesPerChunk = static_cast<int>(m_chunkSize / kGrassTile);
    auto* tiles = static_cast<GrassTile*>(m_grassTilesMapped[m_renderer.frameIndex()]);
    std::uint32_t count = 0;

    for (auto& [coord, e] : m_chunks) {
        if (e.vertexAddress == 0 || e.resolution <= 0 || e.tileHeights.empty()) continue;
        const double cx = std::clamp(camera.x, e.origin.x, e.origin.x + m_chunkSize);
        const double cz = std::clamp(camera.z, e.origin.z, e.origin.z + m_chunkSize);
        if (glm::length(glm::dvec2(cx - camera.x, cz - camera.z)) > maxDist) continue;
        if (e.maxY < 0.5f) continue; // caly pod woda / przy wodzie

        for (int tz = 0; tz < tilesPerChunk && count < kGrassMaxTiles; ++tz) {
            for (int tx = 0; tx < tilesPerChunk && count < kGrassMaxTiles; ++tx) {
                // Maska trawy (common/terrain.glsl) zaczyna sie od ~3 m (wysokosc + nieregularnosc granic),
                // konczy w sniegu - kafelki calkiem poza tym zakresem pomijamy.
                const glm::vec2 h = e.tileHeights[static_cast<std::size_t>(tz * tilesPerChunk + tx)];
                if (h.y < 2.5f || h.x > 195.0f) continue;
                const glm::dvec3 corner = e.origin + glm::dvec3(tx * kGrassTile, 0.0, tz * kGrassTile);
                const double nx = std::clamp(camera.x, corner.x, corner.x + kGrassTile);
                const double nz = std::clamp(camera.z, corner.z, corner.z + kGrassTile);
                const double nearDist = glm::length(glm::dvec3(nx - camera.x, 0.0, nz - camera.z));
                if (nearDist > maxDist) continue;
                const glm::vec3 offset(corner - floatingOrigin);
                const auto tile = static_cast<float>(kGrassTile);
                if (!frustum.intersectsAabb(offset + glm::vec3(0.0f, h.x, 0.0f),
                                            offset + glm::vec3(tile, h.y + params.height * 2.0f, tile)))
                    continue;
                // Najgesciej rosnace zdzbla, ktore w ogole siegaja do tego kafelka (rangi w grass_cull.comp).
                const int stride = nearDist < maxDist * 0.36 ? 1 : (nearDist < maxDist * 0.62 ? 2 : 4);
                GrassTile& t = tiles[count++];
                t.offset = glm::vec4(offset, static_cast<float>(spacing));
                // Jak vTile w terrain.vert: fmod naroznika chunka + pozycja w chunku.
                t.world = glm::vec4(static_cast<float>(std::fmod(e.origin.x, kTilePeriod) + tx * kGrassTile),
                                    static_cast<float>(std::fmod(e.origin.z, kTilePeriod) + tz * kGrassTile),
                                    static_cast<float>(stride), 0.0f);
                t.chunk = glm::vec4(static_cast<float>(tx * kGrassTile), static_cast<float>(tz * kGrassTile),
                                    static_cast<float>(m_chunkSize / e.resolution), static_cast<float>(e.resolution));
                t.addressLo = static_cast<std::uint32_t>(e.vertexAddress & 0xffffffffu);
                t.addressHi = static_cast<std::uint32_t>(e.vertexAddress >> 32);
                t.blades = static_cast<std::uint32_t>(perRow / stride);
                m_stats.grassBlades += static_cast<std::size_t>(t.blades) * t.blades;
            }
        }
    }
    m_stats.grassTiles = count;
    if (count == 0) return;
    m_renderer.flushMappedBuffer(m_grassTiles[m_renderer.frameIndex()]);

    auto memoryBarrier = [cmd](VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                               VkAccessFlags2 dstAccess) {
        const VkMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                 .srcStageMask = srcStage,
                                 .srcAccessMask = srcAccess,
                                 .dstStageMask = dstStage,
                                 .dstAccessMask = dstAccess};
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cmd, &dep);
    };
    // Poprzednia klatka mogla jeszcze czytac liczniki i zdzbla.
    memoryBarrier(VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, 0,
                  VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
    std::array<VkDrawIndirectCommand, 3> draws{};
    for (std::size_t i = 0; i < draws.size(); ++i) draws[i] = {kGrassVerts[i], 0, 0, 0};
    vkCmdUpdateBuffer(cmd, m_grassDraws.buffer, 0, sizeof(draws), draws.data());
    memoryBarrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // Obiekty przygniatajace trawe: licznik + pary AABB.
    const std::size_t benderCount = std::min(benders.size() / 2, kMaxGrassBenders);
    auto* bendersOut = static_cast<std::byte*>(m_grassBendersMapped[m_renderer.frameIndex()]);
    const glm::uvec4 header(static_cast<std::uint32_t>(benderCount), 0u, 0u, 0u);
    std::memcpy(bendersOut, &header, sizeof(header));
    if (benderCount > 0) std::memcpy(bendersOut + sizeof(header), benders.data(), sizeof(glm::vec4) * 2 * benderCount);
    m_renderer.flushMappedBuffer(m_grassBenders[m_renderer.frameIndex()]);

    GrassCullPush push{};
    push.camera = glm::vec4(glm::vec3(camera - floatingOrigin), static_cast<float>(count));
    push.params = glm::vec4(params.distance, params.height, static_cast<float>(kGrassCapacity), static_cast<float>(perRow));
    splitAddress(m_renderer.bufferAddress(m_grassTiles[m_renderer.frameIndex()]), push.tiles);
    splitAddress(m_renderer.bufferAddress(m_grassBlades), push.blades);
    splitAddress(m_renderer.bufferAddress(m_grassDraws), push.draws);
    push.lodDistances = kGrassLodDistances;
    splitAddress(m_renderer.bufferAddress(m_grassBenders[m_renderer.frameIndex()]), push.benders);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_grassCull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_grassCullLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_grassCullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    const auto groups = static_cast<std::uint32_t>((perRow * perRow + 63) / 64);
    vkCmdDispatch(cmd, groups, count, 1);

    memoryBarrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    m_grassReady = true;
    m_grassDistance = params.distance;
}

TerrainRenderer::GrassDrawPush TerrainRenderer::grassPush(std::uint32_t lod, const GrassParams& params, float cascade) const {
    GrassDrawPush push{};
    splitAddress(m_renderer.bufferAddress(m_grassBlades), push.blades);
    push.params = glm::vec4(params.wind, params.distance, cascade, 0.0f);
    push.base = lod * kGrassCapacity;
    push.verts = kGrassVerts[lod];
    // Geomorfing w ostatnich 35% poziomu (common/grass.glsl); ostatni poziom - bez przejscia.
    const float end = lod < 2 ? kGrassLodDistances[static_cast<int>(lod)] : 1e9f;
    push.lod = glm::vec4(end * 0.65f, end, params.shadows ? 1.0f : 0.0f, 0.0f);
    return push;
}

void TerrainRenderer::drawGrass(VkCommandBuffer cmd, std::uint32_t lods, const GrassParams& params, float cascade) {
    for (std::uint32_t lod = 0; lod < lods; ++lod) {
        const GrassDrawPush push = grassPush(lod, params, cascade);
        vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
        vkCmdDrawIndirect(cmd, m_grassDraws.buffer, lod * sizeof(VkDrawIndirectCommand), 1,
                          sizeof(VkDrawIndirectCommand));
    }
}

void TerrainRenderer::renderGrass(const FrameContext& frame, const GrassParams& params) {
    if (!m_grassReady || !m_grassPipeline) return;
    VkCommandBuffer cmd = frame.cmd;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_grassPipeline);
    const std::array<VkDescriptorSet, 2> sets{m_renderer.frameSet(), m_sets[m_renderer.frameIndex()]};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets.data(), 0, nullptr);
    drawGrass(cmd, 3, params, 0.0f);
}

void TerrainRenderer::renderGrassVelocity(VkCommandBuffer cmd, const GrassParams& params) {
    if (!m_grassReady || !m_grassVelocityPipeline) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_grassVelocityPipeline);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
    drawGrass(cmd, 3, params, 0.0f);
}

void TerrainRenderer::renderGrassShadow(VkCommandBuffer cmd, std::uint32_t cascade, const GrassParams& params) {
    if (!m_grassReady || !m_grassShadowPipeline) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_grassShadowPipeline);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
    drawGrass(cmd, 3, params, static_cast<float>(cascade));
}

void TerrainRenderer::renderShadow(VkCommandBuffer cmd, std::uint32_t cascade, const Frustum& casterFrustum,
                                   const world::WorldPos& floatingOrigin) {
    if (m_chunks.empty() || !m_shadowPipeline) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeline);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
    for (auto& [coord, e] : m_chunks) {
        if (!chunkVisible(e, casterFrustum, floatingOrigin)) continue;
        const TerrainPush push{glm::vec4(glm::vec3(e.origin - floatingOrigin), static_cast<float>(cascade)),
                               glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f)};
        vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &e.vertices.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, e.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, e.indexCount, 1, 0, 0, 0);
    }
}

std::optional<std::pair<glm::dvec3, glm::dvec3>> TerrainRenderer::chunkBounds(world::ChunkCoord coord) const {
    const auto it = m_chunks.find(coord);
    if (it == m_chunks.end()) return std::nullopt;
    const Entry& e = it->second;
    return std::pair{e.origin + glm::dvec3(0.0, e.minY, 0.0), e.origin + glm::dvec3(m_chunkSize, e.maxY, m_chunkSize)};
}

void TerrainRenderer::prepareShadowPages(VkCommandBuffer cmd, const world::WorldPos& floatingOrigin, const GrassParams& grass) {
    m_pagesReady = false;
    m_grassPagesReady = false;
    if (!m_pagePipeline) return;
    constexpr VkBufferUsageFlags kListUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                              VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    auto barrier = [cmd](VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                         VkAccessFlags2 dstAccess) {
        const VkMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                 .srcStageMask = srcStage,
                                 .srcAccessMask = srcAccess,
                                 .dstStageMask = dstStage,
                                 .dstAccessMask = dstAccess};
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cmd, &dep);
    };
    const std::uint32_t fi = m_renderer.frameIndex();
    const auto wanted = static_cast<std::uint32_t>(std::min<std::size_t>(m_chunks.size(), 65535));
    if (m_pageChunkCapacity[fi] < wanted) {
        m_renderer.destroyBuffer(m_pageChunks[fi]);
        m_pageChunkCapacity[fi] = std::max(wanted + wanted / 2, 256u);
        m_pageChunks[fi] = m_renderer.createMappedBuffer(sizeof(TerrainPageChunk) * m_pageChunkCapacity[fi],
                                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                         &m_pageChunksMapped[fi]);
    }
    std::uint32_t count = 0;
    auto* out = static_cast<TerrainPageChunk*>(m_pageChunksMapped[fi]);
    for (const auto& [coord, e] : m_chunks) {
        if (count >= wanted) break;
        if (e.vertexAddress == 0 || e.resolution < static_cast<int>(kPageTile)) continue;
        TerrainPageChunk& c = out[count++];
        c.offset = glm::vec4(glm::vec3(e.origin - floatingOrigin), static_cast<float>(e.resolution));
        c.box = glm::vec4(e.minY, e.maxY, static_cast<float>(m_chunkSize / e.resolution), static_cast<float>(m_chunkSize));
        splitAddress(e.vertexAddress, c.vertices);
    }
    const bool blades = m_grassReady && grass.shadows && m_grassPagePipeline;
    if (count == 0 && !blades) return;
    if (!m_pageList) m_pageList = m_renderer.createDeviceBuffer(sizeof(glm::uvec4) + sizeof(glm::uvec2) * kPageCapacity, kListUsage);
    if (blades && !m_grassPageList)
        m_grassPageList = m_renderer.createDeviceBuffer(sizeof(glm::uvec4) * 4 + sizeof(glm::uvec2) * kGrassPagePairs * 3, kListUsage);

    // Poprzednia klatka mogla jeszcze czytac listy.
    barrier(VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, 0,
            VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
    const glm::uvec4 command(kPageTile * kPageTile * 6, 0u, 0u, 0u);
    vkCmdUpdateBuffer(cmd, m_pageList.buffer, 0, sizeof(command), &command);
    if (blades) {
        std::array<glm::uvec4, 4> draws{};
        for (std::size_t i = 0; i < kGrassVerts.size(); ++i) draws[i] = glm::uvec4(kGrassVerts[i], 0u, 0u, 0u);
        vkCmdUpdateBuffer(cmd, m_grassPageList.buffer, 0, sizeof(draws), draws.data());
    }
    // Takze liczniki zdzbel z prepareGrass (jej bariera obejmuje tylko rysowanie).
    barrier(VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pageLayout, 0, 1, &frameSet, 0, nullptr);
    if (count > 0) {
        m_renderer.flushMappedBuffer(m_pageChunks[fi]);
        TerrainPagePush push{};
        splitAddress(m_renderer.bufferAddress(m_pageChunks[fi]), push.chunks);
        splitAddress(m_renderer.bufferAddress(m_pageList), push.list);
        push.capacity = kPageCapacity;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pageCull);
        vkCmdPushConstants(cmd, m_pageLayout, kPageStages, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, count, 1, 1);
        m_pagesReady = true;
    }
    if (blades) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_grassPageCull);
        for (std::uint32_t lod = 0; lod < 3; ++lod) {
            const GrassPagePush push = grassPagePush(lod, grass);
            vkCmdPushConstants(cmd, m_pageLayout, kPageStages, 0, sizeof(push), &push);
            vkCmdDispatch(cmd, (kGrassCapacity + 63) / 64, 1, 1);
        }
        m_grassPagesReady = true;
    }
}

TerrainRenderer::GrassPagePush TerrainRenderer::grassPagePush(std::uint32_t lod, const GrassParams& params) const {
    GrassPagePush push{};
    push.draw = static_cast<const GrassDrawPushData&>(grassPush(lod, params, 0.0f));
    push.draw.lod.w = static_cast<float>(lod);
    splitAddress(m_renderer.bufferAddress(m_grassPageList), push.pages);
    splitAddress(m_renderer.bufferAddress(m_grassDraws), push.source);
    return push;
}

void TerrainRenderer::renderShadowPages(VkCommandBuffer cmd, const GrassParams& grass) {
    if (!m_pagesReady && !m_grassPagesReady) return;
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pageLayout, 0, 1, &frameSet, 0, nullptr);
    if (m_pagesReady) {
        TerrainPagePush push{};
        splitAddress(m_renderer.bufferAddress(m_pageChunks[m_renderer.frameIndex()]), push.chunks);
        splitAddress(m_renderer.bufferAddress(m_pageList), push.list);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pagePipeline);
        vkCmdPushConstants(cmd, m_pageLayout, kPageStages, 0, sizeof(push), &push);
        vkCmdDrawIndirect(cmd, m_pageList.buffer, 0, 1, sizeof(VkDrawIndirectCommand));
    }
    if (m_grassPagesReady) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_grassPagePipeline);
        for (std::uint32_t lod = 0; lod < 3; ++lod) {
            const GrassPagePush push = grassPagePush(lod, grass);
            vkCmdPushConstants(cmd, m_pageLayout, kPageStages, 0, sizeof(push), &push);
            vkCmdDrawIndirect(cmd, m_grassPageList.buffer, sizeof(glm::uvec4) * lod, 1, sizeof(VkDrawIndirectCommand));
        }
    }
}

} // namespace kaput
