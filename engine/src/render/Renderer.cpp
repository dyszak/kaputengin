#include "kaput/render/Renderer.h"

#include "kaput/core/Log.h"
#include "kaput/platform/Window.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace kaput {
namespace {

VkFormat pickDepthFormat(VkPhysicalDevice pd) {
    for (VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT}) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(pd, f, &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) return f;
    }
    throw std::runtime_error("No supported depth format");
}

VkImageMemoryBarrier2 imageBarrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout oldLayout,
                                   VkImageLayout newLayout, VkPipelineStageFlags2 srcStage,
                                   VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                                   VkAccessFlags2 dstAccess) {
    return VkImageMemoryBarrier2{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {aspect, 0, 1, 0, 1},
    };
}

VkFormat pickShadowFormat(VkPhysicalDevice pd) {
    for (VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(pd, f, &props);
        const VkFormatFeatureFlags need =
            VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((props.optimalTilingFeatures & need) == need) return f;
    }
    throw std::runtime_error("No depth format usable for shadow maps");
}

VkSampleCountFlagBits pickSamples(VkSampleCountFlags supported, int requested) {
    for (int n : {8, 4, 2}) {
        if (requested >= n && (supported & static_cast<VkSampleCountFlags>(n))) return static_cast<VkSampleCountFlagBits>(n);
    }
    return VK_SAMPLE_COUNT_1_BIT;
}

} // namespace

Renderer::Renderer(Window& window, const RendererDesc& desc) : m_window(window) {
    m_context = std::make_unique<vk::Context>(
        window.handle(), vk::ContextDesc{.appName = "kaputengin", .enableValidation = desc.enableValidation});
    m_swapchain = std::make_unique<vk::Swapchain>(*m_context, window.framebufferSize(), desc.vsync);
    m_depthFormat = pickDepthFormat(m_context->physicalDevice());
    m_requestedMsaa = desc.msaa;
    m_samples = pickSamples(m_context->msaaCounts(), desc.msaa);
    createFrames();
    createSwapchainResources();
    createShadowMap(std::max<std::uint32_t>(desc.shadowMapSize, 256));

    const float anisotropy = std::min(m_context->maxAnisotropy(), 8.0f);
    const VkSamplerCreateInfo samplerInfo{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .anisotropyEnable = anisotropy > 1.0f ? VK_TRUE : VK_FALSE,
        .maxAnisotropy = std::max(anisotropy, 1.0f),
        .maxLod = VK_LOD_CLAMP_NONE,
    };
    KAPUT_VK_CHECK(vkCreateSampler(m_context->device(), &samplerInfo, nullptr, &m_sampler));
}

Renderer::~Renderer() {
    VkDevice dev = m_context->device();
    vkDeviceWaitIdle(dev);

    for (auto& u : m_pendingUploads) vmaDestroyBuffer(m_context->allocator(), u.staging.buffer, u.staging.allocation);
    m_pendingUploads.clear();
    for (auto& u : m_pendingImages) vmaDestroyBuffer(m_context->allocator(), u.staging.buffer, u.staging.allocation);
    m_pendingImages.clear();
    flushDeletions(true);
    vkDestroySampler(dev, m_sampler, nullptr);
    vkDestroySampler(dev, m_shadowSampler, nullptr);
    for (VkImageView v : m_shadowLayerViews) vkDestroyImageView(dev, v, nullptr);
    vkDestroyImageView(dev, m_shadowArrayView, nullptr);
    vmaDestroyImage(m_context->allocator(), m_shadowImage, m_shadowAllocation);

    destroySwapchainResources();
    for (auto& f : m_frames) {
        vkDestroySemaphore(dev, f.imageAvailable, nullptr);
        vkDestroyFence(dev, f.fence, nullptr);
        vkDestroyCommandPool(dev, f.pool, nullptr);
        vmaDestroyBuffer(m_context->allocator(), f.uniforms.buffer, f.uniforms.allocation);
    }
    vkDestroyDescriptorPool(dev, m_descriptorPool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_frameSetLayout, nullptr);
    m_swapchain.reset();
    m_context.reset();
}

