#pragma once

#include <array>
#include <glm/glm.hpp>

namespace kaput {

// Bryla widzenia kamery (6 plaszczyzn) do odrzucania niewidocznych chunkow.
// Dziala w przestrzeni renderowania (wzgledem floating origin), wiec float wystarcza.
struct Frustum {
    std::array<glm::vec4, 6> planes{}; // xyz = normalna (do wnetrza), w = odleglosc

    static Frustum fromMatrix(const glm::mat4& viewProj);

    [[nodiscard]] bool intersectsAabb(const glm::vec3& min, const glm::vec3& max) const;
};

} // namespace kaput
