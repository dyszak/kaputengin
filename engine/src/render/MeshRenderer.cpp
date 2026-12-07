#include "kaput/render/MeshRenderer.h"

#include "kaput/core/Log.h"
#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <functional>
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
static_assert(sizeof(MeshPush) <= 128, "push constants: budzet 128 B (docs/SHADERS.md)");

constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
const glm::vec4 kSelectionColor{0.10f, 0.65f, 1.0f, 2.0f}; // a > 1.5 = bez oswietlenia
constexpr std::uint32_t kMaxMaterials = 256;

const std::array<VkVertexInputBindingDescription, 1> kBindings{{
    {0, sizeof(geometry::Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
}};
const std::array<VkVertexInputAttributeDescription, 2> kAttributes{{
    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(geometry::Vertex, position))},
    {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(geometry::Vertex, normal))},
}};

} // namespace

MeshRenderer::MeshRenderer(Renderer& renderer, JobSystem& jobs) : m_renderer(renderer), m_jobs(jobs) {
    VkDevice dev = renderer.device();

    for (std::size_t i = 0; i < m_meshes.size(); ++i) {
        const geometry::MeshData data = geometry::makePrimitive(static_cast<geometry::PrimitiveShape>(i));
        m_meshes[i].vertices = renderer.createBuffer(
            data.vertices.data(), data.vertices.size() * sizeof(geometry::Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        m_meshes[i].indices = renderer.createBuffer(data.indices.data(), data.indices.size() * sizeof(std::uint32_t),
                                                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        m_meshes[i].indexCount = static_cast<std::uint32_t>(data.indices.size());
    }

    // set 1: parametry materialu (zarezerwowany dla materialow - docs/SHADERS.md)
    const VkDescriptorSetLayoutBinding materialBinding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, kPushStages, nullptr};
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = 1,
                                                  .pBindings = &materialBinding};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &m_materialSetLayout));
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kMaxMaterials * Renderer::kFramesInFlight};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
                                              .maxSets = kMaxMaterials * Renderer::kFramesInFlight,
                                              .poolSizeCount = 1,
                                              .pPoolSizes = &poolSize};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_materialPool));

    const std::array<VkDescriptorSetLayout, 2> setLayouts{renderer.frameSetLayout(), m_materialSetLayout};
    const VkPushConstantRange pushRange{kPushStages, 0, sizeof(MeshPush)};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
        .pSetLayouts = setLayouts.data(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pushRange,
    };
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));

    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_mesh_vert;
    desc.fragmentSpirv = kSpv_mesh_frag;
    desc.layout = m_layout;
    desc.bindings = kBindings;
    desc.attributes = kAttributes;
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
    for (auto& [id, m] : m_materials) releaseMaterial(m);
    m_materials.clear();
    for (auto& m : m_meshes) {
        m_renderer.destroyBuffer(m.vertices);
        m_renderer.destroyBuffer(m.indices);
    }
    m_renderer.waitIdle(); // zasoby materialow niszczone sa z opoznieniem - wypuszczamy je teraz
    VkDevice dev = m_renderer.device();
    if (m_outlinePipeline) vkDestroyPipeline(dev, m_outlinePipeline, nullptr);
    vkDestroyPipeline(dev, m_pipeline, nullptr);
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
    vkDestroyDescriptorPool(dev, m_materialPool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_materialSetLayout, nullptr);
}

// ------------------------------------------------------------------ materialy

void MeshRenderer::releaseMaterial(GpuMaterial& m) {
    VkDevice dev = m_renderer.device();
    if (m.pipeline) {
        VkPipeline p = m.pipeline;
        m_renderer.deferDestroy([dev, p] { vkDestroyPipeline(dev, p, nullptr); });
        m.pipeline = VK_NULL_HANDLE;
    }
    for (std::size_t i = 0; i < m.ubo.size(); ++i) {
        m_renderer.destroyBuffer(m.ubo[i]);
        if (m.sets[i]) {
            VkDescriptorSet set = m.sets[i];
            VkDescriptorPool pool = m_materialPool;
            m_renderer.deferDestroy([dev, pool, set] { vkFreeDescriptorSets(dev, pool, 1, &set); });
            m.sets[i] = VK_NULL_HANDLE;
        }
    }
    m.uboSize = 0;
}

