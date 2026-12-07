#include "kaput/render/vk/VkCommon.h"

#include "kaput/core/Log.h"

#include <format>
#include <stdexcept>

namespace kaput::vk {

const char* resultString(VkResult result) {
    switch (result) {
#define KAPUT_VK_RESULT(name) case name: return #name;
        KAPUT_VK_RESULT(VK_SUCCESS)
        KAPUT_VK_RESULT(VK_NOT_READY)
        KAPUT_VK_RESULT(VK_TIMEOUT)
        KAPUT_VK_RESULT(VK_EVENT_SET)
        KAPUT_VK_RESULT(VK_EVENT_RESET)
        KAPUT_VK_RESULT(VK_INCOMPLETE)
        KAPUT_VK_RESULT(VK_ERROR_OUT_OF_HOST_MEMORY)
        KAPUT_VK_RESULT(VK_ERROR_OUT_OF_DEVICE_MEMORY)
        KAPUT_VK_RESULT(VK_ERROR_INITIALIZATION_FAILED)
        KAPUT_VK_RESULT(VK_ERROR_DEVICE_LOST)
        KAPUT_VK_RESULT(VK_ERROR_MEMORY_MAP_FAILED)
        KAPUT_VK_RESULT(VK_ERROR_LAYER_NOT_PRESENT)
        KAPUT_VK_RESULT(VK_ERROR_EXTENSION_NOT_PRESENT)
        KAPUT_VK_RESULT(VK_ERROR_FEATURE_NOT_PRESENT)
        KAPUT_VK_RESULT(VK_ERROR_INCOMPATIBLE_DRIVER)
        KAPUT_VK_RESULT(VK_ERROR_TOO_MANY_OBJECTS)
        KAPUT_VK_RESULT(VK_ERROR_FORMAT_NOT_SUPPORTED)
        KAPUT_VK_RESULT(VK_ERROR_FRAGMENTED_POOL)
        KAPUT_VK_RESULT(VK_ERROR_UNKNOWN)
        KAPUT_VK_RESULT(VK_ERROR_OUT_OF_POOL_MEMORY)
        KAPUT_VK_RESULT(VK_ERROR_SURFACE_LOST_KHR)
        KAPUT_VK_RESULT(VK_ERROR_NATIVE_WINDOW_IN_USE_KHR)
        KAPUT_VK_RESULT(VK_SUBOPTIMAL_KHR)
        KAPUT_VK_RESULT(VK_ERROR_OUT_OF_DATE_KHR)
        KAPUT_VK_RESULT(VK_ERROR_VALIDATION_FAILED_EXT)
#undef KAPUT_VK_RESULT
    default: return "VK_RESULT_UNKNOWN";
    }
}

void fail(VkResult result, const char* expression, const char* file, int line) {
    const std::string message = std::format("Vulkan call failed: {} -> {} ({}) ({}:{})", expression,
                                            resultString(result), static_cast<int>(result), file, line);
    log::error("{}", message);
    if (result == VK_ERROR_DEVICE_LOST) throw DeviceLostError(message);
    throw std::runtime_error(message);
}

} // namespace kaput::vk
