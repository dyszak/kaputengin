#include "kaput/render/VirtualShadowMap.h"

#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <unordered_map>
#include <utility>

// SPIR-V wygenerowany z engine/shaders przy budowaniu (kaput_compile_shaders).
#include "shaders/shadow_clear.vert.h"
#include "shaders/shadow_mark.comp.h"
#include "shaders/shadow_pages.comp.h"

namespace kaput {
namespace {

struct GpuLevel { // frame.glsl: KaputShadowLevel
    glm::vec4 x, y;
    glm::ivec4 origin;
};
struct GpuHeader { // frame.glsl: KaputShadowPages - czesc z CPU
    glm::vec4 depthRow;
    glm::vec4 params;
    glm::vec4 prevCamera;
    glm::uvec4 pool;
    glm::uvec4 control;
    GpuLevel levels[vsm::kLevels];
};
static_assert(sizeof(GpuHeader) == 560);
struct GpuCounters { // dalej: zerowane co klatke i stan
    glm::uvec4 counters;
    glm::uvec4 clearDraw;
    glm::uvec4 candidates;
    glm::uvec2 blocks[vsm::kLevels];
    glm::uvec2 classes[vsm::kLevels + 2];
    glm::uvec4 state;
};
static_assert(sizeof(GpuCounters) == 240 && offsetof(GpuCounters, state) == 224);
constexpr VkDeviceSize kCountersOffset = sizeof(GpuHeader);
constexpr VkDeviceSize kRequestedOffset = 800 + 2 * 4 * VkDeviceSize(vsm::kSlots);
constexpr VkDeviceSize kRequestedBytes = vsm::kSlots / 8;
constexpr VkDeviceSize kDrawnOffset = kRequestedOffset + kRequestedBytes;
constexpr VkDeviceSize kDrawnBytes = 8 * VkDeviceSize(vsm::kLevels) * vsm::kWindow;
static_assert(kRequestedOffset == 328480 && kDrawnOffset == 333600);
constexpr std::uint32_t kMaxPages = 2048;
static_assert(kDrawnOffset + kDrawnBytes + kMaxPages * (16 + 16 + 4 + 12) == Renderer::kShadowPagesBytes);

struct PagesPush { // shadow_pages.comp: Push
    glm::uvec4 cfg;
    std::uint32_t boxes[2];
};
struct GpuBox {
    glm::vec4 center, extent;
};

constexpr VkAccessFlags2 kStorageRW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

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

VkPipeline computePipeline(VkDevice dev, VkPipelineLayout layout, std::span<const std::uint32_t> spirv) {
    const VkShaderModule cs = vk::createShaderModule(dev, spirv);
    const VkComputePipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = cs,
                  .pName = "main"},
        .layout = layout,
    };
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult result = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(dev, cs, nullptr);
    KAPUT_VK_CHECK(result);
    return pipeline;
}

} // namespace

VirtualShadowMap::VirtualShadowMap(Renderer& renderer) : m_renderer(renderer) {
    VkDevice dev = renderer.device();
    const VkDescriptorSetLayout frameLayout = renderer.frameSetLayout();
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PagesPush)};
    const VkPipelineLayoutCreateInfo layoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                .setLayoutCount = 1,
                                                .pSetLayouts = &frameLayout,
                                                .pushConstantRangeCount = 1,
                                                .pPushConstantRanges = &range};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));
    m_pages = computePipeline(dev, m_layout, kSpv_shadow_pages_comp);
    m_mark = computePipeline(dev, m_layout, kSpv_shadow_mark_comp);
    vk::GraphicsPipelineDesc clear;
    clear.vertexSpirv = kSpv_shadow_clear_vert;
    clear.layout = m_layout;
    clear.depthFormat = renderer.shadowFormat();
    clear.cullMode = VK_CULL_MODE_NONE;
    clear.depthCompare = VK_COMPARE_OP_ALWAYS;
    m_clear = vk::createGraphicsPipeline(dev, clear);
    for (std::uint32_t i = 0; i < Renderer::kFramesInFlight; ++i) {
        m_boxes[i] = renderer.createMappedBuffer(sizeof(GpuBox) * (ShadowDirtyBoxes::kMaxBoxes + kMaxReceivers),
                                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                 &m_boxesMapped[i]);
        m_readback[i] = renderer.createReadbackBuffer(sizeof(GpuCounters), &m_readbackMapped[i]);
    }
}

