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
    for (VkPipeline* p : {&m_pipeline, &m_outlinePipeline, &m_shadowPipeline, &m_velocityPipeline}) {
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
    destroyPipelines();
    VkDevice dev = m_renderer.device();
    vkDestroyPipelineLayout(dev, m_layout, nullptr);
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
    if (!clusters) return;
    for (std::size_t i = 0; i < m_clusterMeshes.size(); ++i)
        m_clusterMeshes[i] = clusters->addMesh(
            geometry::buildClusterMesh(geometry::makePrimitive(static_cast<geometry::PrimitiveShape>(i))));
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
    m_moving.clear();
    m_origin = floatingOrigin;
    ++m_stamp;
    const bool clusterPath = m_clusters && m_clusterPartsEnabled && !m_wire && m_clusters->canDraw();
    const auto& registry = scene.registry();
    for (auto [handle, part] : registry.view<scene::PartComponent>().each()) {
        ++m_stats.parts;
        // Pamiec Partu z poprzednich klatek (indeks encji; inna wersja = nowy obiekt na tym miejscu).
        const auto index = static_cast<std::size_t>(entt::to_entity(handle));
        if (index >= m_cache.size()) m_cache.resize(index + 1);
        PartCache& c = m_cache[index];
        if (c.handle != handle) {
            if (c.id != ClusterRenderer::kNoInstance && m_clusters) m_clusters->destroyInstance(c.id);
            c = PartCache{};
            c.handle = handle;
        }
        const auto& transform = registry.get<scene::TransformComponent>(handle);
        const bool root = registry.get<scene::HierarchyComponent>(handle).parent == entt::null;
        // Part bez rodzica z niezmienionym Transform - macierz swiata z pamieci (bez liczenia).
        const bool sameTransform = c.hasWorld && root && c.root && transform.position == c.position &&
                                   transform.rotation == c.rotation && transform.scale == c.scale;
        const glm::dmat4 world = sameTransform ? c.world : scene.worldMatrix({handle, &scene});
        const bool hadPrev = c.hasWorld;
        const glm::dmat4 prevWorld = c.world;
        const bool still = !hadPrev || prevWorld == world;
        c.world = world;
        c.hasWorld = true;
        c.root = root;
        c.position = transform.position;
        c.rotation = transform.rotation;
        c.scale = transform.scale;
        c.stamp = m_stamp;
        const GpuMesh& mesh = m_meshes[static_cast<std::size_t>(part.shape)];

        // Wirtualna geometria: domyslny wyglad, nieruchomy od poprzedniej klatki (bez wektorow ruchu). Niezmieniony
        // Part kosztuje tylko porownanie powyzej i tutaj - odrzucanie (kadr, odleglosc, Hi-Z, cienie) robi GPU.
        // Z materialem (1.8b): gotowy wariant klastrowy, nieprzezroczysty, bez wartosci parametrow per Part.
        std::uint32_t clusterMaterial = 0;
        bool clusterEligible = clusterPath && still;
        if (clusterEligible && part.material.valid()) {
            clusterEligible = false;
            if (m_clusterMaterialsEnabled) {
                const auto it = m_materials.find(part.material.value());
                if (it != m_materials.end()) {
                    const GpuMaterial& gm = it->second;
                    if (gm.pipeline && gm.clusterPipeline && gm.clusterSlot && gm.sets[frameIndex] && !gm.transparent &&
                        (part.materialParams.empty() || gm.info.uniformSize == 0)) {
                        clusterEligible = true;
                        clusterMaterial = gm.clusterSlot;
                    }
                }
            }
        }
        if (clusterEligible) {
            const bool isSelected = handle == selected;
            if (c.id != ClusterRenderer::kNoInstance && sameTransform && c.shape == part.shape && c.color == part.color &&
                c.drawDistance == part.drawDistance && c.selected == isSelected && c.material == clusterMaterial) {
                ++m_stats.clusterParts;
                if (isSelected) {
                    m_selectedModel = glm::mat4(toRender * world);
                    m_selectedMesh = &mesh;
                }
                continue;
            }
            ClusterInstance inst;
            if (decompose(world, inst)) {
                inst.mesh = m_clusterMeshes[static_cast<std::size_t>(part.shape)];
                inst.params = part.color;
                inst.drawDistance = isSelected ? 0.0f : part.drawDistance;
                inst.smallObjectCulling = !isSelected;
                inst.material = clusterMaterial;
                if (c.id == ClusterRenderer::kNoInstance)
                    c.id = m_clusters->createInstance(inst);
                else
                    m_clusters->updateInstance(c.id, inst);
                if (c.id != ClusterRenderer::kNoInstance) {
                    c.shape = part.shape;
                    c.color = part.color;
                    c.drawDistance = part.drawDistance;
                    c.material = clusterMaterial;
                    c.selected = isSelected;
                    // AABB swiata (trawa: nearbyBounds).
                    c.min = glm::dvec3(std::numeric_limits<double>::max());
                    c.max = glm::dvec3(std::numeric_limits<double>::lowest());
                    for (int i = 0; i < 8; ++i) {
                        const glm::dvec3 corner((i & 1) ? 0.5 : -0.5, (i & 2) ? 0.5 : -0.5, (i & 4) ? 0.5 : -0.5);
                        const glm::dvec3 q(world * glm::dvec4(corner, 1.0));
                        c.min = glm::min(c.min, q);
                        c.max = glm::max(c.max, q);
                    }
                    ++m_stats.clusterParts;
                    if (isSelected) {
                        m_selectedModel = glm::mat4(toRender * world);
                        m_selectedMesh = &mesh;
                    }
                    continue;
                }
            }
        }
        if (c.id != ClusterRenderer::kNoInstance) { // wraca na rysowanie klasyczne (ruch, material, siatka)
            if (m_clusters) m_clusters->destroyInstance(c.id);
            c.id = ClusterRenderer::kNoInstance;
        }

        const glm::mat4 model(toRender * world);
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
        m_draws.push_back({&mesh, model, glm::vec4(part.color, 1.0f), material, overrides, distance});
        ++m_stats.drawnParts;
        // Ruch od poprzedniej klatki (poprzednie polozenie w biezacej przestrzeni renderowania).
        if (!(material && material->transparent) && !still)
            m_moving.push_back({&mesh, model, glm::mat4(toRender * prevWorld)});

        if (handle == selected) {
            m_selectedModel = model;
            m_selectedMesh = &mesh;
        }
    }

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
    // Party usuniete ze sceny: zwolnienie slotow i pamieci.
    for (PartCache& c : m_cache) {
        if (c.handle == entt::null || c.stamp == m_stamp) continue;
        if (c.id != ClusterRenderer::kNoInstance && m_clusters) m_clusters->destroyInstance(c.id);
        c = PartCache{};
    }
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
            m_clusters->drawMaterialPass(cmd, m_layout, m.clusterSlot);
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
    // Party wirtualnej geometrii (AABB swiata z pamieci Partow).
    for (const PartCache& c : m_cache) {
        if (c.id == ClusterRenderer::kNoInstance || c.stamp != m_stamp) continue;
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

} // namespace kaput
