#include "kaput/render/SkyProbe.h"

#include "kaput/render/Renderer.h"
#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <bit>

#include "shaders/env_capture.comp.h"
#include "shaders/env_filter.comp.h"

namespace kaput {
namespace {

constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

struct Push {
    glm::vec4 p{0.0f};
};
static_assert(sizeof(Push) == 16);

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

VkPipeline createCompute(VkDevice device, VkPipelineLayout layout, std::span<const std::uint32_t> spirv) {
    const VkShaderModule module = vk::createShaderModule(device, spirv);
    const VkComputePipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = module,
                  .pName = "main"},
        .layout = layout,
    };
    VkPipeline pipeline = VK_NULL_HANDLE;
    KAPUT_VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
    vkDestroyShaderModule(device, module, nullptr);
    return pipeline;
}

std::uint32_t groups(std::uint32_t size) { return (size + 7) / 8; }

} // namespace

SkyProbe::SkyProbe(Renderer& renderer) : m_renderer(renderer), m_device(renderer.device()) {
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
    };
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = 2,
                                                  .pBindings = bindings};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(m_device, &setInfo, nullptr, &m_setLayout));
    const VkDescriptorSetLayout sets[] = {renderer.frameSetLayout(), m_setLayout};
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    const VkPipelineLayoutCreateInfo layoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                .setLayoutCount = 2,
                                                .pSetLayouts = sets,
                                                .pushConstantRangeCount = 1,
                                                .pPushConstantRanges = &range};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_layout));
    m_capture = createCompute(m_device, m_layout, kSpv_env_capture_comp);
    m_filter = createCompute(m_device, m_layout, kSpv_env_filter_comp);

    const VkSamplerCreateInfo samplerInfo{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = VK_LOD_CLAMP_NONE,
    };
    KAPUT_VK_CHECK(vkCreateSampler(m_device, &samplerInfo, nullptr, &m_sampler));

    const VkImageUsageFlags rw = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    const auto skyMips = static_cast<std::uint32_t>(std::bit_width(kSkySize));
    m_sky = createCube(kSkySize, skyMips, rw | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    m_specular = createCube(kSkySize, kSpecularMips, rw);
    m_irradiance = createCube(kIrradianceSize, 1, rw);

    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSpecularMips + 2},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSpecularMips + 2}};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .maxSets = kSpecularMips + 2,
                                              .poolSizeCount = 2,
                                              .pPoolSizes = sizes};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_pool));

    m_storageViews[0] = storageView(m_sky, 0);
    for (std::uint32_t i = 0; i < kSpecularMips; ++i) m_storageViews[1 + i] = storageView(m_specular, i);
    m_storageViews[kSpecularMips + 1] = storageView(m_irradiance, 0);
    m_captureSet = allocSet(m_storageViews[0]);
    for (std::uint32_t i = 0; i < kSpecularMips; ++i) m_specularSets[i] = allocSet(m_storageViews[1 + i]);
    m_irradianceSet = allocSet(m_storageViews[kSpecularMips + 1]);
}

SkyProbe::~SkyProbe() {
    m_renderer.waitIdle();
    for (VkImageView v : m_storageViews)
        if (v) vkDestroyImageView(m_device, v, nullptr);
    destroyCube(m_sky);
    destroyCube(m_specular);
    destroyCube(m_irradiance);
    vkDestroyDescriptorPool(m_device, m_pool, nullptr);
    vkDestroySampler(m_device, m_sampler, nullptr);
    vkDestroyPipeline(m_device, m_capture, nullptr);
    vkDestroyPipeline(m_device, m_filter, nullptr);
    vkDestroyPipelineLayout(m_device, m_layout, nullptr);
    vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
}

SkyProbe::Cube SkyProbe::createCube(std::uint32_t size, std::uint32_t mips, VkImageUsageFlags usage) {
    Cube c;
    c.mips = mips;
    const VkImageCreateInfo info{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                 .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
                                 .imageType = VK_IMAGE_TYPE_2D,
                                 .format = kFormat,
                                 .extent = {size, size, 1},
                                 .mipLevels = mips,
                                 .arrayLayers = 6,
                                 .samples = VK_SAMPLE_COUNT_1_BIT,
                                 .tiling = VK_IMAGE_TILING_OPTIMAL,
                                 .usage = usage,
                                 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateImage(m_renderer.context().allocator(), &info, &alloc, &c.image, &c.allocation, nullptr));
    const VkImageViewCreateInfo view{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                     .image = c.image,
                                     .viewType = VK_IMAGE_VIEW_TYPE_CUBE,
                                     .format = kFormat,
                                     .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 6}};
    KAPUT_VK_CHECK(vkCreateImageView(m_device, &view, nullptr, &c.view));
    return c;
}

void SkyProbe::destroyCube(Cube& c) {
    if (c.view) vkDestroyImageView(m_device, c.view, nullptr);
    if (c.image) vmaDestroyImage(m_renderer.context().allocator(), c.image, c.allocation);
    c = {};
}

VkImageView SkyProbe::storageView(const Cube& c, std::uint32_t mip) {
    const VkImageViewCreateInfo info{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                     .image = c.image,
                                     .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                                     .format = kFormat,
                                     .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, 6}};
    VkImageView view = VK_NULL_HANDLE;
    KAPUT_VK_CHECK(vkCreateImageView(m_device, &info, nullptr, &view));
    return view;
}

