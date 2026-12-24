#include "kaput/render/MeshRenderer.h"

#include "kaput/core/Log.h"
#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <unordered_set>

#include "shaders/cluster_resolve.vert.h"
#include "shaders/mesh.frag.h"
#include "shaders/mesh.vert.h"
#include "shaders/shadow_mesh.vert.h"
#include "shaders/shadow_page_mesh.comp.h"
#include "shaders/shadow_page_mesh.vert.h"
#include "shaders/velocity.frag.h"
#include "shaders/velocity_mesh.vert.h"

namespace kaput {
namespace {

struct MeshPush {
    glm::mat4 model;
    glm::vec4 color;
};
static_assert(sizeof(MeshPush) <= 128, "push constants: budzet 128 B (docs/SHADERS.md)");

struct VelocityPush {
    glm::mat4 model;
    glm::mat4 prevModel;
};
static_assert(sizeof(VelocityPush) <= 128, "push constants: budzet 128 B (docs/SHADERS.md)");

constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
const glm::vec4 kSelectionColor{0.10f, 0.65f, 1.0f, 2.0f}; // a > 1.5 = bez oswietlenia
constexpr std::uint32_t kMaxMaterials = 256;
constexpr VkDeviceSize kMinParamBuffer = 64 * 1024;
constexpr double kSuspectSeconds = 15.0; // shader zbudowany tyle sekund przed TDR jest podejrzany

const std::array<VkVertexInputBindingDescription, 1> kBindings{{
    {0, sizeof(geometry::Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
}};
const std::array<VkVertexInputAttributeDescription, 3> kAttributes{{
    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(geometry::Vertex, position))},
    {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<std::uint32_t>(offsetof(geometry::Vertex, normal))},
    {2, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(geometry::Vertex, uv))},
}};

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Zrodla shaderow wylaczone po utracie GPU - wspolne dla wszystkich rendererow (przezywa odtworzenie).
std::unordered_set<std::size_t>& blockedSources() {
    static std::unordered_set<std::size_t> blocked;
    return blocked;
}

std::size_t sourceHash(const std::string& source) { return std::hash<std::string>{}(source) | 1u; } // 0 = "brak"

// Macierz swiata Partu -> instancja klastrowa (przesuniecie, obrot, skala w osiach). Bez odbicia lustrzanego
// i scinania (wtedy false - Part rysowany klasycznie).
bool decompose(const glm::dmat4& world, ClusterInstance& out) {
    glm::dvec3 axes[3] = {glm::dvec3(world[0]), glm::dvec3(world[1]), glm::dvec3(world[2])};
    glm::dvec3 scale(glm::length(axes[0]), glm::length(axes[1]), glm::length(axes[2]));
    if (scale.x < 1e-6 || scale.y < 1e-6 || scale.z < 1e-6) return false;
    for (int i = 0; i < 3; ++i) axes[i] /= scale[i];
    if (glm::dot(glm::cross(axes[0], axes[1]), axes[2]) < 0.999) return false; // odbicie albo scinanie
    if (std::abs(glm::dot(axes[0], axes[1])) > 1e-3 || std::abs(glm::dot(axes[0], axes[2])) > 1e-3 ||
        std::abs(glm::dot(axes[1], axes[2])) > 1e-3)
        return false;
    out.position = glm::dvec3(world[3]);
    out.rotation = glm::quat_cast(glm::mat3(glm::dmat3(axes[0], axes[1], axes[2])));
    out.scale = glm::vec3(scale);
    return true;
}

// Cienie w stronach (1.12): shadow_page_mesh.comp (Push, Caster), shadow_page_mesh.vert (Push).
constexpr VkShaderStageFlags kPageStages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT;
struct PageCasterGpu {
    glm::vec4 sphere;
    glm::uvec4 info;
};
struct PageCullPush {
    std::uint32_t casters[2], draws[2], list[2];
    std::uint32_t stride, pad;
};
struct PageDrawPush {
    glm::mat4 model;
    std::uint32_t list[2], pad[2];
};
static_assert(sizeof(PageCullPush) <= sizeof(PageDrawPush) && sizeof(PageDrawPush) == 80);

void splitAddress(VkDeviceAddress a, std::uint32_t (&out)[2]) {
    out[0] = static_cast<std::uint32_t>(a & 0xffffffffu);
    out[1] = static_cast<std::uint32_t>(a >> 32);
}

void pageBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                 VkAccessFlags2 dstAccess) {
    const VkMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                             .srcStageMask = srcStage,
                             .srcAccessMask = srcAccess,
                             .dstStageMask = dstStage,
                             .dstAccessMask = dstAccess};
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace

MeshRenderer::MeshRenderer(Renderer& renderer, JobSystem& jobs, TextureCache& textures)
    : m_renderer(renderer), m_jobs(jobs), m_textures(&textures) {
    VkDevice dev = renderer.device();

    for (std::size_t i = 0; i < m_meshes.size(); ++i) {
        const geometry::MeshData data = geometry::makePrimitive(static_cast<geometry::PrimitiveShape>(i));
        m_meshes[i].vertices = renderer.createBuffer(
            data.vertices.data(), data.vertices.size() * sizeof(geometry::Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        m_meshes[i].indices = renderer.createBuffer(data.indices.data(), data.indices.size() * sizeof(std::uint32_t),
                                                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        m_meshes[i].indexCount = static_cast<std::uint32_t>(data.indices.size());
    }

    // set 1 (materialy - docs/SHADERS.md): 0 = parametry (UBO dynamiczny), 1..8 = tekstury
    std::array<VkDescriptorSetLayoutBinding, 1 + shader::kMaxTextures> bindings{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, kPushStages, nullptr};
    for (std::uint32_t i = 1; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, kPushStages, nullptr};
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = static_cast<std::uint32_t>(bindings.size()),
                                                  .pBindings = bindings.data()};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &m_materialSetLayout));
    constexpr std::uint32_t kSets = kMaxMaterials * Renderer::kFramesInFlight;
    const std::array<VkDescriptorPoolSize, 2> poolSizes{{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSets},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets * shader::kMaxTextures},
    }};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
                                              .maxSets = kSets,
                                              .poolSizeCount = static_cast<std::uint32_t>(poolSizes.size()),
                                              .pPoolSizes = poolSizes.data()};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_materialPool));

    const std::array<VkDescriptorSetLayout, 2> setLayouts{renderer.frameSetLayout(), m_materialSetLayout};
    // Ten sam uklad dla przebiegow materialow w klastrach (push constants ClusterRenderer: ResolvePush).
    const VkPushConstantRange pushRange{
        kPushStages, 0,
        static_cast<std::uint32_t>(std::max({sizeof(MeshPush), sizeof(VelocityPush),
                                             std::size_t{ClusterRenderer::kResolvePushSize}}))};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
        .pSetLayouts = setLayouts.data(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pushRange,
    };
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_layout));
    const VkDescriptorSetLayout frameLayout = renderer.frameSetLayout();
    const VkPushConstantRange pageRange{kPageStages, 0, sizeof(PageDrawPush)};
    const VkPipelineLayoutCreateInfo pageLayoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                    .setLayoutCount = 1,
                                                    .pSetLayouts = &frameLayout,
                                                    .pushConstantRangeCount = 1,
                                                    .pPushConstantRanges = &pageRange};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(dev, &pageLayoutInfo, nullptr, &m_pageLayout));
    const VkShaderModule pageModule = vk::createShaderModule(dev, kSpv_shadow_page_mesh_comp);
    const VkComputePipelineCreateInfo pageInfo{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = pageModule,
                  .pName = "main"},
        .layout = m_pageLayout,
    };
    KAPUT_VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pageInfo, nullptr, &m_pageCull));
    vkDestroyShaderModule(dev, pageModule, nullptr);
    createPipelines();
}

