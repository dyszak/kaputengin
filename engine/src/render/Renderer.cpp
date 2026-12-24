#include "kaput/render/Renderer.h"

#include "kaput/core/Log.h"
#include "kaput/math/LightClusters.h"
#include "kaput/platform/Window.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <initializer_list>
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
    m_graphics = sanitized(desc.graphics);
    m_requestedMsaa = m_graphics.msaa;
    m_samples = pickSamples(m_context->msaaCounts(), m_graphics.msaa);
    createFrames();
    m_post = std::make_unique<PostProcess>(*this, kSceneColorFormat, m_swapchain->format());
    m_effects = std::make_unique<ScreenEffects>(*this);
    m_skyProbe = std::make_unique<SkyProbe>(*this);
    m_hiz = std::make_unique<DepthPyramid>(*this);
    m_gpuTimer = std::make_unique<GpuTimer>(*m_context, kFramesInFlight);
    writeEnvironmentDescriptors();
    createSwapchainResources();
    createShadowMap();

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
    vkDestroySampler(dev, m_copySampler, nullptr);
    vkDestroySampler(dev, m_depthSampler, nullptr);
    destroyShadowMap();

    destroySwapchainResources();
    m_effects.reset();
    m_hiz.reset();
    m_gpuTimer.reset();
    m_skyProbe.reset();
    m_post.reset();
    for (auto& f : m_frames) {
        vkDestroySemaphore(dev, f.imageAvailable, nullptr);
        vkDestroyFence(dev, f.fence, nullptr);
        vkDestroyCommandPool(dev, f.pool, nullptr);
        vmaDestroyBuffer(m_context->allocator(), f.uniforms.buffer, f.uniforms.allocation);
        for (GpuBuffer* b : {&f.lights, &f.clusters, &f.lightIndices})
            vmaDestroyBuffer(m_context->allocator(), b->buffer, b->allocation);
    }
    vmaDestroyBuffer(m_context->allocator(), m_shadowPages.buffer, m_shadowPages.allocation);
    vkDestroyDescriptorPool(dev, m_descriptorPool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_frameSetLayout, nullptr);
    m_swapchain.reset();
    m_context.reset();
}

