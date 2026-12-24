#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <cstdint>
#include <string>

struct GLFWwindow;

namespace kaput::vk {

struct ContextDesc {
    const char* appName = "kaputengin";
    bool enableValidation = false; // wymaga warstw walidacji (Vulkan SDK)
};

// Instancja, powierzchnia okna, wybrane GPU, urzadzenie logiczne, kolejka i alokator VMA.
// Wymaga Vulkan 1.3 (dynamic rendering + synchronization2).
class Context {
public:
    Context(GLFWwindow* window, const ContextDesc& desc);
    ~Context();

    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    [[nodiscard]] VkInstance instance() const { return m_instance; }
    [[nodiscard]] VkSurfaceKHR surface() const { return m_surface; }
    [[nodiscard]] VkPhysicalDevice physicalDevice() const { return m_physical; }
    [[nodiscard]] VkDevice device() const { return m_device; }
    [[nodiscard]] VkQueue queue() const { return m_queue; }
    [[nodiscard]] std::uint32_t queueFamily() const { return m_queueFamily; }
    [[nodiscard]] VmaAllocator allocator() const { return m_allocator; }

    [[nodiscard]] const std::string& gpuName() const { return m_gpuName; }
    [[nodiscard]] bool wireframeSupported() const { return m_wireframeSupported; }
    [[nodiscard]] float maxAnisotropy() const { return m_maxAnisotropy; } // 0 = anizotropia niedostepna
    [[nodiscard]] VkDeviceSize uniformAlignment() const { return m_uniformAlignment; }
    [[nodiscard]] bool depthClampSupported() const { return m_depthClampSupported; }
    // multiDrawIndirect + drawIndirectFirstInstance: wiele polecen posrednich jednym wywolaniem, firstInstance
    // jako poczatek danych instancji (prawie kazde GPU desktopowe; bez nich - polecenie po poleceniu).
    [[nodiscard]] bool multiDrawIndirect() const { return m_multiDrawIndirect; }
    // Obslugiwane liczby probek MSAA (kolor i glebia), maska VkSampleCountFlags.
    [[nodiscard]] VkSampleCountFlags msaaCounts() const { return m_msaaCounts; }
    // shaderInt64 + shaderBufferInt64Atomics: atomicMax na 64 bitach w buforach (bufor widocznosci klastrow).
    [[nodiscard]] bool int64Atomics() const { return m_int64Atomics; }
    // shaderClipDistance: obcinanie do strony wirtualnej mapy cieni w shaderze wierzcholkow.
    [[nodiscard]] bool clipDistance() const { return m_clipDistance; }
    [[nodiscard]] bool validationEnabled() const { return m_validation; }

private:
    void createInstance(const ContextDesc& desc);
    void pickPhysicalDevice();
    void createDevice();
    void createAllocator();

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    std::uint32_t m_queueFamily = 0;
    VmaAllocator m_allocator = VK_NULL_HANDLE;

    std::string m_gpuName;
    bool m_wireframeSupported = false;
    float m_maxAnisotropy = 0.0f;
    VkDeviceSize m_uniformAlignment = 256;
    bool m_depthClampSupported = false;
    bool m_multiDrawIndirect = false;
    bool m_int64Atomics = false;
    bool m_clipDistance = false;
    VkSampleCountFlags m_msaaCounts = VK_SAMPLE_COUNT_1_BIT;
    bool m_validation = false;
};

} // namespace kaput::vk