void MeshRenderer::createPipelines() {
    VkDevice dev = m_renderer.device();
    m_samples = m_renderer.sampleCount();
    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_mesh_vert;
    desc.fragmentSpirv = kSpv_mesh_frag;
    desc.layout = m_layout;
    desc.bindings = kBindings;
    desc.attributes = kAttributes;
    desc.colorFormat = m_renderer.sceneColorFormat();
    desc.depthFormat = m_renderer.depthFormat();
    desc.samples = m_samples;
    m_pipeline = vk::createGraphicsPipeline(dev, desc);

    if (m_renderer.context().wireframeSupported()) {
        desc.polygonMode = VK_POLYGON_MODE_LINE;
        desc.cullMode = VK_CULL_MODE_NONE;
        desc.depthWrite = false;
        m_outlinePipeline = vk::createGraphicsPipeline(dev, desc);
    }

    vk::GraphicsPipelineDesc shadow;
    shadow.vertexSpirv = kSpv_shadow_mesh_vert;
    shadow.layout = m_layout;
    shadow.bindings = kBindings;
    shadow.attributes = std::span(kAttributes).first(1);
    shadow.depthFormat = m_renderer.shadowFormat();
    shadow.cullMode = VK_CULL_MODE_NONE; // takze Plyty i otwarte ksztalty
    shadow.depthBiasConstant = -1.0f;    // reverse-Z: odsuwamy od slonca
    shadow.depthBiasSlope = -2.0f;
    shadow.depthClamp = m_renderer.context().depthClampSupported();
    m_shadowPipeline = vk::createGraphicsPipeline(dev, shadow);
    if (m_renderer.context().clipDistance()) {
        shadow.vertexSpirv = kSpv_shadow_page_mesh_vert;
        shadow.layout = m_pageLayout;
        m_pagePipeline = vk::createGraphicsPipeline(dev, shadow);
    }

    vk::GraphicsPipelineDesc velocity;
    velocity.vertexSpirv = kSpv_velocity_mesh_vert;
    velocity.fragmentSpirv = kSpv_velocity_frag;
    velocity.layout = m_layout;
    velocity.bindings = kBindings;
    velocity.attributes = std::span(kAttributes).first(1);
    velocity.colorFormat = ScreenEffects::kVelocityFormat;
    velocity.cullMode = VK_CULL_MODE_NONE; // widocznosc rozstrzyga porownanie z glebia sceny
    velocity.depthTest = false;
    velocity.depthWrite = false;
    m_velocityPipeline = vk::createGraphicsPipeline(dev, velocity);

    for (auto& [id, m] : m_materials)
        if (m.pipeline) buildPipeline(m); // stary pipeline zwalniany z opoznieniem
}

void MeshRenderer::destroyPipelines() {
    VkDevice dev = m_renderer.device();
    for (VkPipeline* p : {&m_pipeline, &m_outlinePipeline, &m_shadowPipeline, &m_pagePipeline, &m_velocityPipeline}) {
        if (!*p) continue;
        VkPipeline old = *p;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
        *p = VK_NULL_HANDLE;
    }
}

MeshRenderer::~MeshRenderer() {
    m_renderer.waitIdle();
    // Descriptor sety znikna razem z pula (nizej) - nie zwalniamy ich osobno (odroczone zwolnienie po
    // zniszczeniu puli = blad).
    for (auto& [id, m] : m_materials) {
        m.sets = {};
        releaseMaterial(m);
    }
    m_materials.clear();
    for (auto& m : m_meshes) {
        m_renderer.destroyBuffer(m.vertices);
        m_renderer.destroyBuffer(m.indices);
    }
    for (GpuBuffer& b : m_params) m_renderer.destroyBuffer(b);
    for (GpuBuffer& b : m_partParams) m_renderer.destroyBuffer(b);
    destroyPipelines();
    VkDevice dev = m_renderer.device();
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
    vkDestroyPipeline(dev, m_pageCull, nullptr);
    vkDestroyPipelineLayout(dev, m_pageLayout, nullptr);
    for (GpuBuffer& b : m_pageCasterBuffer) m_renderer.destroyBuffer(b);
    m_renderer.destroyBuffer(m_pageCommands);
    m_renderer.destroyBuffer(m_pageList);
    vkDestroyDescriptorPool(dev, m_materialPool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_materialSetLayout, nullptr);
}

// ------------------------------------------------------------------ materialy

void MeshRenderer::releaseMaterial(GpuMaterial& m) {
    VkDevice dev = m_renderer.device();
    for (VkPipeline* pipeline : {&m.pipeline, &m.clusterPipeline}) {
        if (!*pipeline) continue;
        VkPipeline p = *pipeline;
        m_renderer.deferDestroy([dev, p] { vkDestroyPipeline(dev, p, nullptr); });
        *pipeline = VK_NULL_HANDLE;
    }
    if (m.clusterSlot) m_clusterSlots[m.clusterSlot] = false;
    m.clusterSlot = 0;
    for (VkDescriptorSet& set : m.sets) {
        if (!set) continue;
        VkDescriptorSet s = set;
        VkDescriptorPool pool = m_materialPool;
        m_renderer.deferDestroy([dev, pool, s] { vkFreeDescriptorSets(dev, pool, 1, &s); });
        set = VK_NULL_HANDLE;
    }
}

bool MeshRenderer::ensureSets(GpuMaterial& m) {
    for (VkDescriptorSet& set : m.sets) {
        if (set) continue;
        const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                                .descriptorPool = m_materialPool,
                                                .descriptorSetCount = 1,
                                                .pSetLayouts = &m_materialSetLayout};
        if (vkAllocateDescriptorSets(m_renderer.device(), &alloc, &set) != VK_SUCCESS) {
            log::error("[Shader] {}: za duzo materialow (limit {})", m.name, kMaxMaterials);
            set = VK_NULL_HANDLE;
            return false;
        }
    }
    return true;
}