void Renderer::createFrames() {
    VkDevice dev = m_context->device();

    // Uklad descriptor setu klatki: jeden uniform buffer widoczny w vertex i fragment shaderze.
    // Binding 1: mapa cieni (sampler2DArrayShadow), zapisywana w createShadowMap.
    const VkDescriptorSetLayoutBinding bindings[] = {
        {.binding = 0,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
        {.binding = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    const VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = bindings,
    };
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(dev, &layoutInfo, nullptr, &m_frameSetLayout));

    const VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFramesInFlight},
                                              {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFramesInFlight}};
    const VkDescriptorPoolCreateInfo descPoolInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = kFramesInFlight,
        .poolSizeCount = 2,
        .pPoolSizes = poolSizes,
    };
    KAPUT_VK_CHECK(vkCreateDescriptorPool(dev, &descPoolInfo, nullptr, &m_descriptorPool));

    for (auto& f : m_frames) {
        const VkBufferCreateInfo bufferInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                            .size = sizeof(FrameUniforms),
                                            .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO;
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo mapped{};
        KAPUT_VK_CHECK(vmaCreateBuffer(m_context->allocator(), &bufferInfo, &alloc, &f.uniforms.buffer,
                                       &f.uniforms.allocation, &mapped));
        f.uniforms.size = sizeof(FrameUniforms);
        f.uniformsMapped = mapped.pMappedData;

        const VkDescriptorSetAllocateInfo setInfo{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = m_descriptorPool,
            .descriptorSetCount = 1,
            .pSetLayouts = &m_frameSetLayout,
        };
        KAPUT_VK_CHECK(vkAllocateDescriptorSets(dev, &setInfo, &f.frameSet));
        const VkDescriptorBufferInfo bufferDesc{f.uniforms.buffer, 0, sizeof(FrameUniforms)};
        const VkWriteDescriptorSet write{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = f.frameSet,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .pBufferInfo = &bufferDesc,
        };
        vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    }

    for (auto& f : m_frames) {
        const VkCommandPoolCreateInfo poolInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
            .queueFamilyIndex = m_context->queueFamily(),
        };
        KAPUT_VK_CHECK(vkCreateCommandPool(dev, &poolInfo, nullptr, &f.pool));

        const VkCommandBufferAllocateInfo allocInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = f.pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        KAPUT_VK_CHECK(vkAllocateCommandBuffers(dev, &allocInfo, &f.cmd));

        const VkFenceCreateInfo fenceInfo{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
                                          .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        KAPUT_VK_CHECK(vkCreateFence(dev, &fenceInfo, nullptr, &f.fence));

        const VkSemaphoreCreateInfo semInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        KAPUT_VK_CHECK(vkCreateSemaphore(dev, &semInfo, nullptr, &f.imageAvailable));
    }
}

void Renderer::createSwapchainResources() {
    VkDevice dev = m_context->device();
    const VkExtent2D extent = m_swapchain->extent();

    const VkImageCreateInfo imageInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = m_depthFormat,
        .extent = {extent.width, extent.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = m_samples,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    allocInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    KAPUT_VK_CHECK(
        vmaCreateImage(m_context->allocator(), &imageInfo, &allocInfo, &m_depthImage, &m_depthAllocation, nullptr));

    const VkImageViewCreateInfo viewInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = m_depthImage,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = m_depthFormat,
        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1},
    };
    KAPUT_VK_CHECK(vkCreateImageView(dev, &viewInfo, nullptr, &m_depthView));

    if (m_samples != VK_SAMPLE_COUNT_1_BIT) {
        VkImageCreateInfo colorInfo = imageInfo;
        colorInfo.format = m_swapchain->format();
        colorInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
        KAPUT_VK_CHECK(vmaCreateImage(m_context->allocator(), &colorInfo, &allocInfo, &m_msaaImage,
                                      &m_msaaAllocation, nullptr));
        VkImageViewCreateInfo colorView = viewInfo;
        colorView.image = m_msaaImage;
        colorView.format = colorInfo.format;
        colorView.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        KAPUT_VK_CHECK(vkCreateImageView(dev, &colorView, nullptr, &m_msaaView));
    }

    m_renderFinished.resize(m_swapchain->imageCount());
    const VkSemaphoreCreateInfo semInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto& s : m_renderFinished) KAPUT_VK_CHECK(vkCreateSemaphore(dev, &semInfo, nullptr, &s));
}