void Renderer::createFrames() {
    VkDevice dev = m_context->device();

    // Uklad descriptor setu klatki: jeden uniform buffer widoczny w vertex i fragment shaderze.
    // Binding 1: mapa cieni (sampler2DArrayShadow), zapisywana w createShadowMap.
    // Binding 2-4: swiatla, klastry (offset, liczba) i listy indeksow swiatel (storage buffers).
    // Binding 5-6: kopia koloru i glebi sceny (beginTransparentPass), zapisywane w createSwapchainResources.
    // Binding 7-8: oswietlenie z otoczenia (SkyProbe: odbicia, swiatlo rozproszone).
    // Binding 9: piramida Hi-Z (DepthPyramid), zapisywana w createSwapchainResources.
    // Binding 10: strony wirtualnej mapy cieni (frame.glsl: KaputShadowPages; VirtualShadowMap).
    // Wszystkie widoczne tez w compute (np. niebo do SkyProbe).
    constexpr VkShaderStageFlags kFrameStages =
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    const VkDescriptorSetLayoutBinding bindings[] = {
        {.binding = 0,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 2,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 3,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 4,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 5,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 6,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 7,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 8,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 9,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
        {.binding = 10,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1,
         .stageFlags = kFrameStages},
    };
    const VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 11,
        .pBindings = bindings,
    };
    KAPUT_VK_CHECK(vkCreateDescriptorSetLayout(dev, &layoutInfo, nullptr, &m_frameSetLayout));

    const VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFramesInFlight},
                                              {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFramesInFlight * 6},
                                              {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kFramesInFlight * 4}};
    const VkDescriptorPoolCreateInfo descPoolInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = kFramesInFlight,
        .poolSizeCount = 3,
        .pPoolSizes = poolSizes,
    };
    KAPUT_VK_CHECK(vkCreateDescriptorPool(dev, &descPoolInfo, nullptr, &m_descriptorPool));

    // Samplery kopii sceny: kolor liniowo z mipami (rozmyta refrakcja), glebia bez filtrowania.
    VkSamplerCreateInfo copySampler{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = VK_LOD_CLAMP_NONE,
    };
    KAPUT_VK_CHECK(vkCreateSampler(dev, &copySampler, nullptr, &m_copySampler));
    copySampler.magFilter = VK_FILTER_NEAREST;
    copySampler.minFilter = VK_FILTER_NEAREST;
    copySampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    copySampler.maxLod = 0.0f;
    KAPUT_VK_CHECK(vkCreateSampler(dev, &copySampler, nullptr, &m_depthSampler));

    // Wyzerowany: bez wirtualnych cieni shadery go nie czytaja, ale wiazanie musi byc wazne.
    const std::vector<std::byte> zeros(kShadowPagesBytes, std::byte{0});
    m_shadowPages = createBuffer(zeros.data(), zeros.size(),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);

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

        // Swiatla: stala pojemnosc (bez realokacji w trakcie gry); klastry wyzerowane = brak swiatel.
        constexpr VkDeviceSize clusterBytes =
            sizeof(glm::uvec2) * kClusterTilesX * kClusterTilesY * kClusterSlices;
        f.lights = createMappedBuffer(sizeof(GpuLight) * kMaxLights, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &f.lightsMapped);
        f.clusters = createMappedBuffer(clusterBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &f.clustersMapped);
        f.lightIndices = createMappedBuffer(sizeof(std::uint32_t) * kMaxLightIndices, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                            &f.indicesMapped);
        std::memset(f.clustersMapped, 0, clusterBytes);
        flushMappedBuffer(f.clusters);
        const VkDescriptorBufferInfo storage[] = {{f.lights.buffer, 0, VK_WHOLE_SIZE},
                                                  {f.clusters.buffer, 0, VK_WHOLE_SIZE},
                                                  {f.lightIndices.buffer, 0, VK_WHOLE_SIZE},
                                                  {m_shadowPages.buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet writes[4];
        for (std::uint32_t i = 0; i < 4; ++i) {
            writes[i] = VkWriteDescriptorSet{
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = f.frameSet,
                .dstBinding = i < 3 ? 2 + i : 10,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &storage[i],
            };
        }
        vkUpdateDescriptorSets(dev, 4, writes, 0, nullptr);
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
    const VkExtent2D window = m_swapchain->extent();
    m_appliedScale = m_graphics.renderScale;
    m_sceneExtent = {std::max(1u, static_cast<std::uint32_t>(std::lround(window.width * m_appliedScale))),
                     std::max(1u, static_cast<std::uint32_t>(std::lround(window.height * m_appliedScale)))};
    const VkExtent2D extent = m_sceneExtent;

    const VkImageCreateInfo imageInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = m_depthFormat,
        .extent = {extent.width, extent.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = m_samples,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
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

    // Wynik sceny w HDR (RGBA16F, jedna probka) - czytany przez postprocess.
    VkImageCreateInfo hdrInfo = imageInfo;
    hdrInfo.format = kSceneColorFormat;
    hdrInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    hdrInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT; // TAA kopiuje wynik z powrotem
    KAPUT_VK_CHECK(vmaCreateImage(m_context->allocator(), &hdrInfo, &allocInfo, &m_hdrImage, &m_hdrAllocation, nullptr));
    VkImageViewCreateInfo hdrView = viewInfo;
    hdrView.image = m_hdrImage;
    hdrView.format = kSceneColorFormat;
    hdrView.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    KAPUT_VK_CHECK(vkCreateImageView(dev, &hdrView, nullptr, &m_hdrView));
    // Upscaling TAA: wynik TAA (i postprocess) w rozdzielczosci okna; bez niego - w rozdzielczosci sceny.
    m_appliedUpscale = wantsUpscale();
    m_effects->resize(m_sceneExtent, m_appliedUpscale ? window : m_sceneExtent, m_hdrImage, m_hdrView, m_samples);
    m_post->resize(m_effects->outputView(), m_effects->outputExtent());

    // Kopie sceny dla przezroczystych: kolor z mipami (rozmycie przez LOD) i glebia (jedna probka).
    m_sceneCopyMips = 1;
    for (std::uint32_t m = std::max(extent.width, extent.height); m > 1 && m_sceneCopyMips < 6; m /= 2) ++m_sceneCopyMips;
    VkImageCreateInfo copyInfo = hdrInfo;
    copyInfo.mipLevels = m_sceneCopyMips;
    copyInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    KAPUT_VK_CHECK(vmaCreateImage(m_context->allocator(), &copyInfo, &allocInfo, &m_sceneCopyImage,
                                  &m_sceneCopyAllocation, nullptr));
    VkImageViewCreateInfo copyView = hdrView;
    copyView.image = m_sceneCopyImage;
    copyView.subresourceRange.levelCount = m_sceneCopyMips;
    KAPUT_VK_CHECK(vkCreateImageView(dev, &copyView, nullptr, &m_sceneCopyView));
    VkImageCreateInfo depthCopyInfo = imageInfo;
    depthCopyInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    depthCopyInfo.usage =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    KAPUT_VK_CHECK(vmaCreateImage(m_context->allocator(), &depthCopyInfo, &allocInfo, &m_depthCopyImage,
                                  &m_depthCopyAllocation, nullptr));
    VkImageViewCreateInfo depthCopyView = viewInfo;
    depthCopyView.image = m_depthCopyImage;
    KAPUT_VK_CHECK(vkCreateImageView(dev, &depthCopyView, nullptr, &m_depthCopyView));
    m_copiesInitialized = false;
    m_hiz->resize(m_sceneExtent, m_depthCopyView, m_depthSampler);
    m_hizBuiltFrame = kNoFrame;
    for (auto& f : m_frames) {
        const VkDescriptorImageInfo images[] = {
            {m_copySampler, m_sceneCopyView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {m_depthSampler, m_depthCopyView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {m_hiz->sampler(), m_hiz->view(), VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet writes[3];
        for (std::uint32_t i = 0; i < 3; ++i) {
            writes[i] = VkWriteDescriptorSet{
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = f.frameSet,
                .dstBinding = i < 2 ? 5 + i : 9,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &images[i],
            };
        }
        vkUpdateDescriptorSets(dev, 3, writes, 0, nullptr);
    }

    if (m_samples != VK_SAMPLE_COUNT_1_BIT) {
        VkImageCreateInfo colorInfo = imageInfo;
        colorInfo.format = kSceneColorFormat;
        colorInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; // zachowany miedzy przebiegami (beginTransparentPass)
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
    if (m_effects) m_effects->destroyTargets();
    if (m_hiz) m_hiz->destroyTargets();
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
    if (m_hdrView) vkDestroyImageView(dev, m_hdrView, nullptr);
    if (m_hdrImage) vmaDestroyImage(m_context->allocator(), m_hdrImage, m_hdrAllocation);
    m_hdrView = VK_NULL_HANDLE;
    m_hdrImage = VK_NULL_HANDLE;
    m_hdrAllocation = nullptr;
    if (m_sceneCopyView) vkDestroyImageView(dev, m_sceneCopyView, nullptr);
    if (m_sceneCopyImage) vmaDestroyImage(m_context->allocator(), m_sceneCopyImage, m_sceneCopyAllocation);
    m_sceneCopyView = VK_NULL_HANDLE;
    m_sceneCopyImage = VK_NULL_HANDLE;
    m_sceneCopyAllocation = nullptr;
    if (m_depthCopyView) vkDestroyImageView(dev, m_depthCopyView, nullptr);
    if (m_depthCopyImage) vmaDestroyImage(m_context->allocator(), m_depthCopyImage, m_depthCopyAllocation);
    m_depthCopyView = VK_NULL_HANDLE;
    m_depthCopyImage = VK_NULL_HANDLE;
    m_depthCopyAllocation = nullptr;
}

void Renderer::setMsaa(int samples) {
    GraphicsSettings g = m_graphics;
    g.msaa = samples;
    g.quality = GraphicsQuality::Custom;
    setGraphics(g);
}

void Renderer::setGraphics(const GraphicsSettings& settings) {
    m_graphics = sanitized(settings);
    m_requestedMsaa = m_graphics.msaa;
}

void Renderer::setLights(std::span<const GpuLight> lights, const LightClusterGrid& clusters) {
    Frame& frame = m_frames[m_frameNumber % kFramesInFlight];
    const std::size_t count = std::min<std::size_t>(lights.size(), kMaxLights);
    if (count) {
        std::memcpy(frame.lightsMapped, lights.data(), count * sizeof(GpuLight));
        flushMappedBuffer(frame.lights);
    }
    const std::size_t cells = std::min<std::size_t>(clusters.cells.size(), kClusterTilesX * kClusterTilesY * kClusterSlices);
    if (cells) {
        std::memcpy(frame.clustersMapped, clusters.cells.data(), cells * sizeof(glm::uvec2));
        flushMappedBuffer(frame.clusters);
    }
    const std::size_t indices = std::min<std::size_t>(clusters.indices.size(), kMaxLightIndices);
    if (indices) {
        std::memcpy(frame.indicesMapped, clusters.indices.data(), indices * sizeof(std::uint32_t));
        flushMappedBuffer(frame.lightIndices);
    }
}

void Renderer::destroyShadowMap() {
    VkDevice dev = m_context->device();
    if (m_shadowSampler) vkDestroySampler(dev, m_shadowSampler, nullptr);
    for (VkImageView& v : m_shadowLayerViews) {
        if (v) vkDestroyImageView(dev, v, nullptr);
        v = VK_NULL_HANDLE;
    }
    if (m_shadowArrayView) vkDestroyImageView(dev, m_shadowArrayView, nullptr);
    if (m_shadowImage) vmaDestroyImage(m_context->allocator(), m_shadowImage, m_shadowAllocation);
    m_shadowSampler = VK_NULL_HANDLE;
    m_shadowArrayView = VK_NULL_HANDLE;
    m_shadowImage = VK_NULL_HANDLE;
    m_shadowAllocation = nullptr;
}

int Renderer::maxMsaa() const { return static_cast<int>(pickSamples(m_context->msaaCounts(), 8)); }

void Renderer::createShadowMap() {
    VkDevice dev = m_context->device();
    m_shadowFormat = pickShadowFormat(m_context->physicalDevice());
    m_shadowSize = m_graphics.shadowMapSize;
    m_shadowVirtual = wantsVirtualShadows();
    m_shadowPoolPages = m_graphics.shadowPages;
    ++m_shadowGeneration;
    m_shadowLayers = m_shadowVirtual ? 1u : kShadowCascades;
    m_shadowExtent = m_shadowVirtual ? VkExtent2D{kShadowPoolRow * vsm::kPageSize, m_shadowPoolPages / kShadowPoolRow * vsm::kPageSize}
                                     : VkExtent2D{m_shadowSize, m_shadowSize};
    const VkImageCreateInfo imageInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = m_shadowFormat,
        .extent = {m_shadowExtent.width, m_shadowExtent.height, 1},
        .mipLevels = 1,
        .arrayLayers = m_shadowLayers,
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
        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, m_shadowLayers},
    };
    KAPUT_VK_CHECK(vkCreateImageView(dev, &viewInfo, nullptr, &m_shadowArrayView));
    for (std::uint32_t i = 0; i < m_shadowLayers; ++i) {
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
    if (wantSamples != m_samples || m_graphics.renderScale != m_appliedScale || wantsUpscale() != m_appliedUpscale) {
        vkDeviceWaitIdle(m_context->device());
        destroySwapchainResources();
        if (wantSamples != m_samples) log::info("MSAA: {}x", static_cast<int>(wantSamples));
        m_samples = wantSamples;
        createSwapchainResources();
    }
    if (wantsVirtualShadows() != m_shadowVirtual ||
        (m_shadowVirtual ? m_graphics.shadowPages != m_shadowPoolPages : m_graphics.shadowMapSize != m_shadowExtent.width)) {
        vkDeviceWaitIdle(m_context->device());
        destroyShadowMap();
        createShadowMap();
        if (m_shadowVirtual) log::info("Wirtualna mapa cieni: {} stron", m_shadowPoolPages);
        else log::info("Mapa cieni: {} px", m_shadowSize);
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

    const auto slot = static_cast<std::uint32_t>(frameNumber % kFramesInFlight);
    m_gpuTimer->collect(slot); // plot tej klatki w locie juz zasygnalizowany
    m_gpuTimer->begin(frame.cmd, slot);
    recordUploads(frame.cmd);

    const VkImageAspectFlags depthAspect =
        m_depthFormat == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT
                                              : (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    const VkPipelineStageFlags2 depthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    VkImageMemoryBarrier2 barriers[7] = {
        imageBarrier(m_swapchain->image(m_imageIndex), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        imageBarrier(m_depthImage, depthAspect, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, depthStages,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthStages,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
    };
    // Obraz HDR: poprzednia klatka mogla go jeszcze czytac (postprocess) - czekamy na shadery fragmentow.
    barriers[2] = imageBarrier(m_hdrImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    std::uint32_t barrierCount = 3;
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
        b.subresourceRange.layerCount = m_shadowLayers;
        barriers[barrierCount++] = b;
        m_shadowInitialized = true;
    }
    if (!m_copiesInitialized) { // kopie sceny zawsze w SHADER_READ_ONLY poza kopiowaniem
        VkImageMemoryBarrier2 b = imageBarrier(m_sceneCopyImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                               VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.subresourceRange.levelCount = m_sceneCopyMips;
        barriers[barrierCount++] = b;
        barriers[barrierCount++] =
            imageBarrier(m_depthCopyImage, depthAspect, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        m_copiesInitialized = true;
    }
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .imageMemoryBarrierCount = barrierCount,
                                      .pImageMemoryBarriers = barriers};
    vkCmdPipelineBarrier2(frame.cmd, &dependency);

    m_current = {frame.cmd, m_swapchain->extent(), m_sceneExtent, m_frameNumber};
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    m_frameDt = m_lastFrameTime > 0.0 ? std::clamp(now - m_lastFrameTime, 0.0, 0.25) : 0.0;
    m_lastFrameTime = now;
    m_pass = Pass::None;
    m_mainDone = false;
    m_transparentDone = false;
    m_uniformsSet = false;
    m_envUpdated = false;
    m_velocityDraw = nullptr;
    m_occlusionPass = nullptr;
    m_shadowMark = nullptr;
    // TAA: przesuniecie subpikselowe tej klatki (NDC) - SceneRenderer dokleja je do macierzy kamery.
    if (m_graphics.taa) {
        const glm::vec2 j = ScreenEffects::jitter(m_frameNumber);
        m_taaJitter = {2.0f * j.x / static_cast<float>(m_sceneExtent.width), 2.0f * j.y / static_cast<float>(m_sceneExtent.height)};
    } else {
        m_taaJitter = glm::vec2(0.0f);
    }
    m_shadowWritten = false;
    m_inFrame = true;
    return &m_current;
}

void Renderer::beginShadowPass(std::uint32_t cascade) {
    if (m_shadowVirtual || cascade >= kShadowCascades)
        throw std::logic_error("Renderer::beginShadowPass: brak takiej kaskady");
    beginShadowRendering(cascade, VK_ATTACHMENT_LOAD_OP_CLEAR);
}

void Renderer::beginShadowPages() {
    if (!m_shadowVirtual) throw std::logic_error("Renderer::beginShadowPages: wirtualne cienie wylaczone");
    beginShadowRendering(0, VK_ATTACHMENT_LOAD_OP_LOAD); // zapamietane strony zostaja
}

void Renderer::beginShadowRendering(std::uint32_t layer, VkAttachmentLoadOp loadOp) {
    if (!m_inFrame || m_mainDone || m_pass != Pass::None)
        throw std::logic_error("Renderer: przebieg cieni w zlej kolejnosci");
    m_gpuTimer->phase(m_current.cmd, GpuPhase::Prepare); // IBL (SkyProbe) liczy sie do przygotowania
    updateEnvironment();
    VkCommandBuffer cmd = m_current.cmd;
    m_gpuTimer->phase(cmd, GpuPhase::Shadows);
    const VkPipelineStageFlags2 depthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    if (!m_shadowWritten) {
        VkImageMemoryBarrier2 b = imageBarrier(
            m_shadowImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, depthStages,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        b.subresourceRange.layerCount = m_shadowLayers;
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                   .imageMemoryBarrierCount = 1,
                                   .pImageMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cmd, &dep);
        m_shadowWritten = true;
    }
    VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_shadowLayerViews[layer],
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = loadOp,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    depth.clearValue.depthStencil = {0.0f, 0}; // reverse-Z
    const VkRenderingInfo info{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{0, 0}, m_shadowExtent},
        .layerCount = 1,
        .pDepthAttachment = &depth,
    };
    vkCmdBeginRendering(cmd, &info);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(m_shadowExtent.width), static_cast<float>(m_shadowExtent.height),
                              0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, m_shadowExtent};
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
    m_gpuTimer->phase(m_current.cmd, GpuPhase::Prepare);
    updateEnvironment();
    VkCommandBuffer cmd = m_current.cmd;
    m_gpuTimer->phase(cmd, GpuPhase::Opaque);
    if (m_shadowWritten) {
        VkImageMemoryBarrier2 b = imageBarrier(
            m_shadowImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.subresourceRange.layerCount = m_shadowLayers;
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                   .imageMemoryBarrierCount = 1,
                                   .pImageMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    beginSceneRendering(false);
    m_mainDone = true;
}

void Renderer::beginSceneRendering(bool load) {
    VkCommandBuffer cmd = m_current.cmd;
    const VkExtent2D ext = m_sceneExtent;
    // Pierwszy przebieg zapisuje MSAA i glebie (moga byc wznowione w beginTransparentPass), drugi juz nie.
    const VkAttachmentStoreOp keep = load ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    const VkAttachmentLoadOp loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_hdrView,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = loadOp,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    if (m_msaaView) { // MSAA: rysujemy do obrazu wieloprobkowego, usrednienie trafia do obrazu HDR
        color.imageView = m_msaaView;
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = m_hdrView;
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.storeOp = keep;
    }
    const glm::vec3 clear = glm::pow(glm::max(m_clearColor, glm::vec3(0.0f)), glm::vec3(2.2f)); // HDR jest liniowy
    color.clearValue.color = {{clear.r, clear.g, clear.b, 1.0f}};
    VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_depthView,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = loadOp,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, // czytana jeszcze przez kopie (przezroczyste, TAA)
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
}

void Renderer::beginTransparentPass() {
    if (!m_inFrame || m_transparentDone) return;
    if (m_pass != Pass::Main) beginMainPass();
    if (m_pass != Pass::Main) return; // po beginOverlayPass juz za pozno
    m_transparentDone = true;
    VkCommandBuffer cmd = m_current.cmd;
    vkCmdEndRendering(cmd);
    m_gpuTimer->phase(cmd, GpuPhase::Occlusion);
    copySceneForTransparent(cmd);
    if (m_shadowMark) { // strony cieni potrzebne pikselom tej klatki
        m_gpuTimer->phase(cmd, GpuPhase::ShadowPages);
        m_shadowMark(cmd);
        m_shadowMark = nullptr;
        m_gpuTimer->phase(cmd, GpuPhase::Occlusion);
    }
    // Piramida Hi-Z z glebi nieprzezroczystych, potem drugi przebieg odrzucania zaslonietych (setOcclusionPass).
    if (m_graphics.occlusionCulling) {
        m_hiz->build(cmd);
        m_hizBuiltFrame = m_frameNumber;
        if (m_occlusionPass) m_occlusionPass(cmd);
    }
    m_occlusionPass = nullptr;
    // SSAO z glebi nieprzezroczystych, nakladane na obraz przed woda i przezroczystymi.
    const bool ssao = m_graphics.ssao && m_uniformsSet;
    if (ssao) m_effects->computeAo(cmd, frameSet(), m_frameNumber, m_graphics.ssaoSamples, 1.0f, 1.0f);
    m_gpuTimer->phase(cmd, GpuPhase::Transparent);
    beginSceneRendering(true);
    if (ssao) m_effects->applyAo(cmd, frameSet());
}

void Renderer::copySceneForTransparent(VkCommandBuffer cmd) {
    copyDepth(cmd);
    copySceneColor(cmd);
}

void Renderer::copyDepth(VkCommandBuffer cmd) {
    const VkImageAspectFlags depthAspect =
        m_depthFormat == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT
                                              : (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    const VkPipelineStageFlags2 depthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    const VkPipelineStageFlags2 attachmentStages = depthStages | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkAccessFlags2 attachmentWrite =
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    // Czytaja shadery fragmentow i oznaczanie stron cieni (setShadowMarkPass, compute).
    constexpr VkPipelineStageFlags2 kReaders = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    auto barrier = [cmd](std::initializer_list<VkImageMemoryBarrier2> list) {
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                   .imageMemoryBarrierCount = static_cast<std::uint32_t>(list.size()),
                                   .pImageMemoryBarriers = list.begin()};
        vkCmdPipelineBarrier2(cmd, &dep);
    };

    // 1. Glebia. MSAA: rozwiazanie (probka 0) w pustym przebiegu; bez MSAA: zwykla kopia.
    if (m_msaaView) {
        barrier({imageBarrier(m_depthImage, depthAspect, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, depthStages,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthStages,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
                 imageBarrier(m_depthCopyImage, depthAspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, kReaders,
                              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, attachmentStages, attachmentWrite)});
        VkRenderingAttachmentInfo depth{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = m_depthView,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .resolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
            .resolveImageView = m_depthCopyView,
            .resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        };
        const VkRenderingInfo info{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea = {{0, 0}, m_sceneExtent},
            .layerCount = 1,
            .pDepthAttachment = &depth,
        };
        vkCmdBeginRendering(cmd, &info);
        vkCmdEndRendering(cmd);
        barrier({imageBarrier(m_depthCopyImage, depthAspect, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, attachmentStages, attachmentWrite,
                              kReaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                 imageBarrier(m_depthImage, depthAspect, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, depthStages,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthStages,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)});
    } else {
        barrier({imageBarrier(m_depthImage, depthAspect, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depthStages,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                              VK_ACCESS_2_TRANSFER_READ_BIT),
                 imageBarrier(m_depthCopyImage, depthAspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kReaders,
                              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                              VK_ACCESS_2_TRANSFER_WRITE_BIT)});
        const VkImageCopy region{.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1},
                                 .dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1},
                                 .extent = {m_sceneExtent.width, m_sceneExtent.height, 1}};
        vkCmdCopyImage(cmd, m_depthImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_depthCopyImage,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        barrier({imageBarrier(m_depthImage, depthAspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                              VK_ACCESS_2_TRANSFER_READ_BIT, depthStages,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
                 imageBarrier(m_depthCopyImage, depthAspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                              VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)});
    }
}

void Renderer::copySceneColor(VkCommandBuffer cmd) {
    auto barrier = [cmd](std::initializer_list<VkImageMemoryBarrier2> list) {
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                   .imageMemoryBarrierCount = static_cast<std::uint32_t>(list.size()),
                                   .pImageMemoryBarriers = list.begin()};
        vkCmdPipelineBarrier2(cmd, &dep);
    };
    // Kolor: obraz HDR (juz rozwiazany z MSAA) -> mip 0 kopii, potem kolejne mipy przez blit.
    VkImageMemoryBarrier2 copyAll = imageBarrier(
        m_sceneCopyImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    copyAll.subresourceRange.levelCount = m_sceneCopyMips;
    barrier({imageBarrier(m_hdrImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT),
             copyAll});
    const VkImageCopy colorRegion{.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                  .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                  .extent = {m_sceneExtent.width, m_sceneExtent.height, 1}};
    vkCmdCopyImage(cmd, m_hdrImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_sceneCopyImage,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &colorRegion);
    auto w = static_cast<std::int32_t>(m_sceneExtent.width);
    auto h = static_cast<std::int32_t>(m_sceneExtent.height);
    for (std::uint32_t level = 1; level < m_sceneCopyMips; ++level) {
        VkImageMemoryBarrier2 toSrc = imageBarrier(
            m_sceneCopyImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        toSrc.subresourceRange.baseMipLevel = level - 1;
        barrier({toSrc});
        const std::int32_t nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        const VkImageBlit blit{.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1},
                               .srcOffsets = {{0, 0, 0}, {w, h, 1}},
                               .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
                               .dstOffsets = {{0, 0, 0}, {nw, nh, 1}}};
        vkCmdBlitImage(cmd, m_sceneCopyImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_sceneCopyImage,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        w = nw;
        h = nh;
    }
    // Mipy 0..n-2 sa w TRANSFER_SRC, ostatni w TRANSFER_DST -> wszystkie do odczytu w shaderach.
    VkImageMemoryBarrier2 srcLevels = imageBarrier(
        m_sceneCopyImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    srcLevels.subresourceRange.levelCount = m_sceneCopyMips - 1;
    VkImageMemoryBarrier2 lastLevel = imageBarrier(
        m_sceneCopyImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    lastLevel.subresourceRange.baseMipLevel = m_sceneCopyMips - 1;
    const VkImageMemoryBarrier2 hdrBack = imageBarrier(
        m_hdrImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    if (m_sceneCopyMips > 1) barrier({srcLevels, lastLevel, hdrBack});
    else barrier({lastLevel, hdrBack});
}

void Renderer::beginOverlayPass() {
    if (!m_inFrame || m_pass == Pass::Overlay) return;
    beginMainPass();
    if (m_pass == Pass::Main) vkCmdEndRendering(m_current.cmd);
    VkCommandBuffer cmd = m_current.cmd;
    m_gpuTimer->phase(cmd, GpuPhase::Taa);
    // TAA potrzebuje koncowej glebi (z woda) - ponowna kopia; potem wektory ruchu obiektow (wg tej glebi).
    const bool taa = m_graphics.taa && m_uniformsSet && m_taaJitterUsed;
    if (taa) copyDepth(cmd);
    if (taa && m_velocityDraw) {
        m_effects->beginVelocityPass(cmd);
        m_velocityDraw(cmd);
        m_effects->endVelocityPass(cmd);
    }
    m_velocityDraw = nullptr;
    const VkExtent2D ext = m_swapchain->extent();

    // Scena (zapisana albo rozwiazana z MSAA) -> tekstura dla postprocesu.
    const VkImageMemoryBarrier2 toRead = imageBarrier(
        m_hdrImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .imageMemoryBarrierCount = 1,
                               .pImageMemoryBarriers = &toRead};
    vkCmdPipelineBarrier2(cmd, &dep);
    if (taa) {
        if (!m_taaLastFrame) m_effects->resetHistory();
        m_effects->temporalResolve(cmd, frameSet());
    } else {
        m_effects->scaleWithoutTaa(cmd); // upscaling bez TAA w tej klatce (np. siatka w edytorze)
    }
    m_taaLastFrame = taa;
    m_gpuTimer->phase(cmd, GpuPhase::Post);
    m_post->execute(cmd, m_postParams, m_graphics.bloom, static_cast<float>(m_frameDt));

    // Obraz koncowy: composite wypelnia caly swapchain, potem UI w tym samym przebiegu.
    const VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = m_swapchain->view(m_imageIndex),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    const VkRenderingInfo renderingInfo{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{0, 0}, ext},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
    };
    m_gpuTimer->phase(cmd, GpuPhase::Ui);
    vkCmdBeginRendering(cmd, &renderingInfo);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(ext.width), static_cast<float>(ext.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, ext};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    // Upscaling TAA: lekkie wyostrzenie (tym mocniejsze, im mniejsza rozdzielczosc renderowania).
    const float sharpen = taa && m_appliedUpscale ? std::clamp((1.0f - m_appliedScale) * 0.8f, 0.0f, 0.5f) : 0.0f;
    m_post->composite(cmd, m_postParams, m_graphics.bloom, static_cast<float>(m_frameNumber % 1024) * 0.618f, sharpen);
    m_pass = Pass::Overlay;
}

void Renderer::endFrame() {
    if (!m_inFrame) return;
    Frame& frame = m_frames[m_frameNumber % kFramesInFlight];

    endShadowPass();
    beginOverlayPass(); // scena (chocby wyczyszczona) zawsze przechodzi przez postprocess na ekran
    if (m_pass == Pass::Overlay) vkCmdEndRendering(frame.cmd);
    m_pass = Pass::None;
    m_gpuTimer->end(frame.cmd);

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

GpuBuffer Renderer::createDeviceBuffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    GpuBuffer result;
    result.size = size;
    const VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    KAPUT_VK_CHECK(vmaCreateBuffer(m_context->allocator(), &info, &alloc, &result.buffer, &result.allocation, nullptr));
    return result;
}

VkDeviceAddress Renderer::bufferAddress(const GpuBuffer& buffer) const {
    const VkBufferDeviceAddressInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = buffer.buffer};
    return vkGetBufferDeviceAddress(m_context->device(), &info);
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

GpuBuffer Renderer::createReadbackBuffer(VkDeviceSize size, void** mapped) {
    GpuBuffer result;
    result.size = size;
    const VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                  .size = size,
                                  .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo allocInfo{};
    KAPUT_VK_CHECK(vmaCreateBuffer(m_context->allocator(), &info, &alloc, &result.buffer, &result.allocation, &allocInfo));
    if (mapped) {
        *mapped = allocInfo.pMappedData;
        std::memset(*mapped, 0, static_cast<std::size_t>(size));
    }
    return result;
}

void Renderer::invalidateMappedBuffer(const GpuBuffer& buffer) {
    if (buffer) vmaInvalidateAllocation(m_context->allocator(), buffer.allocation, 0, buffer.size);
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
        // Takze odczyt przez adres w shaderach (np. trawa czyta wierzcholki terenu w compute).
        .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT |
                        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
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
    m_uniformsSet = true;
    m_taaJitterUsed = uniforms.taaParams.z > 0.5f;
    FrameUniforms u = uniforms;
    const bool env = m_graphics.environmentLighting && m_skyProbe && m_skyProbe->ready() && m_envEnabled;
    u.envParams = glm::vec4(env ? 1.0f : 0.0f, static_cast<float>(SkyProbe::kSpecularMips), 0.0f, 0.0f);
    // Bezpieczne: fence tej klatki zostal juz odczekany w beginFrame, GPU nie czyta tego bufora.
    Frame& frame = m_frames[m_frameNumber % kFramesInFlight];
    std::memcpy(frame.uniformsMapped, &u, sizeof(FrameUniforms));
    vmaFlushAllocation(m_context->allocator(), frame.uniforms.allocation, 0, sizeof(FrameUniforms));
}

void Renderer::writeEnvironmentDescriptors() {
    const VkDescriptorImageInfo images[] = {
        {m_skyProbe->sampler(), m_skyProbe->specularView(), VK_IMAGE_LAYOUT_GENERAL},
        {m_skyProbe->sampler(), m_skyProbe->irradianceView(), VK_IMAGE_LAYOUT_GENERAL},
    };
    for (auto& f : m_frames) {
        VkWriteDescriptorSet writes[2];
        for (std::uint32_t i = 0; i < 2; ++i)
            writes[i] = VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                             .dstSet = f.frameSet,
                                             .dstBinding = 7 + i,
                                             .descriptorCount = 1,
                                             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                             .pImageInfo = &images[i]};
        vkUpdateDescriptorSets(m_context->device(), 2, writes, 0, nullptr);
    }
}

void Renderer::updateEnvironment() {
    if (m_envUpdated || !m_inFrame || !m_skyProbe) return;
    m_envUpdated = true;
    // Obrazy SkyProbe musza przejsc do GENERAL w pierwszej klatce, nawet bez IBL (sa w secie klatki).
    const bool enabled = m_graphics.environmentLighting && m_uniformsSet;
    if (!enabled) {
        m_skyProbe->prepare(m_current.cmd);
        m_envEnabled = false;
        return;
    }
    m_skyProbe->update(m_current.cmd, frameSet(), m_graphics.cloudSteps, !m_envEnabled);
    m_envEnabled = true;
}

VkDescriptorSet Renderer::frameSet() const { return m_frames[m_frameNumber % kFramesInFlight].frameSet; }

} // namespace kaput