void MeshRenderer::buildPipeline(GpuMaterial& m) {
    if (m.vertexSpirv.empty() || m.fragmentSpirv.empty()) return;
    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = m.vertexSpirv;
    desc.fragmentSpirv = m.fragmentSpirv;
    desc.layout = m_layout;
    desc.bindings = kBindings;
    desc.attributes = kAttributes;
    desc.colorFormat = m_renderer.sceneColorFormat();
    desc.depthFormat = m_renderer.depthFormat();
    desc.samples = m_renderer.sampleCount();
    desc.cullMode = m.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    desc.alphaBlend = m.transparent;
    desc.depthWrite = !m.transparent;
    VkPipeline pipeline = vk::createGraphicsPipeline(m_renderer.device(), desc);
    VkDevice dev = m_renderer.device();
    if (m.pipeline) {
        VkPipeline old = m.pipeline;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
    }
    m.pipeline = pipeline;

    // Przebieg materialu z bufora widocznosci: kafle (cluster_resolve.vert) + wariant klastrowy fragmentu,
    // glebia z bufora (gl_FragDepth) - stan jak ClusterRenderer::m_resolvePipeline.
    if (m.clusterPipeline) {
        VkPipeline old = m.clusterPipeline;
        m_renderer.deferDestroy([dev, old] { vkDestroyPipeline(dev, old, nullptr); });
        m.clusterPipeline = VK_NULL_HANDLE;
    }
    if (m.clusterSpirv.empty() || m.transparent || !m_clusters || !m_renderer.context().int64Atomics()) return;
    if (!m.clusterSlot) {
        for (std::uint32_t i = 1; i < m_clusterSlots.size(); ++i)
            if (!m_clusterSlots[i]) {
                m_clusterSlots[i] = true;
                m.clusterSlot = i;
                break;
            }
        if (!m.clusterSlot) return; // ponad 63 materialy w klastrach - reszta klasycznie
    }
    vk::GraphicsPipelineDesc cluster;
    cluster.vertexSpirv = kSpv_cluster_resolve_vert;
    cluster.fragmentSpirv = m.clusterSpirv;
    cluster.layout = m_layout;
    cluster.colorFormat = m_renderer.sceneColorFormat();
    cluster.depthFormat = m_renderer.depthFormat();
    cluster.samples = m_renderer.sampleCount();
    cluster.cullMode = VK_CULL_MODE_NONE;
    m.clusterPipeline = vk::createGraphicsPipeline(dev, cluster);
}

