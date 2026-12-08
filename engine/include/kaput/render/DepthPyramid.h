#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <cstdint>
#include <vector>

namespace kaput {

class Renderer;

// Piramida Hi-Z (tworzy i wywoluje Renderer): mipy najdalszej glebi nieprzezroczystych (reverse-Z: minimum),
// liczona compute'em z kopii glebi sceny w beginTransparentPass. Mip 0 = pol rozdzielczosci sceny (kazdy teksel
// = najdalsza glebia pikseli, ktore przykrywa), kolejne - po polowie, do 1 x 1. Obraz R32F stale w GENERAL;
// w shaderach set 0 / binding 9 (`kaputHiZ`, frame.glsl: `kaputHiZOccluded`).
//
// Odrzucanie zaslonietych w dwoch przebiegach (np. TreeRenderer): przed renderowaniem obiekty sprawdzane
// z piramida POPRZEDNIEJ klatki (FrameUniforms::prevViewProj); te, ktore wygladaja na zasloniete, ida na liste
// kandydatow. Po zbudowaniu piramidy biezacej klatki (Renderer::setOcclusionPass) kandydaci sa sprawdzani
// jeszcze raz (viewProj) i odsloniete rysowane od razu - nic nie znika przy odslanianiu.
class DepthPyramid {
public:
    explicit DepthPyramid(Renderer& renderer);
    ~DepthPyramid();

    DepthPyramid(const DepthPyramid&) = delete;
    DepthPyramid& operator=(const DepthPyramid&) = delete;

    // Po (od)tworzeniu obrazow sceny: depthView = kopia glebi (SHADER_READ_ONLY), sampler bez filtrowania.
    void resize(VkExtent2D sceneExtent, VkImageView depthView, VkSampler depthSampler);
    void destroyTargets(); // GPU bezczynne
    // Poza przebiegiem renderowania, po kopii glebi (SHADER_READ_ONLY, widoczna dla shaderow fragmentow).
    void build(VkCommandBuffer cmd);

    [[nodiscard]] VkImageView view() const { return m_view; }   // wszystkie mipy (GENERAL)
    [[nodiscard]] VkSampler sampler() const { return m_sampler; } // najblizszy, clamp
    [[nodiscard]] VkExtent2D extent() const { return m_extent; } // mip 0
    [[nodiscard]] std::uint32_t mips() const { return m_mips; }

private:
    Renderer& m_renderer;
    VkDevice m_device;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;

    VkImage m_image = VK_NULL_HANDLE;
    VmaAllocation m_allocation = nullptr;
    VkImageView m_view = VK_NULL_HANDLE;
    std::vector<VkImageView> m_mipViews;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_sets; // poziom i: wejscie (glebia albo mip i-1) -> mip i
    VkExtent2D m_sceneExtent{};
    VkExtent2D m_extent{};
    std::uint32_t m_mips = 0;
    bool m_initialized = false; // pierwsze przejscie UNDEFINED -> GENERAL
};

} // namespace kaput
