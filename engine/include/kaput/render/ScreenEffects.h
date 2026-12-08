#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace kaput {

class Renderer;

// Efekty w przestrzeni ekranu sceny HDR (tworzy i wywoluje Renderer):
//   - SSAO: po nieprzezroczystych (kopia glebi z beginTransparentPass) liczy przyslanianie otoczenia,
//     rozmywa je z zachowaniem krawedzi i naklada mnozeniem na obraz sceny (przed woda i przezroczystymi);
//   - TAA: na koncu sceny miesza obraz (z przesunieciem subpikselowym kamery) z historia przerzutowana
//     wg ruchu kamery (FrameUniforms::prevViewProj), wynik wraca do obrazu HDR przed postprocesem.
// Pipeline'y: set 0 = dane klatki (frame.glsl, w tym kopia glebi), set 1 = wlasne obrazy.
class ScreenEffects {
public:
    explicit ScreenEffects(Renderer& renderer);
    ~ScreenEffects();

    ScreenEffects(const ScreenEffects&) = delete;
    ScreenEffects& operator=(const ScreenEffects&) = delete;

    // Po (od)tworzeniu obrazow sceny; samples = MSAA przebiegu sceny (pipeline nakladania AO).
    void resize(VkExtent2D extent, VkImage hdrImage, VkImageView hdrView, VkSampleCountFlagBits samples);
    // Przed zniszczeniem obrazow sceny (GPU bezczynne).
    void destroyTargets();

    // SSAO poza przebiegiem renderowania; kopia glebi w SHADER_READ_ONLY. samples = probki na piksel.
    void computeAo(VkCommandBuffer cmd, VkDescriptorSet frameSet, std::uint64_t frame, int samples, float radius,
                   float strength);
    // W przebiegu sceny (po computeAo): obraz *= AO.
    void applyAo(VkCommandBuffer cmd, VkDescriptorSet frameSet);
    // TAA poza przebiegiem: obraz HDR w SHADER_READ_ONLY (zostaje w nim, z nowa zawartoscia).
    void temporalResolve(VkCommandBuffer cmd, VkDescriptorSet frameSet);
    // Nastepna klatka bez historii (np. przeskok kamery, wlaczenie TAA).
    void resetHistory() { m_historyValid = false; }

    // Przesuniecie subpikselowe dla klatki (piksele, -0.5..0.5): sekwencja Haltona (2, 3), 8 klatek.
    static glm::vec2 jitter(std::uint64_t frame);

private:
    struct Target {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        VkImageView view = VK_NULL_HANDLE;
    };
    Target createTarget(VkFormat format, VkImageUsageFlags usage);
    void destroyTarget(Target& t);
    VkDescriptorSet allocSet(VkImageView a, VkImageView b);
    void createApplyPipeline(VkSampleCountFlagBits samples);
    void initTargets(VkCommandBuffer cmd);

    Renderer& m_renderer;
    VkDevice m_device = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_ssao = VK_NULL_HANDLE;
    VkPipeline m_blur = VK_NULL_HANDLE;
    VkPipeline m_apply = VK_NULL_HANDLE;
    VkPipeline m_taa = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;

    VkExtent2D m_extent{};
    VkImage m_hdrImage = VK_NULL_HANDLE;
    Target m_aoRaw, m_ao;
    std::array<Target, 2> m_history;
    VkDescriptorSet m_blurSet = VK_NULL_HANDLE;
    VkDescriptorSet m_applySet = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 2> m_taaSets{}; // [i]: biezacy obraz + historia (1 - i), zapis do historii i
    std::uint32_t m_historyIndex = 0;
    bool m_historyValid = false;
    bool m_targetsInitialized = false;
};

} // namespace kaput
