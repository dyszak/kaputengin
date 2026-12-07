#pragma once

#include "kaput/render/Renderer.h"
#include "kaput/world/WorldTypes.h"

#include <glm/glm.hpp>

namespace kaput {

// Otoczenie sceny: niebo (gradient, slonce - skyColor() z frame.glsl) i woda morska na poziomie 0
// (siatka wokol kamery, fale, odbicie nieba, odblask slonca, cienie). Rysowane w glownym przebiegu
// po obiektach nieprzezroczystych, przed przezroczystymi.
class EnvironmentRenderer {
public:
    explicit EnvironmentRenderer(Renderer& renderer);
    ~EnvironmentRenderer();

    EnvironmentRenderer(const EnvironmentRenderer&) = delete;
    EnvironmentRenderer& operator=(const EnvironmentRenderer&) = delete;

    // invViewProj: odwrotnosc macierzy kamery (przestrzen renderowania).
    void renderSky(VkCommandBuffer cmd, const glm::mat4& invViewProj);
    // radius = polowa rozmiaru siatki wody (m), zwykle zasieg terenu.
    void renderWater(VkCommandBuffer cmd, const world::WorldPos& camera, const world::WorldPos& floatingOrigin,
                     double radius, const glm::vec3& color, float opacity);

private:
    void createPipelines();
    void destroyPipelines();
    void ensurePipelines();

    Renderer& m_renderer;
    VkPipelineLayout m_skyLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_waterLayout = VK_NULL_HANDLE;
    VkPipeline m_sky = VK_NULL_HANDLE;
    VkPipeline m_water = VK_NULL_HANDLE;
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;
    GpuBuffer m_gridVertices;
    GpuBuffer m_gridIndices;
    std::uint32_t m_gridIndexCount = 0;
};

} // namespace kaput