void MeshRenderer::updateMaterials(scene::Scene& scene) {
    for (auto& [id, m] : m_materials) {
        m.seen = false;
        m.component = nullptr;
    }
    const auto& blocked = blockedSources();

    for (auto [handle, material] : scene.registry().view<scene::MaterialComponent>().each()) {
        const scene::Entity e(handle, &scene);
        GpuMaterial& m = m_materials[e.id().value()];
        m.seen = true;
        m.name = e.name();
        m.component = &material;
        const std::size_t hash = sourceHash(material.source);
        m.sourceHash = hash;

        // Wynik kompilacji z tla -> pipeline (wywolania Vulkan tylko w watku glownym).
        if (m.job && m.job->done.load(std::memory_order_acquire)) {
            std::shared_ptr<CompileJob> job = std::move(m.job);
            if (blocked.contains(job->hash)) {
                // zablokowany w trakcie kompilacji - wynik ignorujemy
            } else if (job->result.ok()) {
                m.info = std::move(job->result.info);
                m.vertexSpirv = std::move(job->result.vertex);
                m.fragmentSpirv = std::move(job->result.fragment);
                m.clusterSpirv = std::move(job->result.clusterFragment);
                for (const shader::CompileMessage& msg : job->result.clusterErrors) // blad szablonu, nie uzytkownika
                    log::warn("[Shader] {}: wariant klastrowy: {} (Party rysowane klasycznie)", m.name, msg.message);
                m.transparent = material.transparent;
                m.doubleSided = material.doubleSided;
                if (ensureSets(m)) {
                    buildPipeline(m);
                    m.pipelineTime = nowSeconds();
                }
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
        // Zablokowany po utracie GPU: wyglad domyslny, dopoki kod sie nie zmieni.
        if (blocked.contains(hash)) {
            if (m.pipeline) releaseMaterial(m);
            m.compiledHash = 0;
            ++m_stats.blockedMaterials;
            continue;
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

std::vector<std::string> MeshRenderer::blockSuspectMaterials() {
    const double now = nowSeconds();
    std::vector<GpuMaterial*> suspects;
    for (auto& [id, m] : m_materials)
        if (m.pipeline && now - m.pipelineTime < kSuspectSeconds) suspects.push_back(&m);
    if (suspects.empty()) // nic nowego - podejrzane sa wszystkie wlasne shadery (np. parametr z Lua)
        for (auto& [id, m] : m_materials)
            if (m.pipeline) suspects.push_back(&m);
    std::vector<std::string> names;
    for (GpuMaterial* m : suspects) {
        blockedSources().insert(m->compiledHash);
        names.push_back(m->name);
    }
    return names;
}

// ------------------------------------------------------------------ parametry i tekstury

void MeshRenderer::ensureParamCapacity(std::uint32_t frame, VkDeviceSize bytes) {
    if (m_params[frame] && m_params[frame].size >= bytes) return;
    // Bufor tej klatki byl ostatnio uzyty kFramesInFlight klatek temu (fence odczekany) - mozna go wymienic.
    m_renderer.destroyBuffer(m_params[frame]);
    const VkDeviceSize size = std::max(kMinParamBuffer, bytes + bytes / 2);
    m_params[frame] = m_renderer.createMappedBuffer(size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &m_paramsMapped[frame]);
}

std::uint32_t MeshRenderer::writeParams(std::uint32_t frame, const std::vector<std::byte>& data) {
    if (data.empty()) return 0;
    const VkDeviceSize align = m_renderer.context().uniformAlignment();
    const VkDeviceSize offset = (m_paramsUsed + align - 1) / align * align;
    std::memcpy(static_cast<std::byte*>(m_paramsMapped[frame]) + offset, data.data(), data.size());
    m_paramsUsed = offset + data.size();
    return static_cast<std::uint32_t>(offset);
}

void MeshRenderer::writeDescriptors(GpuMaterial& m, std::uint32_t frame) {
    const VkDescriptorBufferInfo bufferInfo{m_params[frame].buffer, 0,
                                            std::max<VkDeviceSize>(m.info.uniformSize, 16)};
    std::array<VkDescriptorImageInfo, shader::kMaxTextures> images{};
    for (std::size_t i = 0; i < images.size(); ++i)
        images[i] = {m_renderer.sampler(), m_textures->white(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (const shader::ParamInfo& p : m.info.params) {
        if (p.type != shader::ParamType::Texture || p.binding < 1 || p.binding > shader::kMaxTextures) continue;
        std::string path = p.defaultTexture;
        if (m.component)
            if (const auto it = m.component->textures.find(p.name); it != m.component->textures.end()) path = it->second;
        images[static_cast<std::size_t>(p.binding - 1)].imageView = m_textures->view(path);
    }
    std::array<VkWriteDescriptorSet, 2> writes{{
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = m.sets[frame],
         .dstBinding = 0,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
         .pBufferInfo = &bufferInfo},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = m.sets[frame],
         .dstBinding = 1,
         .descriptorCount = static_cast<std::uint32_t>(images.size()), // kolejne bindingi 1..8
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .pImageInfo = images.data()},
    }};
    vkUpdateDescriptorSets(m_renderer.device(), static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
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

void MeshRenderer::setClusterRenderer(ClusterRenderer* clusters) {
    m_clusters = clusters;
    m_cache.clear();
    m_classic.clear();
    m_clusterBounds.clear();
    m_revisit.clear();
    m_clusterPartCount = 0;
    m_paramOwners.clear();
    m_paramFree.clear();
    for (auto& list : m_paramDirty) list.clear();
    m_paramFull.fill(true);
    m_modeKey = ~0ull; // pelne przeliczenie w nastepnym prepare
    if (!clusters) return;
    for (std::size_t i = 0; i < m_clusterMeshes.size(); ++i)
        m_clusterMeshes[i] = clusters->addMesh(
            geometry::buildClusterMesh(geometry::makePrimitive(static_cast<geometry::PrimitiveShape>(i))));
}

struct MeshRenderer::PrepareContext {
    bool clusterPath = false; // potok klastrow gotowy i wlaczony
    bool velocity = false;    // ruchome tez klastrami (wektory ruchu z bufora widocznosci)
    entt::entity selected = entt::null;
};

namespace {
// Material moze isc klastrami: gotowy wariant klastrowy, nieprzezroczysty.
template <class M>
bool clusterReady(const M& m) {
    return m.pipeline && m.clusterPipeline && m.clusterSlot && !m.transparent &&
           std::all_of(m.sets.begin(), m.sets.end(), [](VkDescriptorSet s) { return s != VK_NULL_HANDLE; });
}
} // namespace

std::uint64_t MeshRenderer::clusterModeKey(bool clusterPath) const {
    // Wszystko, od czego zalezy wybor klastry/klasyka poza samym Partem; materialy niezaleznie od kolejnosci.
    std::uint64_t key = (clusterPath ? 1u : 0u) | (m_clusterMaterialsEnabled ? 2u : 0u) | (m_wire ? 4u : 0u) |
                        (m_clusters && m_clusters->velocityCapable() ? 8u : 0u);
    for (const auto& [id, m] : m_materials) {
        const std::uint64_t state =
            clusterReady(m) ? (std::uint64_t{m.clusterSlot} << 2 | (m.info.uniformSize > 0 ? 1u : 0u) |
                               (m.info.uniformSize <= ClusterRenderer::kParamBlockSize ? 2u : 0u)) + 1
                            : 0;
        key += (id * 0x9E3779B97F4A7C15ull) ^ (state * 0xC2B2AE3D27D4EB4Full);
    }
    return key;
}

MeshRenderer::PartCache* MeshRenderer::cacheOf(entt::entity handle) {
    const auto index = static_cast<std::size_t>(entt::to_entity(handle));
    if (index >= m_cache.size() || m_cache[index].handle != handle) return nullptr;
    return &m_cache[index];
}

void MeshRenderer::setClassic(PartCache& c, bool classic) {
    if (classic == (c.classicSlot != kNoSlot)) return;
    if (classic) {
        c.classicSlot = static_cast<std::uint32_t>(m_classic.size());
        m_classic.push_back(c.handle);
        return;
    }
    const entt::entity last = m_classic.back();
    m_classic[c.classicSlot] = last;
    m_cache[static_cast<std::size_t>(entt::to_entity(last))].classicSlot = c.classicSlot;
    m_classic.pop_back();
    c.classicSlot = kNoSlot;
}

void MeshRenderer::setBounds(PartCache& c, const glm::dmat4& world, bool inClusters) {
    if (!inClusters) {
        if (c.boundsSlot == kNoSlot) return;
        const ClusterBounds last = m_clusterBounds.back();
        m_clusterBounds[c.boundsSlot] = last;
        m_cache[static_cast<std::size_t>(entt::to_entity(last.handle))].boundsSlot = c.boundsSlot;
        m_clusterBounds.pop_back();
        c.boundsSlot = kNoSlot;
        return;
    }
    // AABB jednostkowego szescianu: srodek +- polowa sumy modulow osi.
    const glm::dvec3 center(world[3]);
    const glm::dvec3 extent =
        0.5 * (glm::abs(glm::dvec3(world[0])) + glm::abs(glm::dvec3(world[1])) + glm::abs(glm::dvec3(world[2])));
    const ClusterBounds b{center - extent, center + extent, c.handle};
    if (c.boundsSlot == kNoSlot) {
        c.boundsSlot = static_cast<std::uint32_t>(m_clusterBounds.size());
        m_clusterBounds.push_back(b);
    } else {
        m_clusterBounds[c.boundsSlot] = b;
    }
}

void MeshRenderer::setParamSlot(PartCache& c, bool used) {
    if (used == (c.paramSlot != kNoSlot)) return;
    if (used) {
        if (!m_paramFree.empty()) {
            c.paramSlot = m_paramFree.back();
            m_paramFree.pop_back();
            m_paramOwners[c.paramSlot] = c.handle;
        } else {
            c.paramSlot = static_cast<std::uint32_t>(m_paramOwners.size());
            m_paramOwners.push_back(c.handle);
        }
        return;
    }
    m_paramOwners[c.paramSlot] = entt::null;
    m_paramFree.push_back(c.paramSlot);
    c.paramSlot = kNoSlot;
}

void MeshRenderer::writePartParams(const scene::Scene& scene, std::uint32_t frameIndex) {
    m_partParamsAddress = 0;
    m_stats.clusterParamBlocks = m_paramOwners.size() - m_paramFree.size();
    if (m_stats.clusterParamBlocks == 0) return;
    // Wartosci materialow (wspolne dla blokow) zmienione -> wszystkie bloki od nowa.
    std::uint64_t hash = 0;
    for (const auto& [id, m] : m_materials) {
        if (!m.component || !m.clusterSlot) continue;
        const std::vector<std::byte> data = shader::packParams(m.info, m.component->params);
        const std::string_view view(reinterpret_cast<const char*>(data.data()), data.size());
        hash += (id * 0x9E3779B97F4A7C15ull) ^ std::hash<std::string_view>{}(view);
    }
    if (hash != m_materialParamsHash) {
        m_materialParamsHash = hash;
        m_paramFull.fill(true);
    }
    const VkDeviceSize needed = VkDeviceSize(m_paramOwners.size()) * ClusterRenderer::kParamBlockSize;
    GpuBuffer& buffer = m_partParams[frameIndex];
    bool full = m_paramFull[frameIndex];
    if (!buffer || buffer.size < needed) {
        m_renderer.destroyBuffer(buffer);
        buffer = m_renderer.createMappedBuffer(std::max<VkDeviceSize>(needed + needed / 2, 4096),
                                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                               &m_partParamsMapped[frameIndex]);
        full = true;
    }
    auto* bytes = static_cast<std::byte*>(m_partParamsMapped[frameIndex]);
    const auto& registry = scene.registry();
    std::vector<std::uint32_t>& dirty = m_paramDirty[frameIndex];
    if (full) {
        dirty.resize(m_paramOwners.size());
        for (std::uint32_t i = 0; i < dirty.size(); ++i) dirty[i] = i;
    }
    for (const std::uint32_t slot : dirty) {
        if (slot >= m_paramOwners.size()) continue;
        const entt::entity handle = m_paramOwners[slot];
        if (handle == entt::null || !registry.valid(handle)) continue;
        const auto* part = registry.try_get<scene::PartComponent>(handle);
        if (!part) continue;
        const auto it = m_materials.find(part->material.value());
        if (it == m_materials.end() || !it->second.component) continue;
        const std::vector<std::byte> data =
            shader::packParams(it->second.info, it->second.component->params, &part->materialParams);
        std::memcpy(bytes + std::size_t{slot} * ClusterRenderer::kParamBlockSize, data.data(),
                    std::min<std::size_t>(data.size(), ClusterRenderer::kParamBlockSize));
    }
    dirty.clear();
    m_paramFull[frameIndex] = false;
    m_renderer.flushMappedBuffer(buffer);
    m_partParamsAddress = m_renderer.bufferAddress(buffer);
}

void MeshRenderer::releasePart(PartCache& c) {
    if (c.id != ClusterRenderer::kNoInstance) {
        if (m_clusters) m_clusters->destroyInstance(c.id);
        --m_clusterPartCount;
    }
    setClassic(c, false);
    setBounds(c, c.world, false);
    setParamSlot(c, false);
    c = PartCache{};
}

bool MeshRenderer::partChanged(const scene::Scene& scene, const PartCache& c) const {
    const auto& registry = scene.registry();
    if (!registry.valid(c.handle)) return true;
    const auto* part = registry.try_get<scene::PartComponent>(c.handle);
    if (!part) return true;
    const auto& t = registry.get<scene::TransformComponent>(c.handle);
    return t.position != c.position || t.rotation != c.rotation || t.scale != c.scale ||
           registry.get<scene::HierarchyComponent>(c.handle).parent != c.parent || part->shape != c.shape ||
           part->color != c.color || part->drawDistance != c.drawDistance || part->material != c.materialId ||
           part->materialParams.empty() == c.overrides;
}

void MeshRenderer::processPart(scene::Scene& scene, entt::entity handle, const PrepareContext& ctx) {
    const auto& registry = scene.registry();
    const auto index = static_cast<std::size_t>(entt::to_entity(handle));
    if (index >= m_cache.size()) m_cache.resize(index + 1);
    PartCache& c = m_cache[index];
    const auto* part = registry.valid(handle) ? registry.try_get<scene::PartComponent>(handle) : nullptr;
    if (!part) { // usuniety Part (albo encja bez Partu)
        if (c.handle == handle) releasePart(c);
        return;
    }
    if (c.handle != handle) { // inna wersja encji na tym miejscu = nowy obiekt
        if (c.handle != entt::null) releasePart(c);
        c.handle = handle;
    }
    if (c.stamp == m_stamp) return;
    c.stamp = m_stamp;
    ++m_stats.updatedParts;

    const auto& transform = registry.get<scene::TransformComponent>(handle);
    c.parent = registry.get<scene::HierarchyComponent>(handle).parent;
    const glm::dmat4 world = c.parent == entt::null ? transform.localMatrix() : scene.worldMatrix({handle, &scene});
    const bool moved = c.hasWorld && c.world != world;
    c.prevWorld = moved ? c.world : world;
    c.world = world;
    c.hasWorld = true;
    if (moved) c.movedStamp = m_stamp;
    c.position = transform.position;
    c.rotation = transform.rotation;
    c.scale = transform.scale;
    c.shape = part->shape;
    c.color = part->color;
    c.drawDistance = part->drawDistance;
    c.materialId = part->material;
    c.overrides = !part->materialParams.empty();

    // Wirtualna geometria: odrzucanie (kadr, odleglosc, Hi-Z, cienie) robi GPU. Ruchome tylko z wektorami ruchu
    // z bufora widocznosci; z materialem (1.8b): gotowy wariant klastrowy, bez wartosci parametrow per Part.
    // Wlasne wartosci parametrow (1.8d): blok parametrow instancji, gdy blok materialu sie miesci.
    std::uint32_t clusterMaterial = 0;
    bool ownParams = false;
    bool eligible = ctx.clusterPath && (!moved || ctx.velocity);
    if (eligible && part->material.valid()) {
        eligible = false;
        if (m_clusterMaterialsEnabled) {
            const auto it = m_materials.find(part->material.value());
            const std::uint32_t size = it != m_materials.end() ? it->second.info.uniformSize : 0;
            if (it != m_materials.end() && clusterReady(it->second) &&
                (part->materialParams.empty() || size <= ClusterRenderer::kParamBlockSize)) {
                eligible = true;
                clusterMaterial = it->second.clusterSlot;
                ownParams = !part->materialParams.empty() && size > 0;
            }
        }
    }
    if (eligible) {
        ClusterInstance inst;
        // Bez rodzica - wprost z Transform (bez rozkladu macierzy); skala dodatnia (ujemna = odbicie - rozklad odrzuca).
        const bool direct = c.parent == entt::null && transform.scale.x > 1e-6 && transform.scale.y > 1e-6 &&
                            transform.scale.z > 1e-6;
        if (direct) {
            inst.position = transform.position;
            inst.rotation = glm::normalize(glm::quat(transform.rotation));
            inst.scale = glm::vec3(transform.scale);
        }
        if (direct || decompose(world, inst)) {
            const bool isSelected = handle == ctx.selected;
            inst.mesh = m_clusterMeshes[static_cast<std::size_t>(part->shape)];
            inst.params = part->color;
            inst.drawDistance = isSelected ? 0.0f : part->drawDistance;
            inst.smallObjectCulling = !isSelected;
            inst.material = clusterMaterial;
            setParamSlot(c, ownParams);
            inst.paramBlock = ownParams ? c.paramSlot + 1 : 0;
            if (ownParams) // wartosci mogly sie zmienic - blok do przepisania w obu buforach klatek
                for (auto& list : m_paramDirty) list.push_back(c.paramSlot);
            if (moved && c.id != ClusterRenderer::kNoInstance) { // poprzednia = wyslana w poprzedniej klatce
                inst.moving = true;
                inst.prevPosition = c.instPosition;
                inst.prevRotation = c.instRotation;
                inst.prevScale = c.instScale;
            }
            if (c.id == ClusterRenderer::kNoInstance) {
                c.id = m_clusters->createInstance(inst);
                if (c.id != ClusterRenderer::kNoInstance) ++m_clusterPartCount;
            } else {
                m_clusters->updateInstance(c.id, inst);
            }
            if (c.id != ClusterRenderer::kNoInstance) {
                c.instPosition = inst.position;
                c.instRotation = inst.rotation;
                c.instScale = inst.scale;
                setClassic(c, false);
                setBounds(c, world, true);
                if (inst.moving) { // w nastepnej klatce zdjecie flagi ruchu (poprzednia = biezaca)
                    m_revisit.push_back(handle);
                    ++m_movingClusterParts;
                }
                return;
            }
        }
    }
    if (c.id != ClusterRenderer::kNoInstance) { // wraca na rysowanie klasyczne
        if (m_clusters) m_clusters->destroyInstance(c.id);
        c.id = ClusterRenderer::kNoInstance;
        --m_clusterPartCount;
    }
    setParamSlot(c, false);
    setBounds(c, world, false);
    setClassic(c, true);
}

void MeshRenderer::processTree(scene::Scene& scene, entt::entity root, const PrepareContext& ctx) {
    // Encja z dziennika zmian i jej potomkowie (zmiana rodzica przesuwa cale poddrzewo).
    const auto& registry = scene.registry();
    std::vector<entt::entity>& stack = m_stack;
    stack.assign(1, root);
    while (!stack.empty()) {
        const entt::entity handle = stack.back();
        stack.pop_back();
        const auto index = static_cast<std::size_t>(entt::to_entity(handle));
        if (index >= m_visited.size()) m_visited.resize(index + 1, 0);
        if (m_visited[index] == m_stamp) continue;
        m_visited[index] = m_stamp;
        processPart(scene, handle, ctx);
        if (!registry.valid(handle)) continue;
        if (const auto* h = registry.try_get<scene::HierarchyComponent>(handle))
            stack.insert(stack.end(), h->children.begin(), h->children.end());
    }
}

void MeshRenderer::prepare(scene::Scene& scene, const Frustum& frustum, const world::WorldPos& floatingOrigin,
                           entt::entity selected, bool wireframe, const ObjectCulling& culling) {
    const auto prepareStart = std::chrono::steady_clock::now();
    if (m_samples != m_renderer.sampleCount()) { // zmiana MSAA - nowe pipeline'y (takze materialow)
        destroyPipelines();
        createPipelines();
    }
    m_stats = {};
    updateMaterials(scene);

    m_wire = wireframe && m_outlinePipeline;
    // Przesuniecie do przestrzeni renderowania: liczone w double, potem float.
    const glm::dmat4 toRender = glm::translate(glm::dmat4(1.0), -floatingOrigin);
    m_selectedMesh = nullptr;
    const std::uint32_t frameIndex = m_renderer.frameIndex();

    m_draws.clear();
    m_casters.clear();
    m_pageDraws.clear();
    m_transparentBounds.clear();
    m_pageCamera = culling.camera;
    m_moving.clear();
    m_origin = floatingOrigin;
    ++m_stamp;
    m_movingClusterParts = 0;
    auto& registry = scene.registry();

    // 1.8c: przeliczane tylko Party z dziennika zmian sceny (i ich poddrzewa), wczesniej ruchome w klastrach,
    // zmiana zaznaczenia; wszystkie - przy nowej scenie albo zmianie stanu klastrow/materialow.
    PrepareContext ctx;
    ctx.clusterPath = m_clusters && m_clusterPartsEnabled && !m_wire && m_clusters->canDraw();
    ctx.velocity = ctx.clusterPath && m_clusters->velocityCapable();
    ctx.selected = selected;
    scene::SceneChanges changes = scene.takeChanges();
    const std::uint64_t modeKey = clusterModeKey(ctx.clusterPath);
    const bool full = changes.all || m_trackedScene != &scene || modeKey != m_modeKey;
    m_trackedScene = &scene;
    m_modeKey = modeKey;
    std::vector<entt::entity> revisit;
    revisit.swap(m_revisit);
    if (full) {
        for (const entt::entity handle : registry.view<scene::PartComponent>()) processPart(scene, handle, ctx);
        for (PartCache& c : m_cache) // usuniete Party
            if (c.handle != entt::null && c.stamp != m_stamp) releasePart(c);
    } else {
        for (const entt::entity handle : changes.entities) processTree(scene, handle, ctx);
        for (const entt::entity handle : revisit) processPart(scene, handle, ctx);
        if (selected != m_lastSelected) {
            if (m_lastSelected != entt::null) processPart(scene, m_lastSelected, ctx);
            if (selected != entt::null) processPart(scene, selected, ctx);
        }
        // Sprawdzanie kroczace: czesc pamieci Partow na klatke porownana ze scena - zapis z pominieciem
        // Scene::touch nie zostaje na ekranie na zawsze (i jest widoczny w statystykach).
        const std::size_t budget = std::min(m_cache.size(), std::max<std::size_t>(512, m_cache.size() / 64));
        for (std::size_t i = 0; i < budget; ++i) {
            if (m_verifyCursor >= m_cache.size()) m_verifyCursor = 0;
            PartCache& c = m_cache[m_verifyCursor++];
            if (c.handle == entt::null || c.stamp == m_stamp || !partChanged(scene, c)) continue;
            ++m_stats.untrackedChanges;
            processTree(scene, c.handle, ctx);
        }
    }
    m_lastSelected = selected;

    // Party klasyczne: lista co klatke (kadr, odleglosc, cienie, wektory ruchu).
    for (const entt::entity handle : m_classic) {
        const PartCache& c = m_cache[static_cast<std::size_t>(entt::to_entity(handle))];
        const auto& part = registry.get<scene::PartComponent>(handle);
        const GpuMesh& mesh = m_meshes[static_cast<std::size_t>(part.shape)];
        const glm::mat4 model(toRender * c.world);
        // AABB z 8 naroznikow jednostkowego szescianu.
        glm::vec3 mn(std::numeric_limits<float>::max()), mx(std::numeric_limits<float>::lowest());
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 corner((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f);
            const glm::vec3 q(model * glm::vec4(corner, 1.0f));
            mn = glm::min(mn, q);
            mx = glm::max(mx, q);
        }
        GpuMaterial* material = nullptr;
        if (part.material.valid() && !m_wire) {
            const auto it = m_materials.find(part.material.value());
            if (it != m_materials.end() && it->second.pipeline && it->second.sets[frameIndex])
                material = &it->second;
        }
        // Strony cieni zostaja na wiele klatek: rzucanie cienia nie zalezy od kamery (poza wlasnym zasiegiem Partu).
        if (m_pagesEnabled && !(material && material->transparent) &&
            (handle == selected || visibleAtDistance(ObjectCulling{.camera = culling.camera}, mn, mx, part.drawDistance)))
            trackPageCaster(handle, mesh, c.world, mn, mx);
        // Za daleko albo za maly na ekranie: ani w kadrze, ani w cieniach (zaznaczony zawsze widoczny).
        if (handle != selected && !visibleAtDistance(culling, mn, mx, part.drawDistance)) {
            ++m_stats.distanceCulled;
            continue;
        }
        // Cien rzucaja tez Party poza kamera; przezroczyste nie.
        if (!(material && material->transparent)) m_casters.push_back({&mesh, model, mn, mx});
        if (!frustum.intersectsAabb(mn, mx)) continue;

        const float distance = glm::length(glm::vec3(model[3])); // kamera ~ w poczatku przestrzeni renderowania
        const auto* overrides = material && !part.materialParams.empty() && material->info.uniformSize > 0
                                    ? &part.materialParams
                                    : nullptr;
        if (material && material->transparent) {
            m_transparentBounds.emplace_back(mn, 0.0f);
            m_transparentBounds.emplace_back(mx, 0.0f);
        }
        m_draws.push_back({&mesh, model, glm::vec4(part.color, 1.0f), material, overrides, distance});
        ++m_stats.drawnParts;
        // Ruch od poprzedniej klatki (poprzednie polozenie w biezacej przestrzeni renderowania).
        if (!(material && material->transparent) && c.movedStamp == m_stamp)
            m_moving.push_back({&mesh, model, glm::mat4(toRender * c.prevWorld)});
    }
    for (auto it = m_pageCasters.begin(); it != m_pageCasters.end();) { // znikly, schowane, przeszly do klastrow
        if (it->second.stamp == m_stamp) {
            ++it;
            continue;
        }
        m_shadowDirty.add(it->second.min, it->second.max);
        it = m_pageCasters.erase(it);
    }
    // Obrys zaznaczenia (klasycznie, takze dla Partow w klastrach).
    if (const PartCache* c = selected != entt::null ? cacheOf(selected) : nullptr) {
        m_selectedModel = glm::mat4(toRender * c->world);
        m_selectedMesh = &m_meshes[static_cast<std::size_t>(c->shape)];
    }
    writePartParams(scene, frameIndex);
    m_stats.parts = registry.view<scene::PartComponent>().size();
    m_stats.clusterParts = m_clusterPartCount;
    m_stats.movingClusterParts = m_movingClusterParts;

    // Parametry: blok na material + blok na kazdy Part z wlasnymi wartosciami (UBO dynamiczny klatki).
    const VkDeviceSize align = m_renderer.context().uniformAlignment();
    VkDeviceSize needed = align;
    for (const auto& [id, m] : m_materials)
        if (m.pipeline) needed += (m.info.uniformSize + align) / align * align;
    for (const DrawItem& d : m_draws)
        if (d.overrides) needed += (d.material->info.uniformSize + align) / align * align;
    ensureParamCapacity(frameIndex, needed);
    m_paramsUsed = 0;
    for (auto& [id, m] : m_materials) {
        if (!m.pipeline || !m.component || !m.sets[frameIndex]) continue;
        m.offset = writeParams(frameIndex, shader::packParams(m.info, m.component->params));
        writeDescriptors(m, frameIndex);
    }
    for (DrawItem& d : m_draws) {
        if (!d.material) continue;
        d.offset = d.overrides ? writeParams(frameIndex, shader::packParams(d.material->info,
                                                                            d.material->component->params, d.overrides))
                               : d.material->offset;
    }
    m_renderer.flushMappedBuffer(m_params[frameIndex]);
    m_stats.textures = m_textures->loadedCount();

    // Kolejnosc: domyslne i nieprzezroczyste materialy (grupowane po pipeline), potem przezroczyste
    // od najdalszych.
    auto transparent = [](const DrawItem& d) { return d.material && d.material->transparent; };
    std::sort(m_draws.begin(), m_draws.end(), [&](const DrawItem& a, const DrawItem& b) {
        const bool ta = transparent(a), tb = transparent(b);
        if (ta != tb) return tb;
        if (ta) return a.distance > b.distance;
        return std::less<const GpuMaterial*>{}(a.material, b.material);
    });
    m_firstTransparent = static_cast<std::size_t>(
        std::find_if(m_draws.begin(), m_draws.end(), transparent) - m_draws.begin());
    m_stats.prepareMs =
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - prepareStart).count();
}

void MeshRenderer::drawRange(VkCommandBuffer cmd, std::size_t begin, std::size_t end) {
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
    const std::uint32_t frameIndex = m_renderer.frameIndex();
    VkPipeline bound = VK_NULL_HANDLE;
    for (std::size_t i = begin; i < end; ++i) {
        const DrawItem& d = m_draws[i];
        VkPipeline pipeline = m_wire ? m_outlinePipeline : d.material ? d.material->pipeline : m_pipeline;
        if (pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound = pipeline;
        }
        if (d.material) {
            const VkDescriptorSet materialSet = d.material->sets[frameIndex];
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 1, 1, &materialSet, 1, &d.offset);
        }
        draw(cmd, *d.mesh, d.model, d.color);
    }
}

void MeshRenderer::renderOpaque(VkCommandBuffer cmd) {
    // Materialy uzytkownika w klastrach: przebieg na material po kaflach z jego pikselami (bufor widocznosci).
    if (m_clusters && m_clusters->materialPassActive()) {
        const std::uint32_t frameIndex = m_renderer.frameIndex();
        const VkDescriptorSet set = m_renderer.frameSet();
        bool bound = false;
        for (auto& [id, m] : m_materials) {
            if (!m.clusterPipeline || !m.clusterSlot || !m.component || !m.sets[frameIndex]) continue;
            if (!bound) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
                bound = true;
            }
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m.clusterPipeline);
            const VkDescriptorSet materialSet = m.sets[frameIndex];
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 1, 1, &materialSet, 1, &m.offset);
            m_clusters->drawMaterialPass(cmd, m_layout, m.clusterSlot, m_partParamsAddress);
        }
    }
    drawRange(cmd, 0, m_firstTransparent);
}

void MeshRenderer::renderTransparent(VkCommandBuffer cmd) {
    drawRange(cmd, m_firstTransparent, m_draws.size());
    // Obrys zaznaczenia: siatka w kolorze akcentu, lekko powiekszona.
    if (m_selectedMesh && m_outlinePipeline) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_outlinePipeline);
        draw(cmd, *m_selectedMesh, m_selectedModel * glm::scale(glm::mat4(1.0f), glm::vec3(1.002f)), kSelectionColor);
    }
}