VirtualShadowMap::~VirtualShadowMap() {
    m_renderer.waitIdle();
    VkDevice dev = m_renderer.device();
    for (VkPipeline p : {m_pages, m_mark, m_clear}) vkDestroyPipeline(dev, p, nullptr);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
    for (GpuBuffer& b : m_boxes) m_renderer.destroyBuffer(b);
    for (GpuBuffer& b : m_readback) m_renderer.destroyBuffer(b);
}

void VirtualShadowMap::skip() {
    m_map.invalidate();
    m_dirty.clear();
    m_stats = {};
    m_readbackValid.fill(false);
}

void VirtualShadowMap::readStats() {
    const std::uint32_t fi = m_renderer.frameIndex();
    if (!m_readbackValid[fi]) return;
    m_renderer.invalidateMappedBuffer(m_readback[fi]);
    GpuCounters c;
    std::memcpy(&c, m_readbackMapped[fi], sizeof(c));
    m_stats.drawnPages = c.counters.x;
    m_stats.requestedPages = c.counters.y;
    m_stats.missingPages = c.counters.z;
    m_stats.mappedPages = c.candidates.w;
    m_stats.budget = c.state.x;
    m_stats.overflow = (c.state.y != 0 ? 1u : 0u) | (c.state.z != 0 ? 2u : 0u);
    m_readbackValid[fi] = false;
}