void Renderer::destroySwapchainResources() {
    VkDevice dev = m_context->device();
    for (auto s : m_renderFinished) vkDestroySemaphore(dev, s, nullptr);
    m_renderFinished.clear();
    if (m_depthView) vkDestroyImageView(dev, m_depthView, nullptr);
    if (m_depthImage) vmaDestroyImage(m_context->allocator(), m_depthImage, m_depthAllocation);
    m_depthView = VK_NULL_HANDLE;
    m_depthImage = VK_NULL_HANDLE;
    m_depthAllocation = nullptr;
    if (m_msaaView) vkDestroyImageView(dev, m_msaaView, nullptr);
    if (m_msaaImage) vmaDestroyImage(m_context->allocator(), m_msaaImage, m_msaaAllocation);
    m_msaaView = VK_NULL_HANDLE;
    m_msaaImage = VK_NULL_HANDLE;
    m_msaaAllocation = nullptr;
}

int Renderer::maxMsaa() const { return static_cast<int>(pickSamples(m_context->msaaCounts(), 8)); }

void Renderer::createShadowMap(std::uint32_t size) {
    VkDevice dev = m_context->device();
    m_shadowFormat = pickShadowFormat(m_context->physicalDevice());
    m_shadowSize = size;
    const VkImageCreateInfo imageInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = m_shadowFormat,
        .extent = {size, size, 1},
        .mipLevels = 1,
        .arrayLayers = kShadowCascades,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    allocInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    KAPUT_VK_CHECK(
        vmaCreateImage(m_context->allocator(), &imageInfo, &allocInfo, &m_shadowImage, &m_shadowAllocation, nullptr));
    VkImageViewCreateInfo viewInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = m_shadowImage,
        .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        .format = m_shadowFormat,
        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, kShadowCascades},
    };
    KAPUT_VK_CHECK(vkCreateImageView(dev, &viewInfo, nullptr, &m_shadowArrayView));
    for (std::uint32_t i = 0; i < kShadowCascades; ++i) {
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1};
        KAPUT_VK_CHECK(vkCreateImageView(dev, &viewInfo, nullptr, &m_shadowLayerViews[i]));
    }

    // Porownanie sprzetowe + PCF z filtrowaniem liniowym. Reverse-Z: oswietlone, gdy glebia >= zapisanej;
    // poza mapa "zapisane" 0 (nieskonczenie daleko) = oswietlone.
    const VkSamplerCreateInfo samplerInfo{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .compareEnable = VK_TRUE,
        .compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL,
        .maxLod = 0.0f,
        .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
    };
    KAPUT_VK_CHECK(vkCreateSampler(dev, &samplerInfo, nullptr, &m_shadowSampler));

    for (auto& f : m_frames) {
        const VkDescriptorImageInfo imageDesc{m_shadowSampler, m_shadowArrayView,
                                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet write{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = f.frameSet,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &imageDesc,
        };
        vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    }
    m_shadowInitialized = false;
}

bool Renderer::recreateSwapchain() {
    const glm::ivec2 size = m_window.framebufferSize();
    if (size.x <= 0 || size.y <= 0) return false;
    vkDeviceWaitIdle(m_context->device());
    destroySwapchainResources();
    m_swapchain->recreate(size);
    createSwapchainResources();
    m_swapchainDirty = false;
    return true;
}

