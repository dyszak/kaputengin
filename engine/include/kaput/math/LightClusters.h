#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <vector>

namespace kaput {

// Klastry swiatel (clustered forward shading): bryla kamery dzielona na kafle ekranu x plastry glebi
// (logarytmicznie). Kazdy klaster zna liste swiatel, ktore moga go dosiegnac - piksel liczy tylko te
// swiatla, a nie wszystkie w scenie. Dzieki temu koszt rosnie z gestoscia swiatel, nie z ich liczba.
//
// Wszystko w przestrzeni renderowania (wzgledem floating origin). Shader wyznacza klaster tak samo:
// kafel z NDC pozycji (viewProj), plaster z log(glebokosci wzdluz kierunku patrzenia) - frame.glsl.
struct LightClusterDesc {
    glm::mat4 viewProj{1.0f};
    glm::vec3 cameraPos{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f}; // znormalizowany kierunek patrzenia
    float nearPlane = 0.1f;
    float farPlane = 2000.0f; // za tym swiatla nie sa liczone
    std::uint32_t tilesX = 16;
    std::uint32_t tilesY = 9;
    std::uint32_t slices = 24;
    std::uint32_t maxIndices = 1u << 17; // limit wpisow listy (nadmiar jest pomijany)
};

struct LightClusterGrid {
    std::uint32_t tilesX = 0, tilesY = 0, slices = 0;
    float depthScale = 0.0f; // plaster = floor(log(glebokosc) * depthScale + depthBias)
    float depthBias = 0.0f;
    std::vector<glm::uvec2> cells;      // na klaster: (poczatek w indices, liczba swiatel); x + y*tilesX + z*tilesX*tilesY
    std::vector<std::uint32_t> indices; // indeksy swiatel
    std::uint32_t dropped = 0;          // wpisy pominiete przez limit maxIndices

    [[nodiscard]] std::uint32_t cellIndex(std::uint32_t x, std::uint32_t y, std::uint32_t z) const {
        return x + y * tilesX + z * tilesX * tilesY;
    }
    // Klaster punktu (jak w shaderze); false, gdy punkt jest poza zasiegiem klastrow.
    [[nodiscard]] bool cellOf(const glm::mat4& viewProj, const glm::vec3& cameraPos, const glm::vec3& forward,
                              const glm::vec3& point, std::uint32_t& outCell) const;
};

// spheres: xyz = srodek swiatla, w = zasieg (m). Indeksy w wyniku odnosza sie do tej tablicy.
void buildLightClusters(const LightClusterDesc& desc, std::span<const glm::vec4> spheres, LightClusterGrid& out);

} // namespace kaput
