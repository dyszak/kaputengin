#pragma once

// Odrzucanie z odleglosci (distance culling), uzupelnienie frustum cullingu (Frustum): obiekt nie jest rysowany,
// gdy jest dalej niz jego odleglosc rysowania (PartComponent::drawDistance) albo na ekranie mniejszy niz prog
// (GraphicsSettings::minObjectSize). Bez Vulkan - testowane w tests/.

#include <glm/glm.hpp>

namespace kaput {

struct ObjectCulling {
    glm::vec3 camera{0.0f};     // kamera (ta sama przestrzen co AABB)
    float projScale = 0.0f;     // proj[1][1] = 1 / tan(fov / 2); 0 = bez odrzucania malych
    float minScreenSize = 0.0f; // najmniejsza srednica na ekranie (ulamek wysokosci ekranu); 0 = wylaczone
};

// Czy obiekt o AABB (min, max) jest widoczny z odleglosci: w drawDistance (0 = bez limitu) i nie mniejszy na
// ekranie niz minScreenSize. Odleglosc liczona do najblizszego punktu AABB (kamera w srodku = zawsze widoczny).
[[nodiscard]] inline bool visibleAtDistance(const ObjectCulling& culling, const glm::vec3& min, const glm::vec3& max,
                                            float drawDistance) {
    const float distance = glm::length(glm::clamp(culling.camera, min, max) - culling.camera);
    if (drawDistance > 0.0f && distance > drawDistance) return false;
    if (culling.projScale <= 0.0f || culling.minScreenSize <= 0.0f) return true;
    // Srednica na ekranie (ulamek wysokosci): (2r / d) / (2 tan(fov/2)) = r * projScale / d.
    const float radius = 0.5f * glm::length(max - min);
    return radius * culling.projScale >= culling.minScreenSize * distance;
}

} // namespace kaput
