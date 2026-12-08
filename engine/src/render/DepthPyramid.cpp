#include "kaput/render/DepthPyramid.h"

#include "kaput/render/Renderer.h"
#include "kaput/render/vk/Pipeline.h"

#include <algorithm>

// SPIR-V wygenerowany z engine/shaders przy budowaniu (kaput_compile_shaders).
#include "shaders/hiz.comp.h"

namespace kaput {
namespace {

constexpr VkFormat kFormat = VK_FORMAT_R32_SFLOAT;

struct Push {
    std::int32_t sourceSize[2];
    std::int32_t targetSize[2];
};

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

DepthPyramid::DepthPyramid(Renderer& renderer) : m_renderer(renderer), m_device(renderer.device()) {
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
    };
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = 2,
                                                  .pBindings = bindings};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(m_device, &setInfo, nullptr, &m_setLayout));
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    const VkPipelineLayoutCreateInfo layoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                .setLayoutCount = 1,
                                                .pSetLayouts = &m_setLayout,
                                                .pushConstantRangeCount = 1,
                                                .pPushConstantRanges = &range};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_layout));
    const VkShaderModule cs = vk::createShaderModule(m_device, kSpv_hiz_comp);
    const VkComputePipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = cs,
                  .pName = "main"},
        .layout = m_layout,
    };
    KAPUT_VK_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, &m_pipeline));
    vkDestroyShaderModule(m_device, cs, nullptr);

    const VkSamplerCreateInfo samplerInfo{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                          .magFilter = VK_FILTER_NEAREST,
                                          .minFilter = VK_FILTER_NEAREST,
                                          .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                          .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                          .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                          .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                          .maxLod = VK_LOD_CLAMP_NONE};
    KAPUT_VK_CHECK(vkCreateSampler(m_device, &samplerInfo, nullptr, &m_sampler));
}

DepthPyramid::~DepthPyramid() {
    destroyTargets();
    vkDestroySampler(m_device, m_sampler, nullptr);
    vkDestroyPipeline(m_device, m_pipeline, nullptr);
    vkDestroyPipelineLayout(m_device, m_layout, nullptr);
    vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
}

void DepthPyramid::destroyTargets() {
    for (VkImageView v : m_mipViews) vkDestroyImageView(m_device, v, nullptr);
    m_mipViews.clear();
    if (m_view) vkDestroyImageView(m_device, m_view, nullptr);
    if (m_image) vmaDestroyImage(m_renderer.context().allocator(), m_image, m_allocation);
    if (m_pool) vkDestroyDescriptorPool(m_device, m_pool, nullptr);
    m_view = VK_NULL_HANDLE;
    m_image = VK_NULL_HANDLE;
    m_allocation = nullptr;
    m_pool = VK_NULL_HANDLE;
    m_sets.clear();
    m_mips = 0;
    m_initialized = false;
}

void DepthPyramid::resize(VkExtent2D sceneExtent, VkImageView depthView, VkSampler depthSampler) {
    destroyTargets();
    m_sceneExtent = sceneExtent;
    m_extent = {std::max(1u, sceneExtent.width / 2), std::max(1u, sceneExtent.height / 2)};
    m_mips = 1;
    for (std::uint32_t s = std::max(m_extent.width, m_extent.height); s > 1; s /= 2) ++m_mips;

    const VkImageCreateInfo info{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                 .imageType = VK_IMAGE_TYPE_2D,
                                 .format = kFormat,
                                 .extent = {m_extent.width, m_extent.height, 1},
                                 .mipLevels = m_mips,
                                 .arrayLayers = 1,
                                 .samples = VK_SAMPLE_COUNT_1_BIT,
                                 .tiling = VK_IMAGE_TILING_OPTIMAL,
                                 .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateImage(m_renderer.context().allocator(), &info, &alloc, &m_image, &m_allocation, nullptr));
    VkImageViewCreateInfo view{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                               .image = m_image,
                               .viewType = VK_IMAGE_VIEW_TYPE_2D,
                               .format = kFormat,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, m_mips, 0, 1}};
    KAPUT_VK_CHECK(vkCreateImageView(m_device, &view, nullptr, &m_view));
    m_mipViews.resize(m_mips);
    for (std::uint32_t i = 0; i < m_mips; ++i) {
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, 1};
        KAPUT_VK_CHECK(vkCreateImageView(m_device, &view, nullptr, &m_mipViews[i]));
    }

    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_mips},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, m_mips}};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .maxSets = m_mips,
                                              .poolSizeCount = 2,
                                              .pPoolSizes = sizes};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_pool));
    m_sets.resize(m_mips);
    for (std::uint32_t i = 0; i < m_mips; ++i) {
        const VkDescriptorSetAllocateInfo allocInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                                    .descriptorPool = m_pool,
                                                    .descriptorSetCount = 1,
                                                    .pSetLayouts = &m_setLayout};
        KAPUT_VK_CHECK(vkAllocateDescriptorSets(m_device, &allocInfo, &m_sets[i]));
        const VkDescriptorImageInfo source =
            i == 0 ? VkDescriptorImageInfo{depthSampler, depthView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
                   : VkDescriptorImageInfo{m_sampler, m_mipViews[i - 1], VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorImageInfo target{VK_NULL_HANDLE, m_mipViews[i], VK_IMAGE_LAYOUT_GENERAL};
        const VkWriteDescriptorSet writes[] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
             .dstSet = m_sets[i],
             .dstBinding = 0,
             .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
             .pImageInfo = &source},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
             .dstSet = m_sets[i],
             .dstBinding = 1,
             .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
             .pImageInfo = &target},
        };
        vkUpdateDescriptorSets(m_device, 2, writes, 0, nullptr);
    }
}

void DepthPyramid::build(VkCommandBuffer cmd) {
    if (!m_image) return;
    constexpr VkPipelineStageFlags2 kReaders = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                               VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    // Piramida: poprzednie odczyty (poprzednia klatka) przed zapisem; pierwszy raz - przejscie do GENERAL.
    const VkImageMemoryBarrier2 image{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                      .srcStageMask = m_initialized ? kReaders : VK_PIPELINE_STAGE_2_NONE,
                                      .srcAccessMask = 0,
                                      .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                      .oldLayout = m_initialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                      .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                      .image = m_image,
                                      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, m_mips, 0, 1}};
    // Kopia glebi: widoczna dla shaderow fragmentow (copyDepth) - takze dla compute.
    const VkMemoryBarrier2 depth{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                 .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                 .srcAccessMask = 0,
                                 .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                 .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .memoryBarrierCount = 1,
                               .pMemoryBarriers = &depth,
                               .imageMemoryBarrierCount = 1,
                               .pImageMemoryBarriers = &image};
    vkCmdPipelineBarrier2(cmd, &dep);
    m_initialized = true;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline);
    VkExtent2D source = m_sceneExtent;
    VkExtent2D target = m_extent;
    for (std::uint32_t i = 0; i < m_mips; ++i) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_sets[i], 0, nullptr);
        const Push push{{static_cast<std::int32_t>(source.width), static_cast<std::int32_t>(source.height)},
                        {static_cast<std::int32_t>(target.width), static_cast<std::int32_t>(target.height)}};
        vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, (target.width + 7) / 8, (target.height + 7) / 8, 1);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      i + 1 < m_mips ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : kReaders,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        source = target;
        target = {std::max(1u, target.width / 2), std::max(1u, target.height / 2)};
    }
}

} // namespace kaput