FrameContext* Renderer::beginFrame() {
    if (m_inFrame) throw std::logic_error("Renderer::beginFrame called twice");
    if (m_simulateDeviceLost) {
        m_simulateDeviceLost = false;
        log::error("Symulacja utraty urzadzenia GPU (VK_ERROR_DEVICE_LOST)");
        throw vk::DeviceLostError("simulated VK_ERROR_DEVICE_LOST");
    }

    const glm::ivec2 size = m_window.framebufferSize();
    if (size.x <= 0 || size.y <= 0) return nullptr;
    const VkSampleCountFlagBits wantSamples = pickSamples(m_context->msaaCounts(), m_requestedMsaa);
    if (wantSamples != m_samples) {
        vkDeviceWaitIdle(m_context->device());
        destroySwapchainResources();
        m_samples = wantSamples;
        createSwapchainResources();
        log::info("MSAA: {}x", static_cast<int>(m_samples));
    }
    const VkExtent2D extent = m_swapchain->extent();
    if (m_swapchainDirty || static_cast<std::uint32_t>(size.x) != extent.width ||
        static_cast<std::uint32_t>(size.y) != extent.height) {
        if (!recreateSwapchain()) return nullptr;
    }

    VkDevice dev = m_context->device();
    const std::uint64_t frameNumber = m_frameNumber + 1;
    Frame& frame = m_frames[frameNumber % kFramesInFlight];
    KAPUT_VK_CHECK(vkWaitForFences(dev, 1, &frame.fence, VK_TRUE, UINT64_MAX));
    m_frameNumber = frameNumber;
    flushDeletions(false);

    const VkResult acquire = vkAcquireNextImageKHR(dev, m_swapchain->handle(), UINT64_MAX, frame.imageAvailable,
                                                   VK_NULL_HANDLE, &m_imageIndex);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        m_swapchainDirty = true;
        return nullptr;
    }
    if (acquire == VK_SUBOPTIMAL_KHR) {
        m_swapchainDirty = true; // dokonczymy te klatke, odtworzymy przy nastepnej
    } else if (acquire != VK_SUCCESS) {
        vk::fail(acquire, "vkAcquireNextImageKHR", __FILE__, __LINE__);
    }

    KAPUT_VK_CHECK(vkResetFences(dev, 1, &frame.fence));
    KAPUT_VK_CHECK(vkResetCommandPool(dev, frame.pool, 0));

    const VkCommandBufferBeginInfo beginInfo{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                             .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    KAPUT_VK_CHECK(vkBeginCommandBuffer(frame.cmd, &beginInfo));

    recordUploads(frame.cmd);

    const VkImageAspectFlags depthAspect =
        m_depthFormat == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT
                                              : (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    const VkPipelineStageFlags2 depthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    VkImageMemoryBarrier2 barriers[4] = {
        imageBarrier(m_swapchain->image(m_imageIndex), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        imageBarrier(m_depthImage, depthAspect, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, depthStages,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthStages,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
    };
    std::uint32_t barrierCount = 2;
    if (m_msaaImage) {
        barriers[barrierCount++] =
            imageBarrier(m_msaaImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                         VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
    if (!m_shadowInitialized) { // mapa cieni zawsze w SHADER_READ_ONLY poza przebiegiem cieni
        VkImageMemoryBarrier2 b = imageBarrier(m_shadowImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                               VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.subresourceRange.layerCount = kShadowCascades;
        barriers[barrierCount++] = b;
        m_shadowInitialized = true;
    }
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .imageMemoryBarrierCount = barrierCount,
                                      .pImageMemoryBarriers = barriers};
    vkCmdPipelineBarrier2(frame.cmd, &dependency);

    m_current = {frame.cmd, m_swapchain->extent(), m_frameNumber};
    m_pass = Pass::None;
    m_mainDone = false;
    m_shadowWritten = false;
    m_inFrame = true;
    return &m_current;
}

void Renderer::beginShadowPass(std::uint32_t cascade) {
    if (!m_inFrame || m_mainDone || m_pass != Pass::None || cascade >= kShadowCascades)
        throw std::logic_error("Renderer::beginShadowPass: zla kolejnosc przebiegow");
    VkCommandBuffer cmd = m_current.cmd;
    const VkPipelineStageFlags2 depthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    if (!m_shadowWritten) {
        VkImageMemoryBarrier2 b = imageBarrier(
            m_shadowImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, depthStages,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        b.subresourceRange.layerCount = kShadowCascades;
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                   .imageMemoryBarrierCount = 1,
                                   .pImageMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cmd, &dep);
        m_shadowWritten = true;
    }
    VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_shadowLayerViews[cascade],
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    depth.clearValue.depthStencil = {0.0f, 0}; // reverse-Z
    const VkRenderingInfo info{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{0, 0}, {m_shadowSize, m_shadowSize}},
        .layerCount = 1,
        .pDepthAttachment = &depth,
    };
    vkCmdBeginRendering(cmd, &info);
    const auto size = static_cast<float>(m_shadowSize);
    const VkViewport viewport{0.0f, 0.0f, size, size, 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {m_shadowSize, m_shadowSize}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    m_pass = Pass::Shadow;
}

void Renderer::endShadowPass() {
    if (m_pass != Pass::Shadow) return;
    vkCmdEndRendering(m_current.cmd);
    m_pass = Pass::None;
}

void Renderer::beginMainPass() {
    if (!m_inFrame || m_mainDone) return;
    endShadowPass();
    VkCommandBuffer cmd = m_current.cmd;
    if (m_shadowWritten) {
        VkImageMemoryBarrier2 b = imageBarrier(
            m_shadowImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.subresourceRange.layerCount = kShadowCascades;
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                   .imageMemoryBarrierCount = 1,
                                   .pImageMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    const VkExtent2D ext = m_swapchain->extent();
    VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_swapchain->view(m_imageIndex),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    if (m_msaaView) { // MSAA: rysujemy do obrazu wieloprobkowego, usrednienie trafia do swapchaina
        color.imageView = m_msaaView;
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = m_swapchain->view(m_imageIndex);
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    color.clearValue.color = {{m_clearColor.r, m_clearColor.g, m_clearColor.b, 1.0f}};
    VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_depthView,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    };
    depth.clearValue.depthStencil = {0.0f, 0}; // reverse-Z: 0 = nieskonczenie daleko

    const VkRenderingInfo renderingInfo{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{0, 0}, ext},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
        .pDepthAttachment = &depth,
    };
    vkCmdBeginRendering(cmd, &renderingInfo);

    // Ujemna wysokosc viewportu: Y w gore, jak w OpenGL (core w Vulkan 1.1).
    const VkViewport viewport{0.0f, static_cast<float>(ext.height), static_cast<float>(ext.width),
                              -static_cast<float>(ext.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, ext};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    m_pass = Pass::Main;
    m_mainDone = true;
}

void Renderer::beginOverlayPass() {
    if (!m_inFrame || m_pass == Pass::Overlay) return;
    beginMainPass();
    if (m_pass == Pass::Main) vkCmdEndRendering(m_current.cmd);
    VkCommandBuffer cmd = m_current.cmd;
    const VkExtent2D ext = m_swapchain->extent();
    // Wynik sceny (zapisany albo rozwiazany z MSAA) musi byc widoczny przed dalszym rysowaniem UI.
    const VkMemoryBarrier2 mem{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
    };
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mem};
    vkCmdPipelineBarrier2(cmd, &dep);
    const VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_swapchain->view(m_imageIndex),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    const VkRenderingInfo renderingInfo{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{0, 0}, ext},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
    };
    vkCmdBeginRendering(cmd, &renderingInfo);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(ext.width), static_cast<float>(ext.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, ext};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    m_pass = Pass::Overlay;
}

void Renderer::endFrame() {
    if (!m_inFrame) return;
    Frame& frame = m_frames[m_frameNumber % kFramesInFlight];

    beginMainPass(); // nic nie narysowano - przynajmniej wyczysc ekran
    endShadowPass();
    if (m_pass == Pass::Main || m_pass == Pass::Overlay) vkCmdEndRendering(frame.cmd);
    m_pass = Pass::None;

    const VkImageMemoryBarrier2 toPresent = imageBarrier(
        m_swapchain->image(m_imageIndex), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .imageMemoryBarrierCount = 1,
                                      .pImageMemoryBarriers = &toPresent};
    vkCmdPipelineBarrier2(frame.cmd, &dependency);
    KAPUT_VK_CHECK(vkEndCommandBuffer(frame.cmd));

    const VkSemaphoreSubmitInfo waitInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                         .semaphore = frame.imageAvailable,
                                         .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT};
    const VkSemaphoreSubmitInfo signalInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                           .semaphore = m_renderFinished[m_imageIndex],
                                           .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    const VkCommandBufferSubmitInfo cmdInfo{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                            .commandBuffer = frame.cmd};
    const VkSubmitInfo2 submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = 1,
        .pWaitSemaphoreInfos = &waitInfo,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cmdInfo,
        .signalSemaphoreInfoCount = 1,
        .pSignalSemaphoreInfos = &signalInfo,
    };
    KAPUT_VK_CHECK(vkQueueSubmit2(m_context->queue(), 1, &submit, frame.fence));

    const VkSwapchainKHR swapchain = m_swapchain->handle();
    const VkPresentInfoKHR present{
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &m_renderFinished[m_imageIndex],
        .swapchainCount = 1,
        .pSwapchains = &swapchain,
        .pImageIndices = &m_imageIndex,
    };
    const VkResult result = vkQueuePresentKHR(m_context->queue(), &present);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        m_swapchainDirty = true;
    } else if (result != VK_SUCCESS) {
        vk::fail(result, "vkQueuePresentKHR", __FILE__, __LINE__);
    }

    m_inFrame = false;
}

GpuBuffer Renderer::createBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
    VmaAllocator allocator = m_context->allocator();

    // Bufor posredni (staging) w pamieci widocznej dla CPU.
    GpuBuffer staging;
    staging.size = size;
    const VkBufferCreateInfo stagingInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                         .size = size,
                                         .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo stagingAlloc{};
    stagingAlloc.usage = VMA_MEMORY_USAGE_AUTO;
    stagingAlloc.flags =
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo mapped{};
    KAPUT_VK_CHECK(
        vmaCreateBuffer(allocator, &stagingInfo, &stagingAlloc, &staging.buffer, &staging.allocation, &mapped));
    std::memcpy(mapped.pMappedData, data, static_cast<std::size_t>(size));
    KAPUT_VK_CHECK(vmaFlushAllocation(allocator, staging.allocation, 0, size));

    // Bufor docelowy w pamieci GPU.
    GpuBuffer result;
    result.size = size;
    const VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                  .size = size,
                                  .usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateBuffer(allocator, &info, &alloc, &result.buffer, &result.allocation, nullptr));

    m_pendingUploads.push_back({staging, result.buffer, size});
    return result;
}

