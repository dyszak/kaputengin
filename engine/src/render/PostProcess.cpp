#include "kaput/render/PostProcess.h"

#include "kaput/render/Renderer.h"
#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <glm/glm.hpp>

#include "shaders/bloom_down.frag.h"
#include "shaders/bloom_up.frag.h"
#include "shaders/composite.frag.h"
#include "shaders/exposure.comp.h"
#include "shaders/post.vert.h"

namespace kaput {
namespace {

struct Push {
    glm::vec4 a{0.0f};
    glm::vec4 b{0.0f};
    glm::vec4 c{0.0f}; // composite: x = wyostrzanie
};

constexpr std::uint32_t kMaxMips = 8;
constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
constexpr VkPipelineStageFlags2 kReaders = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

// Pierwszy format nadajacy sie na cel bloomu (kolor + mieszanie + filtrowanie).
VkFormat pickBloomFormat(VkPhysicalDevice pd, VkFormat fallback) {
    constexpr VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                          VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                          VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(pd, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &props);
    return (props.optimalTilingFeatures & need) == need ? VK_FORMAT_B10G11R11_UFLOAT_PACK32 : fallback;
}

void beginColorPass(VkCommandBuffer cmd, VkImageView view, VkExtent2D extent, bool load) {
    const VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    const VkRenderingInfo info{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{0, 0}, extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
    };
    vkCmdBeginRendering(cmd, &info);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

} // namespace

PostProcess::PostProcess(Renderer& renderer, VkFormat hdrFormat, VkFormat outputFormat)
    : m_renderer(renderer), m_device(renderer.device()) {
    m_bloomFormat = pickBloomFormat(renderer.context().physicalDevice(), hdrFormat);

    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, kStages, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, kStages, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, kStages, nullptr},
    };
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = 3,
                                                  .pBindings = bindings};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(m_device, &setInfo, nullptr, &m_setLayout));
    const VkPushConstantRange range{kStages, 0, sizeof(Push)};
    const VkPipelineLayoutCreateInfo layoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                .setLayoutCount = 1,
                                                .pSetLayouts = &m_setLayout,
                                                .pushConstantRangeCount = 1,
                                                .pPushConstantRanges = &range};
    KAPUT_VK_CHECK(vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_layout));

    const VkSamplerCreateInfo samplerInfo{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = VK_LOD_CLAMP_NONE,
    };
    KAPUT_VK_CHECK(vkCreateSampler(m_device, &samplerInfo, nullptr, &m_linear));

    // Ekspozycja zyje miedzy klatkami (adaptacja) - jeden maly bufor zapisywany przez compute.
    const VkBufferCreateInfo bufferInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                        .size = 16,
                                        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo mapped{};
    KAPUT_VK_CHECK(vmaCreateBuffer(renderer.context().allocator(), &bufferInfo, &alloc, &m_exposureBuffer,
                                   &m_exposureAllocation, &mapped));
    const float initial[4] = {0.0f, 0.18f, 0.0f, 0.0f}; // 0 = "ustaw od razu na cel" w pierwszej klatce
    std::memcpy(mapped.pMappedData, initial, sizeof(initial));
    vmaFlushAllocation(renderer.context().allocator(), m_exposureAllocation, 0, sizeof(initial));

    createPipelines(hdrFormat, outputFormat);
}

PostProcess::~PostProcess() {
    destroyChain();
    vkDestroyPipeline(m_device, m_down, nullptr);
    vkDestroyPipeline(m_device, m_up, nullptr);
    vkDestroyPipeline(m_device, m_composite, nullptr);
    vkDestroyPipeline(m_device, m_exposure, nullptr);
    vkDestroyPipelineLayout(m_device, m_layout, nullptr);
    vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
    vkDestroySampler(m_device, m_linear, nullptr);
    vmaDestroyBuffer(m_renderer.context().allocator(), m_exposureBuffer, m_exposureAllocation);
}