void MeshRenderer::nearbyBounds(const glm::vec3& point, float radius, std::size_t max,
                                std::vector<glm::vec4>& out) const {
    std::vector<std::pair<float, std::pair<glm::vec3, glm::vec3>>> near;
    for (const Caster& c : m_casters) {
        const float d = glm::length(glm::clamp(point, c.min, c.max) - point);
        if (d <= radius) near.push_back({d, {c.min, c.max}});
    }
    // Party wirtualnej geometrii (zwarta lista AABB swiata).
    for (const ClusterBounds& c : m_clusterBounds) {
        const glm::vec3 mn(c.min - m_origin), mx(c.max - m_origin);
        const float d = glm::length(glm::clamp(point, mn, mx) - point);
        if (d <= radius) near.push_back({d, {mn, mx}});
    }
    const std::size_t count = std::min(max, near.size());
    std::partial_sort(near.begin(), near.begin() + static_cast<std::ptrdiff_t>(count), near.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
    for (std::size_t i = 0; i < count; ++i) {
        out.emplace_back(near[i].second.first, 0.0f);
        out.emplace_back(near[i].second.second, 0.0f);
    }
}

void MeshRenderer::renderVelocity(VkCommandBuffer cmd) {
    if (m_moving.empty() || !m_velocityPipeline) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_velocityPipeline);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
    for (const Moving& m : m_moving) {
        const VelocityPush push{m.model, m.prevModel};
        vkCmdPushConstants(cmd, m_layout, kPushStages, 0, sizeof(push), &push);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &m.mesh->vertices.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, m.mesh->indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, m.mesh->indexCount, 1, 0, 0, 0);
    }
}

