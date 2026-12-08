#include "kaput/render/ScreenEffects.h"

#include "kaput/render/Renderer.h"
#include "kaput/render/vk/Pipeline.h"

#include <algorithm>
#include <initializer_list>

#include "shaders/post.vert.h"
#include "shaders/ssao.frag.h"
#include "shaders/ssao_apply.frag.h"
#include "shaders/ssao_blur.frag.h"
#include "shaders/taa.frag.h"

namespace kaput {
namespace {

struct Push {
    glm::vec4 a{0.0f};
    glm::vec4 b{0.0f};
};

constexpr VkFormat kAoFormat = VK_FORMAT_R8_UNORM;
constexpr VkFormat kHistoryFormat = VK_FORMAT_R16G16B16A16_SFLOAT; // jak obraz HDR (kopiowanie)

VkImageMemoryBarrier2 barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcStage,
                              VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    return VkImageMemoryBarrier2{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
}

void submitBarriers(VkCommandBuffer cmd, std::initializer_list<VkImageMemoryBarrier2> list) {
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .imageMemoryBarrierCount = static_cast<std::uint32_t>(list.size()),
                               .pImageMemoryBarriers = list.begin()};
    vkCmdPipelineBarrier2(cmd, &dep);
}

// Przejscia: odczyt w shaderze <-> cel renderowania.
VkImageMemoryBarrier2 toTarget(VkImage image, VkImageLayout from) {
    return barrier(image, from, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                   VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}
VkImageMemoryBarrier2 toRead(VkImage image) {
    return barrier(image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void beginTargetPass(VkCommandBuffer cmd, VkImageView view, VkExtent2D extent) {
    const VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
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

float halton(std::uint32_t index, std::uint32_t base) {
    float f = 1.0f, r = 0.0f;
    while (index > 0) {
        f /= static_cast<float>(base);
        r += f * static_cast<float>(index % base);
        index /= base;
    }
    return r;
}

} // namespace

ScreenEffects::ScreenEffects(Renderer& renderer) : m_renderer(renderer), m_device(renderer.device()) {
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkDescriptorSetLayoutCreateInfo setInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                  .bindingCount = 3,
                                                  .pBindings = bindings};
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(m_device, &setInfo, nullptr, &m_setLayout));
    const VkDescriptorSetLayout sets[] = {renderer.frameSetLayout(), m_setLayout};
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    const VkPipelineLayoutCreateInfo layoutInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                .setLayoutCount = 2,
                                                .pSetLayouts = sets,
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
    };
    KAPUT_VK_CHECK(vkCreateSampler(m_device, &samplerInfo, nullptr, &m_sampler));

    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_post_vert;
    desc.layout = m_layout;
    desc.cullMode = VK_CULL_MODE_NONE;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.colorFormat = kAoFormat;
    desc.fragmentSpirv = kSpv_ssao_frag;
    m_ssao = vk::createGraphicsPipeline(m_device, desc);
    desc.fragmentSpirv = kSpv_ssao_blur_frag;
    m_blur = vk::createGraphicsPipeline(m_device, desc);
    desc.colorFormat = kHistoryFormat;
    desc.fragmentSpirv = kSpv_taa_frag;
    m_taa = vk::createGraphicsPipeline(m_device, desc);
}

ScreenEffects::~ScreenEffects() {
    destroyTargets();
    for (VkPipeline p : {m_ssao, m_blur, m_apply, m_taa})
        if (p) vkDestroyPipeline(m_device, p, nullptr);
    vkDestroySampler(m_device, m_sampler, nullptr);
    vkDestroyPipelineLayout(m_device, m_layout, nullptr);
    vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
}

void ScreenEffects::createApplyPipeline(VkSampleCountFlagBits samples) {
    if (m_apply) vkDestroyPipeline(m_device, m_apply, nullptr); // GPU bezczynne (resize)
    vk::GraphicsPipelineDesc desc;
    desc.vertexSpirv = kSpv_post_vert;
    desc.fragmentSpirv = kSpv_ssao_apply_frag;
    desc.layout = m_layout;
    desc.cullMode = VK_CULL_MODE_NONE;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.colorFormat = m_renderer.sceneColorFormat();
    desc.depthFormat = m_renderer.depthFormat();
    desc.samples = samples;
    desc.multiplyBlend = true;
    m_apply = vk::createGraphicsPipeline(m_device, desc);
}

ScreenEffects::Target ScreenEffects::createTarget(VkFormat format, VkImageUsageFlags usage) {
    return createTarget(format, usage, m_extent);
}

ScreenEffects::Target ScreenEffects::createTarget(VkFormat format, VkImageUsageFlags usage, VkExtent2D extent) {
    Target t;
    const VkImageCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {extent.width, extent.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateImage(m_renderer.context().allocator(), &info, &alloc, &t.image, &t.allocation, nullptr));
    const VkImageViewCreateInfo view{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = t.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    KAPUT_VK_CHECK(vkCreateImageView(m_device, &view, nullptr, &t.view));
    return t;
}

void ScreenEffects::destroyTarget(Target& t) {
    if (t.view) vkDestroyImageView(m_device, t.view, nullptr);
    if (t.image) vmaDestroyImage(m_renderer.context().allocator(), t.image, t.allocation);
    t = {};
}

void ScreenEffects::destroyTargets() {
    if (m_pool) vkDestroyDescriptorPool(m_device, m_pool, nullptr);
    m_pool = VK_NULL_HANDLE;
    m_blurSet = m_applySet = VK_NULL_HANDLE;
    m_taaSets = {};
    destroyTarget(m_aoRaw);
    destroyTarget(m_ao);
    destroyTarget(m_velocity);
    destroyTarget(m_output);
    for (auto& h : m_history) destroyTarget(h);
    m_targetsInitialized = false;
    m_historyValid = false;
}

VkDescriptorSet ScreenEffects::allocSet(VkImageView a, VkImageView b, VkImageView c) {
    const VkDescriptorSetAllocateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                           .descriptorPool = m_pool,
                                           .descriptorSetCount = 1,
                                           .pSetLayouts = &m_setLayout};
    VkDescriptorSet set = VK_NULL_HANDLE;
    KAPUT_VK_CHECK(vkAllocateDescriptorSets(m_device, &info, &set));
    const VkDescriptorImageInfo images[] = {{m_sampler, a, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                            {m_sampler, b ? b : a, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                            {m_sampler, c ? c : a, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[3];
    for (std::uint32_t i = 0; i < 3; ++i)
        writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstSet = set,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     .pImageInfo = &images[i]};
    vkUpdateDescriptorSets(m_device, 3, writes, 0, nullptr);
    return set;
}

void ScreenEffects::resize(VkExtent2D extent, VkExtent2D output, VkImage hdrImage, VkImageView hdrView,
                           VkSampleCountFlagBits samples) {
    destroyTargets();
    m_extent = extent;
    m_outputExtent = output;
    m_hdrImage = hdrImage;
    m_hdrView = hdrView;
    m_aoRaw = createTarget(kAoFormat, 0);
    m_ao = createTarget(kAoFormat, 0);
    m_velocity = createTarget(kVelocityFormat, 0);
    for (auto& h : m_history) h = createTarget(kHistoryFormat, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, output);
    if (output.width != extent.width || output.height != extent.height)
        m_output = createTarget(kHistoryFormat, VK_IMAGE_USAGE_TRANSFER_DST_BIT, output);
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 12};
    const VkDescriptorPoolCreateInfo poolInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .maxSets = 4,
                                              .poolSizeCount = 1,
                                              .pPoolSizes = &size};
    KAPUT_VK_CHECK(vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_pool));
    m_blurSet = allocSet(m_aoRaw.view, nullptr);
    m_applySet = allocSet(m_ao.view, nullptr);
    m_taaSets[0] = allocSet(hdrView, m_history[1].view, m_velocity.view);
    m_taaSets[1] = allocSet(hdrView, m_history[0].view, m_velocity.view);
    createApplyPipeline(samples);
}

glm::vec2 ScreenEffects::jitter(std::uint64_t frame) {
    const auto i = static_cast<std::uint32_t>(frame % 8) + 1;
    return {halton(i, 2) - 0.5f, halton(i, 3) - 0.5f};
}

void ScreenEffects::initTargets(VkCommandBuffer cmd) {
    if (m_targetsInitialized) return;
    // Pierwsze uzycie: wszystkie obrazy w stan "do odczytu" (deskryptory zawsze wskazuja poprawny uklad).
    const auto toReadInit = [](VkImage image) {
        return barrier(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    };
    VkImageMemoryBarrier2 init[6] = {
        barrier(m_aoRaw.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
        barrier(m_ao.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
        barrier(m_history[0].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
        barrier(m_history[1].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)};
    std::uint32_t count = 4;
    init[count++] = toReadInit(m_velocity.image);
    if (m_output.image) init[count++] = toReadInit(m_output.image);
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = count, .pImageMemoryBarriers = init};
    vkCmdPipelineBarrier2(cmd, &dep);
    m_targetsInitialized = true;
}

void ScreenEffects::computeAo(VkCommandBuffer cmd, VkDescriptorSet frameSet, std::uint64_t frame, int samples,
                              float radius, float strength) {
    if (!m_pool) return;
    initTargets(cmd);
    Push push;
    push.a = glm::vec4(static_cast<float>(frame % 64), radius, strength, static_cast<float>(std::clamp(samples, 1, 16)));

    // 1. AO surowe (z szumem).
    submitBarriers(cmd, {toTarget(m_aoRaw.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)});
    beginTargetPass(cmd, m_aoRaw.view, m_extent);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_ssao);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);

    // 2. Rozmycie z zachowaniem krawedzi.
    submitBarriers(cmd, {toRead(m_aoRaw.image), toTarget(m_ao.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)});
    beginTargetPass(cmd, m_ao.view, m_extent);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_blur);
    const VkDescriptorSet sets[] = {frameSet, m_blurSet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
    submitBarriers(cmd, {toRead(m_ao.image)});
}

void ScreenEffects::applyAo(VkCommandBuffer cmd, VkDescriptorSet frameSet) {
    if (!m_apply || !m_targetsInitialized) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_apply);
    const VkDescriptorSet sets[] = {frameSet, m_applySet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void ScreenEffects::temporalResolve(VkCommandBuffer cmd, VkDescriptorSet frameSet) {
    if (!m_pool) return;
    initTargets(cmd);
    m_historyIndex ^= 1u;
    const Target& out = m_history[m_historyIndex];
    Push push;
    push.a = glm::vec4(m_historyValid ? 0.0f : 1.0f, 0.1f, m_velocityValid ? 1.0f : 0.0f, upscaling() ? 1.0f : 0.0f);
    push.b = glm::vec4(static_cast<float>(m_outputExtent.width), static_cast<float>(m_outputExtent.height),
                       1.0f / static_cast<float>(m_outputExtent.width), 1.0f / static_cast<float>(m_outputExtent.height));
    m_velocityValid = false;
    const VkImage target = m_output.image ? m_output.image : m_hdrImage;

    submitBarriers(cmd, {toTarget(out.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)});
    beginTargetPass(cmd, out.view, m_outputExtent);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_taa);
    const VkDescriptorSet sets[] = {frameSet, m_taaSets[m_historyIndex]};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);

    // Wynik -> wejscie postprocesu (obraz HDR albo obraz wyniku upscalingu); historia zostaje na nastepna klatke.
    submitBarriers(cmd, {barrier(out.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT),
                         barrier(target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                 VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)});
    const VkImageCopy region{.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                             .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                             .extent = {m_outputExtent.width, m_outputExtent.height, 1}};
    vkCmdCopyImage(cmd, out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &region);
    submitBarriers(cmd, {barrier(out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                         barrier(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)});
    m_historyValid = true;
}

void ScreenEffects::beginVelocityPass(VkCommandBuffer cmd) {
    if (!m_pool) return;
    initTargets(cmd);
    submitBarriers(cmd, {toTarget(m_velocity.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)});
    VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_velocity.view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    color.clearValue.color = {{100.0f, 100.0f, 0.0f, 0.0f}}; // brak ruchu obiektu - TAA liczy ruch kamery
    const VkRenderingInfo info{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{0, 0}, m_extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
    };
    vkCmdBeginRendering(cmd, &info);
    // Jak w przebiegu sceny: ujemna wysokosc viewportu (Y w gore).
    const VkViewport viewport{0.0f, static_cast<float>(m_extent.height), static_cast<float>(m_extent.width),
                              -static_cast<float>(m_extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, m_extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

void ScreenEffects::endVelocityPass(VkCommandBuffer cmd) {
    if (!m_pool) return;
    vkCmdEndRendering(cmd);
    submitBarriers(cmd, {toRead(m_velocity.image)});
    m_velocityValid = true;
}

void ScreenEffects::scaleWithoutTaa(VkCommandBuffer cmd) {
    if (!m_output.image) return;
    initTargets(cmd);
    m_velocityValid = false;
    submitBarriers(cmd, {barrier(m_hdrImage, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_BLIT_BIT,
                                 VK_ACCESS_2_TRANSFER_READ_BIT),
                         barrier(m_output.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                 VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)});
    const VkImageBlit blit{.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           .srcOffsets = {{0, 0, 0}, {static_cast<std::int32_t>(m_extent.width), static_cast<std::int32_t>(m_extent.height), 1}},
                           .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           .dstOffsets = {{0, 0, 0}, {static_cast<std::int32_t>(m_outputExtent.width), static_cast<std::int32_t>(m_outputExtent.height), 1}}};
    vkCmdBlitImage(cmd, m_hdrImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_output.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &blit, VK_FILTER_LINEAR);
    submitBarriers(cmd, {barrier(m_hdrImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                         barrier(m_output.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)});
}

} // namespace kaput
