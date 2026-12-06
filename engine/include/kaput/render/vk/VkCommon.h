#pragma once

// Wspolne naglowki Vulkan. volk laduje funkcje Vulkan dynamicznie z vulkan-1.dll /
// libvulkan.so, wiec nie potrzebujemy Vulkan SDK ani biblioteki importowej.
#include <volk.h>

#include <vk_mem_alloc.h>

namespace kaput::vk {

[[noreturn]] void fail(VkResult result, const char* expression, const char* file, int line);
const char* resultString(VkResult result);

} // namespace kaput::vk

#define KAPUT_VK_CHECK(expr)                                                                       \
    do {                                                                                           \
        const VkResult kaputVkResult_ = (expr);                                                    \
        if (kaputVkResult_ != VK_SUCCESS) ::kaput::vk::fail(kaputVkResult_, #expr, __FILE__, __LINE__); \
    } while (0)
