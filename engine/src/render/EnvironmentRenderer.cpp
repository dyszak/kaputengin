#include "kaput/render/EnvironmentRenderer.h"

#include "kaput/render/vk/Pipeline.h"

#include <array>
#include <cmath>
#include <vector>

#include "shaders/sky.frag.h"
#include "shaders/sky.vert.h"
#include "shaders/water.frag.h"
#include "shaders/water.vert.h"

namespace kaput {
namespace {

struct WaterPush {
    glm::vec4 origin; // xy = kamera (x, z) modulo kWavePeriod, z = oczko poziomu 0, w = liczba poziomow
    glm::vec4 params; // x = poziom wody wzgledem floating origin, y = stan morza, z = kat wiatru, w = zasieg
    glm::vec4 color;  // rgb, a = metnosc
};
static_assert(sizeof(WaterPush) <= 128);

constexpr int kGrid = 64;              // oczek na bok jednego poziomu LOD (kHalf w water.vert = kGrid / 2)
constexpr double kWavePeriod = 4096.0; // kOceanPeriod w common/ocean.glsl
constexpr float kCell0 = 0.25f;        // oczko najdrobniejszego poziomu (m)
constexpr int kMaxLevels = 14;
constexpr float kWindAngle = 0.6f;
constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

const std::array<VkVertexInputBindingDescription, 1> kWaterBindings{{{0, sizeof(glm::vec2), VK_VERTEX_INPUT_RATE_VERTEX}}};
const std::array<VkVertexInputAttributeDescription, 1> kWaterAttributes{{{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}}};

VkPipelineLayout makeLayout(Renderer& r, std::uint32_t pushSize) {
    const VkDescriptorSetLayout set = r.frameSetLayout();
    const VkPushConstantRange range{kStages, 0, pushSize};
    const VkPipelineLayoutCreateInfo info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .setLayoutCount = 1,
                                          .pSetLayouts = &set,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges = &range};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    KAPUT_VK_CHECK(vkCreatePipelineLayout(r.device(), &info, nullptr, &layout));
    return layout;
}

} // namespace

EnvironmentRenderer::EnvironmentRenderer(Renderer& renderer) : m_renderer(renderer) {
    m_skyLayout = makeLayout(renderer, sizeof(glm::mat4));
    m_waterLayout = makeLayout(renderer, sizeof(WaterPush));
    createPipelines();

    // Jeden poziom clipmapy: siatka (kGrid+1)^2 o calkowitych wspolrzednych -kGrid/2..kGrid/2 (rysowana instancjami).
    std::vector<glm::vec2> vertices;
    vertices.reserve((kGrid + 1) * (kGrid + 1));
    for (int z = 0; z <= kGrid; ++z)
        for (int x = 0; x <= kGrid; ++x)
            vertices.emplace_back(static_cast<float>(x - kGrid / 2), static_cast<float>(z - kGrid / 2));
    std::vector<std::uint32_t> indices;
    indices.reserve(kGrid * kGrid * 6);
    for (int z = 0; z < kGrid; ++z)
        for (int x = 0; x < kGrid; ++x) {
            const auto i = static_cast<std::uint32_t>(z * (kGrid + 1) + x);
            const std::uint32_t row = kGrid + 1;
            indices.insert(indices.end(), {i, i + row, i + 1, i + 1, i + row, i + row + 1});
        }
    m_gridVertices = renderer.createBuffer(vertices.data(), vertices.size() * sizeof(glm::vec2),
                                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    m_gridIndices = renderer.createBuffer(indices.data(), indices.size() * sizeof(std::uint32_t),
                                          VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    m_gridIndexCount = static_cast<std::uint32_t>(indices.size());
}

EnvironmentRenderer::~EnvironmentRenderer() {
    m_renderer.waitIdle();
    destroyPipelines();
    m_renderer.destroyBuffer(m_gridVertices);
    m_renderer.destroyBuffer(m_gridIndices);
    VkDevice dev = m_renderer.device();
    vkDestroyPipelineLayout(dev, m_skyLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_waterLayout, nullptr);
}

void EnvironmentRenderer::createPipelines() {
    VkDevice dev = m_renderer.device();
    m_samples = m_renderer.sampleCount();

    vk::GraphicsPipelineDesc sky;
    sky.vertexSpirv = kSpv_sky_vert;
    sky.fragmentSpirv = kSpv_sky_frag;
    sky.layout = m_skyLayout;
    sky.colorFormat = m_renderer.sceneColorFormat();
    sky.depthFormat = m_renderer.depthFormat();
    sky.samples = m_samples;
    sky.cullMode = VK_CULL_MODE_NONE;
    sky.depthWrite = false; // glebokosc 0 przechodzi tylko tam, gdzie nic nie narysowano
    m_sky = vk::createGraphicsPipeline(dev, sky);

    vk::GraphicsPipelineDesc water;
    water.vertexSpirv = kSpv_water_vert;
    water.fragmentSpirv = kSpv_water_frag;
    water.layout = m_waterLayout;
    water.bindings = kWaterBindings;
    water.attributes = kWaterAttributes;
    water.colorFormat = m_renderer.sceneColorFormat();
    water.depthFormat = m_renderer.depthFormat();
    water.samples = m_samples;
    water.cullMode = VK_CULL_MODE_NONE; // widoczna tez spod wody
    water.alphaBlend = true;
    water.depthWrite = true; // grzbiety fal moga sie zawinac - glebia wybiera blizszy plat
    m_water = vk::createGraphicsPipeline(dev, water);
}

void EnvironmentRenderer::destroyPipelines() {
    VkDevice dev = m_renderer.device();
    for (VkPipeline* p : {&m_sky, &m_water}) {
        if (!*p) continue;
        VkPipeline old = *p;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
        *p = VK_NULL_HANDLE;
    }
}

void EnvironmentRenderer::ensurePipelines() {
    if (m_samples == m_renderer.sampleCount()) return;
    destroyPipelines();
    createPipelines();
}

void EnvironmentRenderer::renderSky(VkCommandBuffer cmd, const glm::mat4& invViewProj) {
    ensurePipelines();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_sky);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_skyLayout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, m_skyLayout, kStages, 0, sizeof(glm::mat4), &invViewProj);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void EnvironmentRenderer::renderWater(VkCommandBuffer cmd, const world::WorldPos& camera,
                                      const world::WorldPos& floatingOrigin, double radius, const glm::vec3& color,
                                      float opacity, float waves) {
    ensurePipelines();
    const auto wrap = [](double v) {
        const double m = std::fmod(v, kWavePeriod);
        return static_cast<float>(m < 0.0 ? m + kWavePeriod : m);
    };
    // Tyle poziomow, zeby najwiekszy (polowa = kGrid/2 * oczko) objal zasieg.
    const int levels = waterLevelCount(radius);
    const WaterPush push{glm::vec4(wrap(camera.x), wrap(camera.z), kCell0, static_cast<float>(levels)),
                         glm::vec4(static_cast<float>(-floatingOrigin.y), waves, kWindAngle, static_cast<float>(radius)),
                         glm::vec4(color, opacity)};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_water);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_waterLayout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, m_waterLayout, kStages, 0, sizeof(push), &push);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &m_gridVertices.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, m_gridIndices.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, m_gridIndexCount, static_cast<std::uint32_t>(levels), 0, 0, 0);
}

int EnvironmentRenderer::waterLevelCount(double radius) {
    int levels = 1;
    double half = kGrid / 2 * static_cast<double>(kCell0);
    while (half < radius && levels < kMaxLevels) {
        half *= 2.0;
        ++levels;
    }
    return levels;
}

} // namespace kaput
