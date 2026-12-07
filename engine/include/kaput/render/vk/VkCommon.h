#pragma once

// Wspolne naglowki Vulkan. volk laduje funkcje Vulkan dynamicznie z vulkan-1.dll /
// libvulkan.so, wiec nie potrzebujemy Vulkan SDK ani biblioteki importowej.
#include <volk.h>

#include <vk_mem_alloc.h>

#include <stdexcept>

namespace kaput::vk {

// Utrata urzadzenia (VK_ERROR_DEVICE_LOST): np. reset sterownika po zbyt dlugiej pracy GPU (TDR) - zwykle
// przez shader z petla bez konca. Engine lapie ten wyjatek i odtwarza renderer (docs/SHADERS.md).
class DeviceLostError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

[[noreturn]] void fail(VkResult result, const char* expression, const char* file, int line);
const char* resultString(VkResult result);

} // namespace kaput::vk

#define KAPUT_VK_CHECK(expr)                                                                       \
    do {                                                                                           \
        const VkResult kaputVkResult_ = (expr);                                                    \
        if (kaputVkResult_ != VK_SUCCESS) ::kaput::vk::fail(kaputVkResult_, #expr, __FILE__, __LINE__); \
    } while (0)