VkDescriptorSet SkyProbe::allocSet(VkImageView storage) {
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool = m_pool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts = &m_setLayout};
    VkDescriptorSet set = VK_NULL_HANDLE;
    KAPUT_VK_CHECK(vkAllocateDescriptorSets(m_device, &alloc, &set));
    const VkDescriptorImageInfo sky{m_sampler, m_sky.view, VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo out{VK_NULL_HANDLE, storage, VK_IMAGE_LAYOUT_GENERAL};
    const VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = set,
         .dstBinding = 0,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .pImageInfo = &sky},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = set,
         .dstBinding = 1,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
         .pImageInfo = &out},
    };
    vkUpdateDescriptorSets(m_device, 2, writes, 0, nullptr);
    return set;
}

void SkyProbe::initImages(VkCommandBuffer cmd) {
    // UNDEFINED -> GENERAL, wyzerowane (shadery moga je probkowac, zanim powstanie pierwsze niebo).
    VkImageMemoryBarrier2 barriers[3];
    const Cube* cubes[] = {&m_sky, &m_specular, &m_irradiance};
    for (int i = 0; i < 3; ++i) {
        barriers[i] = VkImageMemoryBarrier2{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                            .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
                                            .srcAccessMask = 0,
                                            .dstStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                            .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                            .image = cubes[i]->image,
                                            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, cubes[i]->mips, 0, 6}};
    }
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 3, .pImageMemoryBarriers = barriers};
    vkCmdPipelineBarrier2(cmd, &dep);
    const VkClearColorValue black{};
    for (const Cube* c : cubes) {
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, c->mips, 0, 6};
        vkCmdClearColorImage(cmd, c->image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &range);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT |
                      VK_ACCESS_2_TRANSFER_WRITE_BIT);
}

void SkyProbe::generateSkyMips(VkCommandBuffer cmd) {
    // Obraz caly czas w GENERAL: kolejne mipy przez blit, bariera miedzy poziomami.
    for (std::uint32_t mip = 1; mip < m_sky.mips; ++mip) {
        const auto src = static_cast<std::int32_t>(kSkySize >> (mip - 1));
        const auto dst = std::max<std::int32_t>(src / 2, 1);
        const VkImageBlit blit{
            .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, 6},
            .srcOffsets = {{0, 0, 0}, {src, src, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 6},
            .dstOffsets = {{0, 0, 0}, {dst, dst, 1}},
        };
        vkCmdBlitImage(cmd, m_sky.image, VK_IMAGE_LAYOUT_GENERAL, m_sky.image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit,
                       VK_FILTER_LINEAR);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_BLIT_BIT,
                      VK_ACCESS_2_TRANSFER_READ_BIT);
    }
}

void SkyProbe::filter(VkCommandBuffer cmd) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_filter);
    for (std::uint32_t mip = 0; mip < kSpecularMips; ++mip) {
        const std::uint32_t size = kSkySize >> mip;
        const Push push{glm::vec4(0.0f, static_cast<float>(mip) / static_cast<float>(kSpecularMips - 1),
                                  static_cast<float>(size), static_cast<float>(kSkySize))};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 1, 1, &m_specularSets[mip], 0, nullptr);
        vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, groups(size), groups(size), 6);
    }
    const Push push{glm::vec4(1.0f, 0.0f, static_cast<float>(kIrradianceSize), static_cast<float>(kSkySize))};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 1, 1, &m_irradianceSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, groups(kIrradianceSize), groups(kIrradianceSize), 6);
}

void SkyProbe::prepare(VkCommandBuffer cmd) {
    if (m_initialized) return;
    initImages(cmd);
    m_initialized = true;
}

void SkyProbe::update(VkCommandBuffer cmd, VkDescriptorSet frameSet, int cloudSteps, bool full) {
    prepare(cmd);
    if (full || !m_ready) m_step = 0;

    // Poprzednie odczyty (shadery klatek, blit) musza sie skonczyc przed zapisem.
    // Takze zapisy z poprzedniej klatki (sciany nieba) przed ich odczytem.
    memoryBarrier(cmd,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT |
                      VK_ACCESS_2_TRANSFER_WRITE_BIT);

    const bool all = full || !m_ready;
    if (m_step < 6) {
        const std::uint32_t first = all ? 0u : m_step;
        const std::uint32_t count = all ? 6u : 1u;
        struct {
            std::int32_t firstFace, size, steps, pad;
        } p{static_cast<std::int32_t>(first), static_cast<std::int32_t>(kSkySize), std::clamp(cloudSteps, 0, 16), 0};
        static_assert(sizeof(p) == sizeof(Push));
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_capture);
        const VkDescriptorSet sets[] = {frameSet, m_captureSet};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 2, sets, 0, nullptr);
        vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(p), &p);
        vkCmdDispatch(cmd, groups(kSkySize), groups(kSkySize), count);
        m_step = all ? 6u : m_step + 1;
        if (!all) return; // filtrowanie w osobnej klatce, gdy wszystkie sciany sa nowe
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }

    // Krok 6: mipy nieba, odbicia, swiatlo rozproszone.
    generateSkyMips(cmd);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    filter(cmd);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    m_step = 0;
    m_ready = true;
}

} // namespace kaput