void MeshRenderer::renderShadow(VkCommandBuffer cmd, std::uint32_t cascade, const Frustum& casterFrustum) {
    if (m_casters.empty() || !m_shadowPipeline) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeline);
    const VkDescriptorSet set = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
    const glm::vec4 cascadeIndex(static_cast<float>(cascade), 0.0f, 0.0f, 0.0f);
    for (const Caster& c : m_casters)
        if (casterFrustum.intersectsAabb(c.min, c.max)) draw(cmd, *c.mesh, c.model, cascadeIndex);
}

void MeshRenderer::trackPageCaster(entt::entity handle, const GpuMesh& mesh, const glm::dmat4& world, const glm::vec3& min,
                                   const glm::vec3& max) {
    PageCaster& c = m_pageCasters[handle];
    if (c.stamp == 0 || c.mesh != &mesh || c.world != world) {
        if (c.stamp != 0) m_shadowDirty.add(c.min, c.max);
        c.world = world;
        c.mesh = &mesh;
        c.min = glm::dvec3(min) + m_origin;
        c.max = glm::dvec3(max) + m_origin;
        m_shadowDirty.add(c.min, c.max);
    }
    c.stamp = m_stamp;
    const glm::vec3 d = (min + max) * 0.5f - m_pageCamera;
    const float side = glm::length(d - m_pageSun * glm::dot(d, m_pageSun)) - 0.5f * glm::length(max - min);
    if (side > m_pageReach) return;
    if (m_pageDraws.size() >= 65535) {
        if (!m_pageLimitLogged) log::warn("Cienie: ponad 65535 klasycznych Partow w zasiegu - reszta bez cienia");
        m_pageLimitLogged = true;
        return;
    }
    m_pageDraws.push_back({&mesh, glm::mat4(glm::translate(glm::dmat4(1.0), -m_origin) * world), min, max});
}

