#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <glm/glm.hpp>
#include <vector>

namespace kaput::vk {

class Context;

class Swapchain {
public:
    Swapchain(Context& context, glm::ivec2 size, bool vsync);
    ~Swapchain();

    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

    // Wywolywac po vkDeviceWaitIdle (np. po zmianie rozmiaru okna).
    void recreate(glm::ivec2 size);

    [[nodiscard]] VkSwapchainKHR handle() const { return m_swapchain; }
    [[nodiscard]] VkFormat format() const { return m_format; }
    [[nodiscard]] VkExtent2D extent() const { return m_extent; }
    [[nodiscard]] std::uint32_t imageCount() const { return static_cast<std::uint32_t>(m_images.size()); }
    [[nodiscard]] VkImage image(std::uint32_t i) const { return m_images[i]; }
    [[nodiscard]] VkImageView view(std::uint32_t i) const { return m_views[i]; }

private:
    void create(glm::ivec2 size, VkSwapchainKHR oldSwapchain);
    void destroyViews();

    Context& m_context;
    bool m_vsync;
    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    VkExtent2D m_extent{};
    std::vector<VkImage> m_images;
    std::vector<VkImageView> m_views;
};

} // namespace kaput::vk