GpuBuffer Renderer::createMappedBuffer(VkDeviceSize size, VkBufferUsageFlags usage, void** mapped) {
    GpuBuffer result;
    result.size = size;
    const VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo allocInfo{};
    KAPUT_VK_CHECK(vmaCreateBuffer(m_context->allocator(), &info, &alloc, &result.buffer, &result.allocation, &allocInfo));
    if (mapped) *mapped = allocInfo.pMappedData;
    return result;
}

void Renderer::flushMappedBuffer(const GpuBuffer& buffer) {
    if (buffer) vmaFlushAllocation(m_context->allocator(), buffer.allocation, 0, buffer.size);
}

GpuTexture Renderer::createTexture(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
    VmaAllocator allocator = m_context->allocator();
    const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * 4;
    GpuTexture tex;
    tex.width = width;
    tex.height = height;
    tex.mipLevels = 1;
    for (std::uint32_t s = std::max(width, height); s > 1; s /= 2) ++tex.mipLevels;

    GpuBuffer staging;
    staging.size = size;
    const VkBufferCreateInfo stagingInfo{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                         .size = size,
                                         .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo stagingAlloc{};
    stagingAlloc.usage = VMA_MEMORY_USAGE_AUTO;
    stagingAlloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo mapped{};
    KAPUT_VK_CHECK(vmaCreateBuffer(allocator, &stagingInfo, &stagingAlloc, &staging.buffer, &staging.allocation, &mapped));
    std::memcpy(mapped.pMappedData, rgba, static_cast<std::size_t>(size));
    KAPUT_VK_CHECK(vmaFlushAllocation(allocator, staging.allocation, 0, size));

    const VkImageCreateInfo imageInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = {width, height, 1},
        .mipLevels = tex.mipLevels,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateImage(allocator, &imageInfo, &alloc, &tex.image, &tex.allocation, nullptr));
    const VkImageViewCreateInfo viewInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = tex.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, tex.mipLevels, 0, 1},
    };
    KAPUT_VK_CHECK(vkCreateImageView(m_context->device(), &viewInfo, nullptr, &tex.view));
    m_pendingImages.push_back({staging, tex.image, width, height, tex.mipLevels});
    return tex;
}