void MeshRenderer::ensureUniforms(GpuMaterial& m) {
    const std::uint32_t size = m.info.uniformSize;
    if (size == 0 || size <= m.uboSize) return;
    VkDevice dev = m_renderer.device();
    for (std::size_t i = 0; i < m.ubo.size(); ++i) {
        m_renderer.destroyBuffer(m.ubo[i]);
        m.ubo[i] = m_renderer.createMappedBuffer(size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &m.uboMapped[i]);
        if (!m.sets[i]) {
            const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                                    .descriptorPool = m_materialPool,
                                                    .descriptorSetCount = 1,
                                                    .pSetLayouts = &m_materialSetLayout};
            if (vkAllocateDescriptorSets(dev, &alloc, &m.sets[i]) != VK_SUCCESS) {
                log::error("[Shader] {}: za duzo materialow (limit {})", m.name, kMaxMaterials);
                m.sets[i] = VK_NULL_HANDLE;
                continue;
            }
        } else {
            // Zestaw moze byc jeszcze uzywany przez GPU w poprzedniej klatce - czekamy, zanim go nadpiszemy.
            m_renderer.waitIdle();
        }
        const VkDescriptorBufferInfo bufferInfo{m.ubo[i].buffer, 0, size};
        const VkWriteDescriptorSet write{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                         .dstSet = m.sets[i],
                                         .dstBinding = 0,
                                         .descriptorCount = 1,
                                         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                         .pBufferInfo = &bufferInfo};
        vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    }
    m.uboSize = size;
}

void MeshRenderer::buildPipeline(GpuMaterial& m) {
    if (m.vertexSpirv.empty() || m.fragmentSpirv.empty()) return;
    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = m.vertexSpirv;
    desc.fragmentSpirv = m.fragmentSpirv;
    desc.layout = m_layout;
    desc.bindings = kBindings;
    desc.attributes = kAttributes;
    desc.colorFormat = m_renderer.colorFormat();
    desc.depthFormat = m_renderer.depthFormat();
    desc.cullMode = m.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    desc.alphaBlend = m.transparent;
    desc.depthWrite = !m.transparent;
    VkPipeline pipeline = vk::createGraphicsPipeline(m_renderer.device(), desc);
    if (m.pipeline) {
        VkDevice dev = m_renderer.device();
        VkPipeline old = m.pipeline;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
    }
    m.pipeline = pipeline;
}

void MeshRenderer::updateMaterials(scene::Scene& scene) {
    for (auto& [id, m] : m_materials) m.seen = false;

    for (auto [handle, material] : scene.registry().view<scene::MaterialComponent>().each()) {
        const scene::Entity e(handle, &scene);
        GpuMaterial& m = m_materials[e.id().value()];
        m.seen = true;
        m.name = e.name();
        const std::size_t hash = std::hash<std::string>{}(material.source) | 1u; // 0 = "brak"

        // Wynik kompilacji z tla -> pipeline (wywolania Vulkan tylko w watku glownym).
        if (m.job && m.job->done.load(std::memory_order_acquire)) {
            std::shared_ptr<CompileJob> job = std::move(m.job);
            if (job->result.ok()) {
                m.info = std::move(job->result.info);
                m.vertexSpirv = std::move(job->result.vertex);
                m.fragmentSpirv = std::move(job->result.fragment);
                m.transparent = material.transparent;
                m.doubleSided = material.doubleSided;
                buildPipeline(m);
                ensureUniforms(m);
                if (m.failedHash) log::info("[Shader] {}: skompilowano", m.name);
                m.compiledHash = job->hash;
                m.failedHash = 0;
            } else {
                m.failedHash = job->hash;
                for (const shader::CompileMessage& msg : job->result.errors) {
                    if (msg.line > 0) log::error("[Shader] {}:{}: {}", m.name, msg.line, msg.message);
                    else log::error("[Shader] {}: {}", m.name, msg.message);
                }
            }
        }
        // Nowe albo zmienione zrodlo -> kompilacja w tle (jedna naraz na material).
        if (!m.job && hash != m.compiledHash && hash != m.failedHash) {
            auto job = std::make_shared<CompileJob>();
            job->source = material.source;
            job->hash = hash;
            m.job = job;
            m_jobs.submit([job] {
                job->result = shader::compileSurfaceShader(job->source);
                job->done.store(true, std::memory_order_release);
            });
        }
        // Zmiana stanu renderowania nie wymaga kompilacji - tylko nowego pipeline'u.
        if (m.pipeline && (m.transparent != material.transparent || m.doubleSided != material.doubleSided)) {
            m.transparent = material.transparent;
            m.doubleSided = material.doubleSided;
            buildPipeline(m);
        }
        // Parametry co klatke (zmiany z Lua i Wlasciwosci dzialaja od razu).
        if (m.pipeline && m.uboSize > 0) {
            const std::uint32_t frame = m_renderer.frameIndex();
            if (m.uboMapped[frame]) {
                const std::vector<std::byte> data = shader::packParams(m.info, material.params);
                std::memcpy(m.uboMapped[frame], data.data(), data.size());
                m_renderer.flushMappedBuffer(m.ubo[frame]);
            }
        }
        if (m.pipeline) ++m_stats.materials;
        if (m.job) ++m_stats.compilingMaterials;
    }

    // Usuniete materialy
    for (auto it = m_materials.begin(); it != m_materials.end();) {
        if (it->second.seen) {
            ++it;
            continue;
        }
        releaseMaterial(it->second);
        it = m_materials.erase(it);
    }
}