void PostProcess::createPipelines(VkFormat, VkFormat outputFormat) {
    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_post_vert;
    desc.layout = m_layout;
    desc.cullMode = VK_CULL_MODE_NONE;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.colorFormat = m_bloomFormat;
    desc.fragmentSpirv = kSpv_bloom_down_frag;
    m_down = vk::createGraphicsPipeline(m_device, desc);
    desc.fragmentSpirv = kSpv_bloom_up_frag;
    desc.additiveBlend = true;
    m_up = vk::createGraphicsPipeline(m_device, desc);
    desc.additiveBlend = false;
    desc.colorFormat = outputFormat;
    desc.fragmentSpirv = kSpv_composite_frag;
    m_composite = vk::createGraphicsPipeline(m_device, desc);

    const VkShaderModule cs = vk::createShaderModule(m_device, kSpv_exposure_comp);
    const VkComputePipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = cs,
                  .pName = "main"},
        .layout = m_layout,
    };
    KAPUT_VK_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, &m_exposure));
    vkDestroyShaderModule(m_device, cs, nullptr);
}

void PostProcess::destroyChain() {
    // Wywolywane tylko, gdy GPU jest bezczynne (Renderer czeka przed odtworzeniem obrazow).
    if (m_pool) vkDestroyDescriptorPool(m_device, m_pool, nullptr);
    m_pool = VK_NULL_HANDLE;
    m_downSets.clear();
    m_upSets.clear();
    m_compositeSet = m_exposureSet = VK_NULL_HANDLE;
    for (VkImageView v : m_mipViews) vkDestroyImageView(m_device, v, nullptr);
    m_mipViews.clear();
    m_mipSizes.clear();
    if (m_bloomAllMips) vkDestroyImageView(m_device, m_bloomAllMips, nullptr);
    m_bloomAllMips = VK_NULL_HANDLE;
    if (m_bloomImage) vmaDestroyImage(m_renderer.context().allocator(), m_bloomImage, m_bloomAllocation);
    m_bloomImage = VK_NULL_HANDLE;
    m_bloomAllocation = nullptr;
}

VkDescriptorSet PostProcess::allocSet(VkImageView source, VkImageView second) {
    const VkDescriptorSetAllocateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                           .descriptorPool = m_pool,
                                           .descriptorSetCount = 1,
                                           .pSetLayouts = &m_setLayout};
    VkDescriptorSet set = VK_NULL_HANDLE;
    KAPUT_VK_CHECK(vkAllocateDescriptorSets(m_device, &info, &set));
    const VkDescriptorImageInfo a{m_linear, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo b{m_linear, second ? second : source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorBufferInfo buffer{m_exposureBuffer, 0, 16};
    const VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &b},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer},
    };
    vkUpdateDescriptorSets(m_device, 3, writes, 0, nullptr);
    return set;
}

void PostProcess::resize(VkImageView hdrView, VkExtent2D extent) {
    destroyChain();
    m_extent = extent;
    std::uint32_t w = std::max(extent.width / 2, 1u), h = std::max(extent.height / 2, 1u);
    while (m_mipSizes.size() < kMaxMips) {
        m_mipSizes.push_back({w, h});
        if (std::min(w, h) <= 8) break;
        w = std::max(w / 2, 1u);
        h = std::max(h / 2, 1u);
    }
    const auto mips = static_cast<std::uint32_t>(m_mipSizes.size());
    m_measureMip = mips - 1;
    for (std::uint32_t i = 0; i < mips; ++i)
        if (m_mipSizes[i].width <= 128) {
            m_measureMip = i;
            break;
        }

    const VkImageCreateInfo imageInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = m_bloomFormat,
        .extent = {m_mipSizes[0].width, m_mipSizes[0].height, 1},
        .mipLevels = mips,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateImage(m_renderer.context().allocator(), &imageInfo, &alloc, &m_bloomImage,
                                  &m_bloomAllocation, nullptr));
    VkImageViewCreateInfo viewInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = m_bloomImage,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = m_bloomFormat,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1},
    };
    KAPUT_VK_CHECK(vkCreateImageView(m_device, &viewInfo, nullptr, &m_bloomAllMips));
    m_mipViews.resize(mips);
    for (std::uint32_t i = 0; i < mips; ++i) {
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, 1};
        KAPUT_VK_CHECK(vkCreateImageView(m_device, &viewInfo, nullptr, &m_mipViews[i]));
    }

    const std::uint32_t sets = mips * 2 + 2;
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sets * 2},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, sets}};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .maxSets = sets,
                                              .poolSizeCount = 2,
                                              .pPoolSizes = sizes};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_pool));
    for (std::uint32_t i = 0; i < mips; ++i) m_downSets.push_back(allocSet(i == 0 ? hdrView : m_mipViews[i - 1], nullptr));
    for (std::uint32_t i = 0; i + 1 < mips; ++i) m_upSets.push_back(allocSet(m_mipViews[i + 1], nullptr));
    m_compositeSet = allocSet(hdrView, m_mipViews[0]);
    m_exposureSet = allocSet(m_bloomAllMips, nullptr);
}

