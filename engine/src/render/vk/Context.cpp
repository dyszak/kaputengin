#include "kaput/render/vk/Context.h"

#include "kaput/core/Log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <stdexcept>
#include <vector>

namespace kaput::vk {
namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        log::error("[vulkan] {}", data->pMessage);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        log::warn("[vulkan] {}", data->pMessage);
    } else {
        log::trace("[vulkan] {}", data->pMessage);
    }
    return VK_FALSE;
}

bool hasInstanceLayer(const char* name) {
    std::uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (const auto& l : layers) {
        if (std::strcmp(l.layerName, name) == 0) return true;
    }
    return false;
}

bool hasInstanceExtension(const char* name) {
    std::uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data());
    for (const auto& e : exts) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

bool hasDeviceExtension(VkPhysicalDevice device, const char* name) {
    std::uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, exts.data());
    for (const auto& e : exts) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

std::string versionString(std::uint32_t v) {
    return std::format("{}.{}.{}", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
}

} // namespace

Context::Context(GLFWwindow* window, const ContextDesc& desc) {
    if (volkInitialize() != VK_SUCCESS) {
        throw std::runtime_error("Vulkan loader not found - install/update GPU drivers");
    }
    if (volkGetInstanceVersion() < VK_API_VERSION_1_3) {
        throw std::runtime_error("Vulkan 1.3 is required (instance version: " +
                                 versionString(volkGetInstanceVersion()) + ")");
    }
    if (!glfwVulkanSupported()) throw std::runtime_error("GLFW: Vulkan not supported on this system");

    createInstance(desc);
    KAPUT_VK_CHECK(glfwCreateWindowSurface(m_instance, window, nullptr, &m_surface));
    pickPhysicalDevice();
    createDevice();
    createAllocator();
}

Context::~Context() {
    if (m_allocator) vmaDestroyAllocator(m_allocator);
    if (m_device) vkDestroyDevice(m_device, nullptr);
    if (m_surface) vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
    if (m_messenger) vkDestroyDebugUtilsMessengerEXT(m_instance, m_messenger, nullptr);
    if (m_instance) vkDestroyInstance(m_instance, nullptr);
}

void Context::createInstance(const ContextDesc& desc) {
    std::uint32_t glfwCount = 0;
    const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwCount);
    if (!glfwExtensions) throw std::runtime_error("GLFW: no Vulkan surface extensions available");
    std::vector<const char*> extensions(glfwExtensions, glfwExtensions + glfwCount);

    std::vector<const char*> layers;
    m_validation = desc.enableValidation && hasInstanceLayer(kValidationLayer);
    if (desc.enableValidation && !m_validation) {
        log::warn("Vulkan validation requested but {} is not installed (install the Vulkan SDK)", kValidationLayer);
    }
    if (m_validation) layers.push_back(kValidationLayer);

    const bool debugUtils = m_validation && hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (debugUtils) extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    const VkApplicationInfo appInfo{
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = desc.appName,
        .applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0),
        .pEngineName = "kaputengin",
        .engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0),
        .apiVersion = VK_API_VERSION_1_3,
    };

    const VkDebugUtilsMessengerCreateInfoEXT messengerInfo{
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
        .pfnUserCallback = debugCallback,
    };

    const VkInstanceCreateInfo createInfo{
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pNext = debugUtils ? &messengerInfo : nullptr,
        .pApplicationInfo = &appInfo,
        .enabledLayerCount = static_cast<std::uint32_t>(layers.size()),
        .ppEnabledLayerNames = layers.data(),
        .enabledExtensionCount = static_cast<std::uint32_t>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    KAPUT_VK_CHECK(vkCreateInstance(&createInfo, nullptr, &m_instance));
    volkLoadInstanceOnly(m_instance);

    if (debugUtils) {
        KAPUT_VK_CHECK(vkCreateDebugUtilsMessengerEXT(m_instance, &messengerInfo, nullptr, &m_messenger));
    }
    log::info("Vulkan instance {} (validation: {})", versionString(volkGetInstanceVersion()),
              m_validation ? "on" : "off");
}