// ------------------------------------------------------------------ rysowanie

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
    updateMaterials(scene);

    VkCommandBuffer cmd = frame.cmd;
    const bool wire = wireframe && m_outlinePipeline;
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);

    // Przesuniecie do przestrzeni renderowania: liczone w double, potem float.
    const glm::dmat4 toRender = glm::translate(glm::dmat4(1.0), -floatingOrigin);
    glm::mat4 selectedModel{1.0f};
    const GpuMesh* selectedMesh = nullptr;
    const std::uint32_t frameIndex = m_renderer.frameIndex();

    m_draws.clear();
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
        GpuMaterial* material = nullptr;
        if (part.material.valid() && !wire) {
            const auto it = m_materials.find(part.material.value());
            if (it != m_materials.end() && it->second.pipeline &&
                (it->second.info.uniformSize == 0 || it->second.sets[frameIndex]))
                material = &it->second;
        }
        const float distance = glm::length(glm::vec3(model[3])); // kamera ~ w poczatku przestrzeni renderowania
        m_draws.push_back({&mesh, model, glm::vec4(part.color, 1.0f), material, distance});
        ++m_stats.drawnParts;

        if (handle == selected) {
            selectedModel = model;
            selectedMesh = &mesh;
        }
    }

    // Kolejnosc: domyslne i nieprzezroczyste materialy (grupowane po pipeline), potem przezroczyste
    // od najdalszych.
    auto transparent = [](const DrawItem& d) { return d.material && d.material->transparent; };
    std::sort(m_draws.begin(), m_draws.end(), [&](const DrawItem& a, const DrawItem& b) {
        const bool ta = transparent(a), tb = transparent(b);
        if (ta != tb) return tb;
        if (ta) return a.distance > b.distance;
        return std::less<const GpuMaterial*>{}(a.material, b.material);
    });

    VkPipeline bound = VK_NULL_HANDLE;
    for (const DrawItem& d : m_draws) {
        VkPipeline pipeline = wire ? m_outlinePipeline : d.material ? d.material->pipeline : m_pipeline;
        if (pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound = pipeline;
        }
        if (d.material && d.material->info.uniformSize > 0) {
            const VkDescriptorSet materialSet = d.material->sets[frameIndex];
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 1, 1, &materialSet, 0, nullptr);
        }
        draw(cmd, *d.mesh, d.model, d.color);
    }

    // Obrys zaznaczenia: siatka w kolorze akcentu, lekko powiekszona.
    if (selectedMesh && m_outlinePipeline) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_outlinePipeline);
        draw(cmd, *selectedMesh, selectedModel * glm::scale(glm::mat4(1.0f), glm::vec3(1.002f)), kSelectionColor);
    }
}

} // namespace kaput