void MeshRenderer::prepareShadowPages(VkCommandBuffer cmd) {
    const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(m_pageDraws.size(), 65535));
    if (count == 0 || !m_pagePipeline) return;
    constexpr std::uint32_t stride = VirtualShadowMap::kPageBudget;
    const std::uint32_t fi = m_renderer.frameIndex();
    constexpr VkBufferUsageFlags kAddressed = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    if (m_pageCasterCapacity[fi] < count) {
        m_renderer.destroyBuffer(m_pageCasterBuffer[fi]);
        m_pageCasterCapacity[fi] = std::max(count + count / 2, 256u);
        m_pageCasterBuffer[fi] = m_renderer.createMappedBuffer(sizeof(PageCasterGpu) * m_pageCasterCapacity[fi], kAddressed,
                                                               &m_pageCasterMapped[fi]);
    }
    if (m_pageCapacity < count) {
        m_renderer.destroyBuffer(m_pageCommands);
        m_renderer.destroyBuffer(m_pageList);
        m_pageCapacity = std::max(count + count / 2, 256u);
        m_pageCommands = m_renderer.createDeviceBuffer(sizeof(VkDrawIndexedIndirectCommand) * m_pageCapacity,
                                                       kAddressed | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                           VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        m_pageList = m_renderer.createDeviceBuffer(sizeof(std::uint32_t) * VkDeviceSize(stride) * m_pageCapacity, kAddressed);
    }
    auto* out = static_cast<PageCasterGpu*>(m_pageCasterMapped[fi]);
    for (std::uint32_t i = 0; i < count; ++i) {
        const Caster& c = m_pageDraws[i];
        out[i] = {glm::vec4((c.min + c.max) * 0.5f, glm::length(c.max - c.min) * 0.5f), glm::uvec4(c.mesh->indexCount, 0u, 0u, 0u)};
    }
    m_renderer.flushMappedBuffer(m_pageCasterBuffer[fi]);
    pageBarrier(cmd, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, 0,
                VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0);
    vkCmdFillBuffer(cmd, m_pageCommands.buffer, 0, sizeof(VkDrawIndexedIndirectCommand) * count, 0);
    pageBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    PageCullPush push{};
    splitAddress(m_renderer.bufferAddress(m_pageCasterBuffer[fi]), push.casters);
    splitAddress(m_renderer.bufferAddress(m_pageCommands), push.draws);
    splitAddress(m_renderer.bufferAddress(m_pageList), push.list);
    push.stride = stride;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pageCull);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pageLayout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_pageLayout, kPageStages, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (stride + 63) / 64, count, 1);
}

void MeshRenderer::renderShadowPages(VkCommandBuffer cmd) {
    const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(m_pageDraws.size(), 65535));
    if (count == 0 || !m_pagePipeline) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pagePipeline);
    const VkDescriptorSet frameSet = m_renderer.frameSet();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pageLayout, 0, 1, &frameSet, 0, nullptr);
    const VkDeviceAddress list = m_renderer.bufferAddress(m_pageList);
    for (std::uint32_t i = 0; i < count; ++i) {
        const Caster& c = m_pageDraws[i];
        PageDrawPush push{c.model, {}, {}};
        splitAddress(list + sizeof(std::uint32_t) * VkDeviceSize(VirtualShadowMap::kPageBudget) * i, push.list);
        vkCmdPushConstants(cmd, m_pageLayout, kPageStages, 0, sizeof(push), &push);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &c.mesh->vertices.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, c.mesh->indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexedIndirect(cmd, m_pageCommands.buffer, sizeof(VkDrawIndexedIndirectCommand) * i, 1,
                                 sizeof(VkDrawIndexedIndirectCommand));
    }
}

} // namespace kaput