void VirtualShadowMap::prepare(VkCommandBuffer cmd, const VirtualShadowParams& params) {
    readStats();
    m_stats.active = true;
    const std::uint32_t fi = m_renderer.frameIndex();
    const bool moved = m_map.update(params.sun, params.camera, params.floatingOrigin);
    bool reset = moved;
    if (m_key != params.casterKey || m_generation != m_renderer.shadowGeneration()) reset = true;
    m_key = params.casterKey;
    m_generation = m_renderer.shadowGeneration();
    if (reset) m_prevCamera = params.camera;
    // Ruch slonca uniewaznia wszystkie strony (co klatke albo, gdy wolny, co kilkanascie - tolerancja w ShadowClipmap):
    // bez stron zapasowych, jesli sa pelne drzew (las bez kolumn koron; zamiast nich piksele przy brzegu kadru zadaja stron tuz poza nim,
    // shadow_mark.comp), a przy szybkim ruchu (albo zbyt wielu stronach) takze poziomy 2x grubsze (4x mniej stron).
    // Tylko slonce - zmiany ustawien i wczytywanie (casterKey) to nie ruch.
    if (moved && m_everReset) {
        const std::uint32_t since = m_frame - m_lastReset;
        if (since <= kSunSlowFrames) m_sunSlowUntil = m_frame + kSunSlowFrames;
        if (since <= kSunFastFrames) m_sunFastUntil = m_frame + kSunFastFrames;
    }
    if (moved) {
        m_everReset = true;
        m_lastReset = m_frame;
    }
    const bool sunSlow = m_frame < m_sunSlowUntil, sunFast = m_frame < m_sunFastUntil;
    // Wolny ruch: grubiej tylko, gdy komplet stron nie miesci sie w budzecie jednej klatki (inaczej bliskie gasna po zmianie).
    const bool coarse = sunSlow && (m_sunCoarse || sunFast || m_stats.requestedPages * 10 > kPageBudget * 9);
    if (coarse != m_sunCoarse) m_biasFrame = m_frame + 16; // odczyt liczby stron jest jeszcze sprzed zmiany
    m_sunCoarse = coarse;
    // Pula za mala na zadane strony (4K, daleki zasieg): wszystkie poziomy grubsze po trochu (krok = ok. 2x mniej stron) -
    // inaczej miejsca zabrakloby zawsze najdrobniejszym, czyli najblizszym cieniom.
    if (m_frame >= m_biasFrame) {
        // W ruchu slonca komplet stron musi sie zmiescic w budzecie jednej klatki, a mniej zadan nie znaczy, ze pula wystarczy
        // po jego zatrzymaniu.
        const std::uint32_t room = m_sunCoarse ? std::min(kPageBudget, m_renderer.shadowPoolPages()) : m_renderer.shadowPoolPages();
        const float used = static_cast<float>(m_stats.requestedPages) / static_cast<float>(room);
        const std::uint32_t bias = used > 0.9f                                     ? std::min(m_poolBias + 1, 6u)
                                   : used < 0.35f && !sunSlow && m_poolBias > 0 ? m_poolBias - 1
                                                                                : m_poolBias;
        if (bias != m_poolBias) m_biasFrame = m_frame + 16; // zadania i odczyt spozniaja sie o kilka klatek
        m_poolBias = bias;
    }
    const float texels = params.texels * (m_sunCoarse ? 2.0f : 1.0f) * std::exp2(0.5f * static_cast<float>(m_poolBias));
    ++m_frame;

    // Poziomy: do zasiegu cieni. Zapas: strony o poziom grubsze niz na koncu bliskiego zasiegu (kSpareDistance), wokol
    // kamery zawsze (gdy drobniejszej jeszcze nie ma); dalej piksele przy brzegu kadru zadaja stron tuz poza nim, a najgrubszy
    // poziom trzyma strony do kSpareFarDistance (poza ruchem slonca). Okno najgrubszego poziomu musi objac caly zasieg.
    const float pixelAngle = 2.0f / std::max(params.projScale * params.sceneHeight, 1.0f);
    const float spareDistance = std::min(params.distance, kSpareDistance);
    const std::uint32_t spareLevel = std::min(shadowClipLevel(spareDistance, pixelAngle, 1.0f / texels) + 1, vsm::kLevels - 1);
    std::uint32_t last = std::max(shadowClipLevel(params.distance, pixelAngle, 1.0f / texels), spareLevel);
    while (last + 1 < vsm::kLevels && (vsm::kWindow / 2 - 1) * shadowClipPage(last) < static_cast<double>(params.distance)) ++last;
    const float spareFar = sunSlow || last == spareLevel ? 0.0f : std::min(params.distance, kSpareFarDistance);
    const bool spare = !sunSlow || spareLevel >= params.forestLevel;
    GpuHeader header{};
    header.depthRow = m_map.depthRow();
    header.params = glm::vec4(pixelAngle * texels / static_cast<float>(vsm::kFinestTexel),
                              static_cast<float>(vsm::kFinestTexel), params.distance,
                              params.water ? static_cast<float>(*params.water - params.floatingOrigin.y) : -1e9f);
    header.prevCamera = glm::vec4(glm::vec3(m_prevCamera - params.floatingOrigin),
                                  static_cast<float>(params.forestLevel));
    m_prevCamera = params.camera;
    const VkExtent2D pool = m_renderer.shadowPoolExtent();
    header.pool = glm::uvec4(m_renderer.shadowPoolPages(), Renderer::kShadowPoolRow, pool.width, pool.height);
    // Nagle odsloniety widok (setki nowych stron) rozklada sie na 2 klatki zamiast jednej dlugiej; po zmianie slonca albo
    // ustawien nie ma starych stron ani zapasu, wiec komplet od razu.
    header.control = glm::uvec4(m_frame, (reset ? 1u : 0u) | (m_dirty.all() ? 2u : 0u) | (sunSlow ? 4u : 0u), last + 1,
                                std::min(reset || sunSlow ? kPageBudget : kPageBudget / 2, m_renderer.shadowPoolPages()));
    for (std::uint32_t k = 0; k < vsm::kLevels; ++k) {
        const ShadowClipLevel& l = m_map.levels()[k];
        const float metres = spare && k == spareLevel ? spareDistance : k == last ? spareFar : 0.0f;
        const auto radius = static_cast<std::int32_t>(metres / static_cast<float>(shadowClipTexel(k)));
        header.levels[k] = {l.x, l.y, glm::ivec4(l.origin, radius, spare ? static_cast<std::int32_t>(spareDistance) : 0)};
    }

    m_dirty.compact();
    std::uint32_t boxes = 0;
    if (!reset && !m_dirty.all()) {
        auto* out = static_cast<GpuBox*>(m_boxesMapped[fi]);
        for (const ShadowDirtyBoxes::Box& b : m_dirty.boxes())
            out[boxes++] = {glm::vec4(glm::vec3((b.min + b.max) * 0.5 - params.floatingOrigin), static_cast<float>(b.minLevel)),
                            glm::vec4(glm::vec3((b.max - b.min) * 0.5) + 0.01f, static_cast<float>(b.maxLevel))};
        if (boxes > 0) m_renderer.flushMappedBuffer(m_boxes[fi]);
    }
    m_stats.boxes = boxes;
    m_dirty.clear();

    // Poprzednia klatka mogla jeszcze czytac tablice (cieniowanie) i oznaczac strony.
    const VkBuffer pages = m_renderer.shadowPages().buffer;
    memoryBarrier(cmd,
                  VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT | kStorageRW);
    vkCmdUpdateBuffer(cmd, pages, 0, sizeof(header), &header);
    vkCmdFillBuffer(cmd, pages, kCountersOffset, offsetof(GpuCounters, state), 0);
    vkCmdFillBuffer(cmd, pages, kDrawnOffset, kDrawnBytes, 0);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kStorageRW);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pages);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &frameSet, 0, nullptr);
    PagesPush push{};
    const VkDeviceAddress boxAddress = m_renderer.bufferAddress(m_boxes[fi]);
    push.boxes[0] = static_cast<std::uint32_t>(boxAddress & 0xffffffffu);
    push.boxes[1] = static_cast<std::uint32_t>(boxAddress >> 32);
    auto stage = [&](std::uint32_t index, std::uint32_t groups) {
        push.cfg = glm::uvec4(index, boxes, 0u, 0u);
        vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, groups, 1, 1);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kStorageRW);
    };
    stage(0, 1);
    if (boxes > 0) stage(1, boxes);
    stage(2, vsm::kSlots / 64);
    stage(3, (m_renderer.shadowPoolPages() + 63) / 64);
    stage(4, vsm::kSlots / 64);
    stage(5, (vsm::kLevels * vsm::kWindow + 63) / 64);
    // Zadania zuzyte - piksele tej klatki oznacza strony od nowa (mark).
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(cmd, pages, kRequestedOffset, kRequestedBytes, 0);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  kStorageRW);
}

