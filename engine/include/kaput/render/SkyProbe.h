#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <array>
#include <cstdint>

namespace kaput {

class Renderer;

// Oswietlenie z otoczenia (IBL): niebo z chmurami widziane z kamery w cubemapie, z ktorej co kilka klatek
// powstaja:
//   - odbicia: cubemapa z mipami, mip k = chropowatosc k / (kSpecularMips - 1) (GGX, przefiltrowane),
//   - swiatlo rozproszone: mala cubemapa (srednie swiatlo nieba wazone cosinusem).
// Obie sa w secie klatki (set 0, binding 7 i 8; frame.glsl: kaputEnvironment, kaputEnvDiffuse).
// Aktualizacja rozlozona w czasie: jedna sciana nieba na klatke, potem filtrowanie (cykl 7 klatek).
// Obrazy caly czas w ukladzie GENERAL (zapis w compute, odczyt w shaderach).
class SkyProbe {
public:
    static constexpr std::uint32_t kSkySize = 256;      // sciana nieba (px)
    static constexpr std::uint32_t kSpecularMips = 6;   // 256 .. 8 px
    static constexpr std::uint32_t kIrradianceSize = 16;

    explicit SkyProbe(Renderer& renderer);
    ~SkyProbe();

    SkyProbe(const SkyProbe&) = delete;
    SkyProbe& operator=(const SkyProbe&) = delete;

    // Poza przebiegiem renderowania, po setFrameUniforms (frameSet = dane tej klatki). cloudSteps = kroki
    // chmur w niebie otoczenia. full = cale niebo naraz (np. pierwsza klatka).
    void update(VkCommandBuffer cmd, VkDescriptorSet frameSet, int cloudSteps, bool full);
    // Tylko przygotowanie obrazow (GENERAL, wyzerowane) - gdy IBL wylaczone, a obrazy sa w secie klatki.
    void prepare(VkCommandBuffer cmd);
    // Wyniki gotowe (co najmniej jedna pelna aktualizacja).
    [[nodiscard]] bool ready() const { return m_ready; }
    void invalidate() { m_ready = false; }

    [[nodiscard]] VkImageView specularView() const { return m_specular.view; }
    [[nodiscard]] VkImageView irradianceView() const { return m_irradiance.view; }
    [[nodiscard]] VkSampler sampler() const { return m_sampler; }

private:
    struct Cube {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        VkImageView view = VK_NULL_HANDLE; // cube, wszystkie mipy
        std::uint32_t mips = 1;
    };
    Cube createCube(std::uint32_t size, std::uint32_t mips, VkImageUsageFlags usage);
    void destroyCube(Cube& c);
    VkImageView storageView(const Cube& c, std::uint32_t mip);
    VkDescriptorSet allocSet(VkImageView storage);
    void initImages(VkCommandBuffer cmd);
    void generateSkyMips(VkCommandBuffer cmd);
    void filter(VkCommandBuffer cmd);

    Renderer& m_renderer;
    VkDevice m_device = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_capture = VK_NULL_HANDLE;
    VkPipeline m_filter = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;

    Cube m_sky, m_specular, m_irradiance;
    std::array<VkImageView, kSpecularMips + 2> m_storageViews{}; // niebo mip 0, odbicia mip 0..N-1, rozproszone
    VkDescriptorSet m_captureSet = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kSpecularMips> m_specularSets{};
    VkDescriptorSet m_irradianceSet = VK_NULL_HANDLE;

    std::uint32_t m_step = 0; // 0..5: sciana nieba, 6: mipy + filtrowanie
    bool m_initialized = false;
    bool m_ready = false;
};

} // namespace kaput