void PostProcess::barrierMip(VkCommandBuffer cmd, std::uint32_t mip, VkImageLayout from, VkImageLayout to) {
    const bool toTarget = to == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkImageMemoryBarrier2 b{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = toTarget ? kReaders : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = toTarget ? VK_ACCESS_2_NONE : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .dstStageMask = toTarget ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : kReaders,
        .dstAccessMask = toTarget ? (VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)
                                  : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = m_bloomImage,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, 1},
    };
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cmd, &dep);
}

void PostProcess::execute(VkCommandBuffer cmd, const PostProcessParams& params, bool bloom, float dt) {
    if (!m_bloomImage) return;
    const auto mips = static_cast<std::uint32_t>(m_mipSizes.size());

    // 1. Zmniejszanie (potrzebne zawsze - z niego mierzymy jasnosc).
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_down);
    for (std::uint32_t i = 0; i < mips; ++i) {
        barrierMip(cmd, i, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        beginColorPass(cmd, m_mipViews[i], m_mipSizes[i], false);
        const VkExtent2D src = i == 0 ? m_extent : m_mipSizes[i - 1];
        Push push;
        push.a = glm::vec4(1.0f / static_cast<float>(src.width), 1.0f / static_cast<float>(src.height),
                           i == 0 ? 1.0f : 0.0f, 0.0f);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &m_downSets[i], 0, nullptr);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(Push), &push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        barrierMip(cmd, i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    // 2. Ekspozycja (poprzednie odczyty/zapisy bufora musza sie skonczyc).
    const VkMemoryBarrier2 before{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = kReaders,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
    };
    VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &before};
    vkCmdPipelineBarrier2(cmd, &dep);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_exposure);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_exposureSet, 0, nullptr);
    Push push;
    push.a = glm::vec4(dt, params.autoExposure ? 1.0f : 0.0f, params.exposure, static_cast<float>(m_measureMip));
    push.b = glm::vec4(2.0f, 1.2f, 0.25f, 6.0f); // predkosci adaptacji, granice mnoznika
    vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(Push), &push);
    vkCmdDispatch(cmd, 1, 1, 1);
    const VkMemoryBarrier2 after{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
    };
    dep.pMemoryBarriers = &after;
    vkCmdPipelineBarrier2(cmd, &dep);

    // 3. Powiekszanie z dodawaniem: kazdy poziom = jego obraz + rozmyty mniejszy.
    if (!bloom || params.bloom <= 0.0f) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_up);
    for (std::uint32_t i = mips - 1; i-- > 0;) {
        barrierMip(cmd, i, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        beginColorPass(cmd, m_mipViews[i], m_mipSizes[i], true);
        Push up;
        up.a = glm::vec4(1.0f / static_cast<float>(m_mipSizes[i + 1].width),
                         1.0f / static_cast<float>(m_mipSizes[i + 1].height), 0.0f, 0.0f);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &m_upSets[i], 0, nullptr);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(Push), &up);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        barrierMip(cmd, i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
}

void PostProcess::composite(VkCommandBuffer cmd, const PostProcessParams& params, bool bloom, float time,
                            float sharpen) {
    if (!m_compositeSet) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_composite);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &m_compositeSet, 0, nullptr);
    Push push;
    const float strength = bloom ? std::clamp(params.bloom, 0.0f, 4.0f) * 0.05f : 0.0f;
    push.a = glm::vec4(strength, params.contrast, params.saturation, params.temperature);
    push.b = glm::vec4(params.vignette, time, params.tonemap ? 0.0f : 1.0f,
                       1.0f / static_cast<float>(std::max<std::size_t>(m_mipSizes.size(), 1)));
    push.c = glm::vec4(std::clamp(sharpen, 0.0f, 2.0f), 0.0f, 0.0f, 0.0f);
    vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(Push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

} // namespace kaput