void Context::pickPhysicalDevice() {
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(m_instance, &count, devices.data());

    int bestScore = -1;
    for (VkPhysicalDevice pd : devices) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(pd, &props);
        if (props.apiVersion < VK_API_VERSION_1_3) continue;
        if (!hasDeviceExtension(pd, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;

        VkPhysicalDeviceVulkan13Features f13{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceVulkan12Features f12{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                                             .pNext = &f13};
        VkPhysicalDeviceFeatures2 f2{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
        vkGetPhysicalDeviceFeatures2(pd, &f2);
        // bufferDeviceAddress jest obowiazkowe w Vulkan 1.3 (np. trawa czyta bufory terenu po adresie).
        if (!f13.dynamicRendering || !f13.synchronization2 || !f12.bufferDeviceAddress) continue;

        std::uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &familyCount, families.data());

        int family = -1;
        for (std::uint32_t i = 0; i < familyCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, m_surface, &present);
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                family = static_cast<int>(i);
                break;
            }
        }
        if (family < 0) continue;

        int score = 1;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score += 1000;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score += 100;
        if (score > bestScore) {
            bestScore = score;
            m_physical = pd;
            m_queueFamily = static_cast<std::uint32_t>(family);
            m_gpuName = props.deviceName;
            m_wireframeSupported = f2.features.fillModeNonSolid == VK_TRUE;
            m_maxAnisotropy = f2.features.samplerAnisotropy ? props.limits.maxSamplerAnisotropy : 0.0f;
            m_uniformAlignment = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 16);
            m_depthClampSupported = f2.features.depthClamp == VK_TRUE;
            m_multiDrawIndirect = f2.features.multiDrawIndirect == VK_TRUE && f2.features.drawIndirectFirstInstance == VK_TRUE;
            m_msaaCounts = props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;
            m_clipDistance = f2.features.shaderClipDistance == VK_TRUE && props.limits.maxClipDistances >= 4;
            m_int64Atomics = f2.features.shaderInt64 == VK_TRUE && f12.shaderBufferInt64Atomics == VK_TRUE;
        }
    }

    if (!m_physical) throw std::runtime_error("No GPU with Vulkan 1.3 + dynamic rendering + presentation found");

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(m_physical, &props);
    log::info("GPU: {} (Vulkan {}, driver 0x{:x})", m_gpuName, versionString(props.apiVersion),
              props.driverVersion);
}

void Context::createDevice() {
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queueInfo{
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = m_queueFamily,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };

    VkPhysicalDeviceVulkan13Features f13{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = VK_TRUE,
        .dynamicRendering = VK_TRUE,
    };
    VkPhysicalDeviceVulkan12Features f12{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &f13,
        .shaderBufferInt64Atomics = m_int64Atomics ? VK_TRUE : VK_FALSE,
        .bufferDeviceAddress = VK_TRUE,
    };
    VkPhysicalDeviceFeatures2 features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
    features.features.fillModeNonSolid = m_wireframeSupported ? VK_TRUE : VK_FALSE;
    features.features.samplerAnisotropy = m_maxAnisotropy > 0.0f ? VK_TRUE : VK_FALSE;
    features.features.depthClamp = m_depthClampSupported ? VK_TRUE : VK_FALSE;
    features.features.multiDrawIndirect = m_multiDrawIndirect ? VK_TRUE : VK_FALSE;
    features.features.drawIndirectFirstInstance = m_multiDrawIndirect ? VK_TRUE : VK_FALSE;
    features.features.shaderClipDistance = m_clipDistance ? VK_TRUE : VK_FALSE;
    features.features.shaderInt64 = m_int64Atomics ? VK_TRUE : VK_FALSE;

    const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    const VkDeviceCreateInfo createInfo{
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &features,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queueInfo,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = extensions,
    };
    KAPUT_VK_CHECK(vkCreateDevice(m_physical, &createInfo, nullptr, &m_device));
    volkLoadDevice(m_device);
    vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);
}

void Context::createAllocator() {
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo info{};
    info.vulkanApiVersion = VK_API_VERSION_1_3;
    info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    info.physicalDevice = m_physical;
    info.device = m_device;
    info.instance = m_instance;
    info.pVulkanFunctions = &functions;
    KAPUT_VK_CHECK(vmaCreateAllocator(&info, &m_allocator));
}

} // namespace kaput::vk
