#include "kaput/render/vk/Swapchain.h"

#include "kaput/core/Log.h"
#include "kaput/render/vk/Context.h"

#include <algorithm>

namespace kaput::vk {

Swapchain::Swapchain(Context& context, glm::ivec2 size, bool vsync) : m_context(context), m_vsync(vsync) {
    create(size, VK_NULL_HANDLE);
}

Swapchain::~Swapchain() {
    destroyViews();
    if (m_swapchain) vkDestroySwapchainKHR(m_context.device(), m_swapchain, nullptr);
}

void Swapchain::recreate(glm::ivec2 size) {
    VkSwapchainKHR old = m_swapchain;
    destroyViews();
    create(size, old);
    vkDestroySwapchainKHR(m_context.device(), old, nullptr);
}

void Swapchain::destroyViews() {
    for (VkImageView v : m_views) vkDestroyImageView(m_context.device(), v, nullptr);
    m_views.clear();
    m_images.clear();
}

void Swapchain::create(glm::ivec2 size, VkSwapchainKHR oldSwapchain) {
    VkPhysicalDevice pd = m_context.physicalDevice();
    VkSurfaceKHR surface = m_context.surface();

    VkSurfaceCapabilitiesKHR caps;
    KAPUT_VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surface, &caps));

    // Format: UNORM (kolory w shaderach sa juz w przestrzeni sRGB, jak wczesniej w OpenGL).
    std::uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surface, &formatCount, formats.data());
    VkSurfaceFormatKHR chosen = formats.at(0);
    for (const auto& f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }

    std::uint32_t modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surface, &modeCount, nullptr);
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surface, &modeCount, modes.data());
    auto supported = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR; // zawsze dostepny (vsync)
    if (!m_vsync) {
        if (supported(VK_PRESENT_MODE_MAILBOX_KHR)) presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
        else if (supported(VK_PRESENT_MODE_IMMEDIATE_KHR)) presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    }

    if (caps.currentExtent.width != UINT32_MAX) {
        m_extent = caps.currentExtent;
    } else {
        m_extent.width = std::clamp(static_cast<std::uint32_t>(size.x), caps.minImageExtent.width,
                                    caps.maxImageExtent.width);
        m_extent.height = std::clamp(static_cast<std::uint32_t>(size.y), caps.minImageExtent.height,
                                     caps.maxImageExtent.height);
    }

    std::uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0) imageCount = std::min(imageCount, caps.maxImageCount);

    const VkSwapchainCreateInfoKHR info{
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface,
        .minImageCount = imageCount,
        .imageFormat = chosen.format,
        .imageColorSpace = chosen.colorSpace,
        .imageExtent = m_extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = presentMode,
        .clipped = VK_TRUE,
        .oldSwapchain = oldSwapchain,
    };
    KAPUT_VK_CHECK(vkCreateSwapchainKHR(m_context.device(), &info, nullptr, &m_swapchain));
    m_format = chosen.format;

    std::uint32_t count = 0;
    vkGetSwapchainImagesKHR(m_context.device(), m_swapchain, &count, nullptr);
    m_images.resize(count);
    vkGetSwapchainImagesKHR(m_context.device(), m_swapchain, &count, m_images.data());

    m_views.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkImageViewCreateInfo viewInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = m_images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = m_format,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        };
        KAPUT_VK_CHECK(vkCreateImageView(m_context.device(), &viewInfo, nullptr, &m_views[i]));
    }

    log::info("Swapchain {}x{}, {} images, {}", m_extent.width, m_extent.height, count,
              presentMode == VK_PRESENT_MODE_FIFO_KHR ? "vsync" : "no vsync");
}

} // namespace kaput::vk
