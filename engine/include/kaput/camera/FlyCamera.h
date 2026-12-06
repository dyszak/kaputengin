#pragma once

#include "kaput/world/WorldTypes.h"

#include <glm/glm.hpp>

namespace kaput {

class Input;

// Swobodna kamera (WASD + mysz). Pozycja w double - mozna odleciec tysiace km.
class FlyCamera {
public:
    world::WorldPos position{0.0, 100.0, 0.0};
    float yawDeg = -90.0f; // -90 = patrzy w -Z
    float pitchDeg = -10.0f;
    float fovDeg = 70.0f;
    float nearPlane = 0.1f;
    float farPlane = 50000.0f;
    double speed = 60.0;       // m/s
    float sensitivity = 0.1f;  // stopnie na piksel

    void update(const Input& input, double dt, bool mouseLook);

    [[nodiscard]] glm::vec3 forward() const;
    // Macierz widoku wzgledem floating origin.
    [[nodiscard]] glm::mat4 view(const world::WorldPos& origin) const;
    // Projekcja Vulkan z reverse-Z (glebia: 1 = near, 0 = far).
    [[nodiscard]] glm::mat4 projection(float aspect) const;
};

} // namespace kaput