void Renderer::destroyTexture(GpuTexture& texture) {
    if (!texture) return;
    VkDevice dev = m_context->device();
    VmaAllocator allocator = m_context->allocator();
    const VkImage image = texture.image;
    const VmaAllocation allocation = texture.allocation;
    const VkImageView view = texture.view;
    // Obraz moze jeszcze czekac na wyslanie (utworzony i od razu usuniety) - wtedy wyrzucamy upload.
    std::erase_if(m_pendingImages, [&](PendingImageUpload& u) {
        if (u.image != image) return false;
        destroyBuffer(u.staging);
        return true;
    });
    deferDestroy([dev, allocator, image, allocation, view] {
        vkDestroyImageView(dev, view, nullptr);
        vmaDestroyImage(allocator, image, allocation);
    });
    texture = {};
}

void Renderer::recordUploads(VkCommandBuffer cmd) {
    // Tekstury: kopia do mip 0, kolejne poziomy przez blit (polowienie), na koncu SHADER_READ_ONLY.
    for (auto& u : m_pendingImages) {
        auto barrier = [&](std::uint32_t mip, std::uint32_t count, VkImageLayout from, VkImageLayout to,
                           VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                           VkAccessFlags2 dstAccess) {
            VkImageMemoryBarrier2 b = imageBarrier(u.image, VK_IMAGE_ASPECT_COLOR_BIT, from, to, srcStage, srcAccess,
                                                   dstStage, dstAccess);
            b.subresourceRange.baseMipLevel = mip;
            b.subresourceRange.levelCount = count;
            const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                       .imageMemoryBarrierCount = 1,
                                       .pImageMemoryBarriers = &b};
            vkCmdPipelineBarrier2(cmd, &dep);
        };
        constexpr VkPipelineStageFlags2 kCopy = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        constexpr VkPipelineStageFlags2 kShaders =
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier(0, u.mipLevels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, 0, kCopy, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        const VkBufferImageCopy region{
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {u.width, u.height, 1},
        };
        vkCmdCopyBufferToImage(cmd, u.staging.buffer, u.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        auto w = static_cast<std::int32_t>(u.width), h = static_cast<std::int32_t>(u.height);
        for (std::uint32_t mip = 1; mip < u.mipLevels; ++mip) {
            barrier(mip - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kCopy,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT, kCopy, VK_ACCESS_2_TRANSFER_READ_BIT);
            const std::int32_t nw = std::max(w / 2, 1), nh = std::max(h / 2, 1);
            const VkImageBlit blit{
                .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, 1},
                .srcOffsets = {{0, 0, 0}, {w, h, 1}},
                .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1},
                .dstOffsets = {{0, 0, 0}, {nw, nh, 1}},
            };
            vkCmdBlitImage(cmd, u.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, u.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            barrier(mip - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kCopy,
                    VK_ACCESS_2_TRANSFER_READ_BIT, kShaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            w = nw;
            h = nh;
        }
        barrier(u.mipLevels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                kCopy, VK_ACCESS_2_TRANSFER_WRITE_BIT, kShaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        destroyBuffer(u.staging);
    }
    m_pendingImages.clear();

    if (m_pendingUploads.empty()) return;

    for (auto& u : m_pendingUploads) {
        const VkBufferCopy region{0, 0, u.size};
        vkCmdCopyBuffer(cmd, u.staging.buffer, u.destination, 1, &region);
        destroyBuffer(u.staging);
    }
    m_pendingUploads.clear();

    const VkMemoryBarrier2 barrier{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT,
        .dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT,
    };
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .memoryBarrierCount = 1,
                                      .pMemoryBarriers = &barrier};
    vkCmdPipelineBarrier2(cmd, &dependency);
}

void Renderer::destroyBuffer(GpuBuffer& buffer) {
    if (!buffer) return;
    VmaAllocator allocator = m_context->allocator();
    VkBuffer b = buffer.buffer;
    VmaAllocation a = buffer.allocation;
    deferDestroy([allocator, b, a] { vmaDestroyBuffer(allocator, b, a); });
    buffer = {};
}

void Renderer::deferDestroy(std::function<void()> fn) {
    // Zasob moze byc uzyty najpozniej w klatce m_frameNumber + 1 (nastepnej lub biezacej).
    m_deletions.push_back({m_frameNumber + 1, std::move(fn)});
}

void Renderer::flushDeletions(bool all) {
    // Na poczatku klatki F (po czekaniu na jej fence) wszystkie klatki <= F - kFramesInFlight sa zakonczone.
    while (!m_deletions.empty() && (all || m_deletions.front().frame + kFramesInFlight <= m_frameNumber)) {
        m_deletions.front().fn();
        m_deletions.pop_front();
    }
}

void Renderer::waitIdle() { vkDeviceWaitIdle(m_context->device()); }

void Renderer::setFrameUniforms(const FrameUniforms& uniforms) {
    // Bezpieczne: fence tej klatki zostal juz odczekany w beginFrame, GPU nie czyta tego bufora.
    Frame& frame = m_frames[m_frameNumber % kFramesInFlight];
    std::memcpy(frame.uniformsMapped, &uniforms, sizeof(FrameUniforms));
    vmaFlushAllocation(m_context->allocator(), frame.uniforms.allocation, 0, sizeof(FrameUniforms));
}

VkDescriptorSet Renderer::frameSet() const { return m_frames[m_frameNumber % kFramesInFlight].frameSet; }

} // namespace kaput
