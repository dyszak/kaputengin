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
//     wg ruchu kamery (FrameUniforms::prevViewProj) albo wektorow ruchu obiektow (przebieg ruchu: ruchome
//     Party, trawa na wietrze), wynik idzie do postprocesu (outputView);
//   - upscaling TAA: gdy rozdzielczosc wyniku (okno) > rozdzielczosc renderowania, historia i wynik sa
//     w rozdzielczosci okna, a kazda probka trafia tam, gdzie lezy (jitter) - pelna ostrosc z kilku klatek.
// Pipeline'y: set 0 = dane klatki (frame.glsl, w tym kopia glebi), set 1 = wlasne obrazy.
class ScreenEffects {
public:
    explicit ScreenEffects(Renderer& renderer);
    ~ScreenEffects();

    ScreenEffects(const ScreenEffects&) = delete;
    ScreenEffects& operator=(const ScreenEffects&) = delete;

    static constexpr VkFormat kVelocityFormat = VK_FORMAT_R16G16_SFLOAT; // przebieg ruchu (pipeline'y rysujacych)

    // Po (od)tworzeniu obrazow sceny; samples = MSAA przebiegu sceny (pipeline nakladania AO).
    // output != extent: upscaling TAA (wlasny obraz wyniku w rozdzielczosci output).
    void resize(VkExtent2D extent, VkExtent2D output, VkImage hdrImage, VkImageView hdrView, VkSampleCountFlagBits samples);
    // Wejscie postprocesu: wynik TAA w rozdzielczosci wyniku (przy upscalingu) albo obraz HDR.
    [[nodiscard]] VkImageView outputView() const { return m_output.view ? m_output.view : m_hdrView; }
    [[nodiscard]] VkExtent2D outputExtent() const { return m_outputExtent; }
    [[nodiscard]] bool upscaling() const { return m_output.image != VK_NULL_HANDLE; }
    // Przed zniszczeniem obrazow sceny (GPU bezczynne).
    void destroyTargets();

    // SSAO poza przebiegiem renderowania; kopia glebi w SHADER_READ_ONLY. samples = probki na piksel.
    void computeAo(VkCommandBuffer cmd, VkDescriptorSet frameSet, std::uint64_t frame, int samples, float radius,
                   float strength);
    // W przebiegu sceny (po computeAo): obraz *= AO.
    void applyAo(VkCommandBuffer cmd, VkDescriptorSet frameSet);
    // Przebieg ruchu (po kopii koncowej glebi, poza innymi przebiegami): cel RG16F w rozdzielczosci renderowania,
    // wyczyszczony do "brak ruchu obiektu", viewport jak w scenie (Y w gore). Bez glebi - shader porownuje
    // z kaputSceneDepth.
    void beginVelocityPass(VkCommandBuffer cmd);
    void endVelocityPass(VkCommandBuffer cmd);
    // TAA poza przebiegiem: obraz HDR w SHADER_READ_ONLY; wynik w outputView (SHADER_READ_ONLY).
    void temporalResolve(VkCommandBuffer cmd, VkDescriptorSet frameSet);
    // Upscaling bez TAA w tej klatce: obraz HDR rozciagniety do obrazu wyniku.
    void scaleWithoutTaa(VkCommandBuffer cmd);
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
    Target createTarget(VkFormat format, VkImageUsageFlags usage, VkExtent2D extent);
    VkDescriptorSet allocSet(VkImageView a, VkImageView b, VkImageView c = VK_NULL_HANDLE);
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

    VkExtent2D m_extent{};       // rozdzielczosc renderowania
    VkExtent2D m_outputExtent{}; // rozdzielczosc wyniku TAA (okno przy upscalingu)
    VkImage m_hdrImage = VK_NULL_HANDLE;
    VkImageView m_hdrView = VK_NULL_HANDLE;
    Target m_aoRaw, m_ao, m_velocity;
    Target m_output; // tylko przy upscalingu
    std::array<Target, 2> m_history;
    VkDescriptorSet m_blurSet = VK_NULL_HANDLE;
    VkDescriptorSet m_applySet = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 2> m_taaSets{}; // [i]: biezacy obraz + historia (1 - i), zapis do historii i
    std::uint32_t m_historyIndex = 0;
    bool m_historyValid = false;
    bool m_velocityValid = false; // przebieg ruchu w tej klatce
    bool m_targetsInitialized = false;
};

} // namespace kaput