void VirtualShadowMap::finish(VkCommandBuffer cmd) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    const std::uint32_t fi = m_renderer.frameIndex();
    const VkBufferCopy region{kCountersOffset, 0, sizeof(GpuCounters)};
    vkCmdCopyBuffer(cmd, m_renderer.shadowPages().buffer, m_readback[fi].buffer, 1, &region);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_HOST_READ_BIT);
    m_readbackValid[fi] = true;
}

void VirtualShadowMap::clear(VkCommandBuffer cmd) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_clear);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &frameSet, 0, nullptr);
    vkCmdDrawIndirect(cmd, m_renderer.shadowPages().buffer, kCountersOffset + offsetof(GpuCounters, clearDraw), 1,
                      sizeof(VkDrawIndirectCommand));
}

void VirtualShadowMap::setReceivers(std::span<const glm::vec4> bounds, const glm::vec3& camera) {
    std::vector<std::pair<float, std::size_t>> order;
    order.reserve(bounds.size() / 2);
    for (std::size_t i = 0; i + 1 < bounds.size(); i += 2) {
        const glm::vec3 lo(bounds[i]), hi(bounds[i + 1]);
        order.emplace_back(glm::length(glm::clamp(camera, lo, hi) - camera), i);
    }
    if (order.size() > kMaxReceivers) { // najblizsze
        std::nth_element(order.begin(), order.begin() + kMaxReceivers, order.end());
        order.resize(kMaxReceivers);
    }
    m_receivers = static_cast<std::uint32_t>(order.size());
    if (order.empty()) return;
    const std::uint32_t fi = m_renderer.frameIndex();
    auto* out = static_cast<GpuBox*>(m_boxesMapped[fi]) + ShadowDirtyBoxes::kMaxBoxes;
    for (const auto& [distance, i] : order) *out++ = {(bounds[i] + bounds[i + 1]) * 0.5f, (bounds[i + 1] - bounds[i]) * 0.5f};
    m_renderer.flushMappedBuffer(m_boxes[fi]);
}

