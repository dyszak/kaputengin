#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <cstdint>
#include <vector>

namespace kaput {

class Renderer;

// Parametry wygladu koncowego obrazu (ze sceny: scene::PostProcessSettings).
struct PostProcessParams {
    bool autoExposure = true;
    float exposure = 0.0f;  // kompensacja ekspozycji w EV (+1 = 2x jasniej)
    float bloom = 0.6f;     // sila poswiaty (0 = brak)
    float contrast = 1.0f;
    float saturation = 1.0f;
    float temperature = 0.0f; // -1 zimno .. 1 cieplo
    float vignette = 0.25f;
    bool tonemap = true;      // ACES; false = obciecie do [0, 1] (do porownan)
};

// Postprocessing sceny HDR (tworzy i wywoluje Renderer):
//   1. zmniejszanie obrazu (lancuch mipow bloomu, srednia Karisa na pierwszym kroku),
//   2. pomiar jasnosci i adaptacja ekspozycji (compute, bufor zostaje miedzy klatkami),
//   3. powiekszanie z dodawaniem (bloom), gdy wlaczony,
//   4. composite(): [wyostrzanie] + ekspozycja + tonemapping ACES + korekcja koloru do swapchaina.
// Obraz HDR i lancuch bloomu sa wspolne dla klatek w locie - kolejnosc zapewniaja bariery.
class PostProcess {
public:
    PostProcess(Renderer& renderer, VkFormat hdrFormat, VkFormat outputFormat);
    ~PostProcess();

    PostProcess(const PostProcess&) = delete;
    PostProcess& operator=(const PostProcess&) = delete;

    // Po zmianie rozmiaru obrazu HDR (okno, skala renderowania).
    void resize(VkImageView hdrView, VkExtent2D extent);
    // hdr: w SHADER_READ_ONLY_OPTIMAL. Poza przebiegiem renderowania.
    void execute(VkCommandBuffer cmd, const PostProcessParams& params, bool bloom, float dt);
    // W przebiegu na swapchainie (viewport bez odwracania). sharpen > 0: wyostrzanie (np. po upscalingu TAA).
    void composite(VkCommandBuffer cmd, const PostProcessParams& params, bool bloom, float time, float sharpen = 0.0f);

private:
    void createPipelines(VkFormat hdrFormat, VkFormat outputFormat);
    void destroyChain();
    VkDescriptorSet allocSet(VkImageView source, VkImageView second);
    void barrierMip(VkCommandBuffer cmd, std::uint32_t mip, VkImageLayout from, VkImageLayout to);

    Renderer& m_renderer;
    VkDevice m_device = VK_NULL_HANDLE;
    VkFormat m_bloomFormat = VK_FORMAT_UNDEFINED;

    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_down = VK_NULL_HANDLE;
    VkPipeline m_up = VK_NULL_HANDLE;
    VkPipeline m_composite = VK_NULL_HANDLE;
    VkPipeline m_exposure = VK_NULL_HANDLE;
    VkSampler m_linear = VK_NULL_HANDLE;
    VkBuffer m_exposureBuffer = VK_NULL_HANDLE;
    VmaAllocation m_exposureAllocation = nullptr;

    // Lancuch bloomu (polowa rozdzielczosci HDR i mniejsze).
    VkImage m_bloomImage = VK_NULL_HANDLE;
    VmaAllocation m_bloomAllocation = nullptr;
    VkImageView m_bloomAllMips = VK_NULL_HANDLE;
    std::vector<VkImageView> m_mipViews;
    std::vector<VkExtent2D> m_mipSizes;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_downSets; // zrodlo dla mipa i (0: HDR)
    std::vector<VkDescriptorSet> m_upSets;   // zrodlo dla mipa i: mip i+1
    VkDescriptorSet m_compositeSet = VK_NULL_HANDLE;
    VkDescriptorSet m_exposureSet = VK_NULL_HANDLE;
    std::uint32_t m_measureMip = 0;
    VkExtent2D m_extent{};
};

} // namespace kaput
