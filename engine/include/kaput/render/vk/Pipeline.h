#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <cstdint>
#include <span>

namespace kaput::vk {

struct GraphicsPipelineDesc {
    std::span<const std::uint32_t> vertexSpirv;
    std::span<const std::uint32_t> fragmentSpirv;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::span<const VkVertexInputBindingDescription> bindings;
    std::span<const VkVertexInputAttributeDescription> attributes;
    VkFormat colorFormat = VK_FORMAT_UNDEFINED; // UNDEFINED = bez koloru (np. mapa cieni)
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkPolygonMode polygonMode = VK_POLYGON_MODE_FILL;
    VkCullModeFlags cullMode = VK_CULL_MODE_BACK_BIT;
    VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    bool depthTest = true;
    bool depthWrite = true;
    VkCompareOp depthCompare = VK_COMPARE_OP_GREATER_OR_EQUAL; // reverse-Z
    bool alphaBlend = false; // przezroczystosc: src * a + dst * (1 - a)
    bool additiveBlend = false; // dodawanie: src + dst (np. bloom)
    bool multiplyBlend = false; // mnozenie: dst * src (np. nakladanie AO)
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT; // MSAA - musi pasowac do przebiegu (Renderer::sampleCount)
    float depthBiasConstant = 0.0f; // != 0 albo slope != 0 wlacza depth bias (cienie)
    float depthBiasSlope = 0.0f;
    bool depthClamp = false; // obiekty przed bliska plaszczyzna swiatla nie sa obcinane (cienie)
};

VkShaderModule createShaderModule(VkDevice device, std::span<const std::uint32_t> spirv);

// Pipeline dla dynamic rendering (bez VkRenderPass), viewport/scissor dynamiczne.
VkPipeline createGraphicsPipeline(VkDevice device, const GraphicsPipelineDesc& desc);

} // namespace kaput::vk