float VirtualShadowMap::farDistance(float sceneDistance, float terrainDistance, float fogDensity) {
    // applyFog: exp(-(d * gestosc)^2) = 1/32.
    const float fog = fogDensity > 1e-6f ? std::sqrt(std::log(32.0f)) / fogDensity : 1e9f;
    return std::max(sceneDistance, std::min({terrainDistance, fog, static_cast<float>(vsm::kMaxDistance)}));
}

float VirtualShadowMap::casterReach(float distance, float projScale, float sceneHeight, float texels) {
    // Najgrubszy uzywany poziom (takze przy grubszych w ruchu slonca i pelnej puli): strona wystaje poza zasieg o przekatna.
    const float pixelAngle = 2.0f / std::max(projScale * sceneHeight, 1.0f);
    const std::uint32_t last = std::min(shadowClipLevel(distance, pixelAngle, 0.0625f / texels) + 1, vsm::kLevels - 1);
    return distance + 1.5f * static_cast<float>(shadowClipPage(last));
}

void ShadowDirtyBoxes::compact() {
    for (double cell = 8.0; !m_all && m_boxes.size() > kMaxBoxes; cell *= 2.0) {
        std::unordered_map<std::uint64_t, std::size_t> cells;
        std::vector<Box> merged;
        for (const Box& b : m_boxes) {
            const glm::i64vec3 c(glm::floor((b.min + b.max) * 0.5 / cell));
            const std::uint64_t key = (static_cast<std::uint64_t>(c.x) & 0x1FFFFF) | (static_cast<std::uint64_t>(c.y) & 0x1FFFFF) << 21 |
                                      (static_cast<std::uint64_t>(c.z) & 0x1FFFFF) << 42;
            const auto [it, added] = cells.try_emplace(key, merged.size());
            if (added) merged.push_back(b);
            else {
                Box& m = merged[it->second];
                m.min = glm::min(m.min, b.min);
                m.max = glm::max(m.max, b.max);
                m.minLevel = std::min(m.minLevel, b.minLevel);
                m.maxLevel = std::max(m.maxLevel, b.maxLevel);
            }
        }
        m_boxes = std::move(merged);
    }
}

void VirtualShadowMap::mark(VkCommandBuffer cmd) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, 0,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kStorageRW);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_mark);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &frameSet, 0, nullptr);
    const VkExtent2D ext = m_renderer.sceneExtent();
    vkCmdDispatch(cmd, (ext.width + 15) / 16, (ext.height + 15) / 16, 1);
    if (m_receivers > 0) {
        PagesPush push{.cfg = glm::uvec4(6u, m_receivers, 0u, 0u), .boxes = {}};
        const VkDeviceAddress address = m_renderer.bufferAddress(m_boxes[m_renderer.frameIndex()]) +
                                        sizeof(GpuBox) * ShadowDirtyBoxes::kMaxBoxes;
        push.boxes[0] = static_cast<std::uint32_t>(address & 0xffffffffu);
        push.boxes[1] = static_cast<std::uint32_t>(address >> 32);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pages);
        vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, m_receivers, 4, 1); // do 256 stron na poziom
        m_receivers = 0;
    }
    // Czytaja dalej shadery rysowania (przezroczyste) i przydzial nastepnej klatki.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

} // namespace kaput
