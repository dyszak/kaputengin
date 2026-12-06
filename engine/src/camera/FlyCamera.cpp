#include "kaput/camera/FlyCamera.h"

#include "kaput/platform/Input.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace kaput {

glm::vec3 FlyCamera::forward() const {
    const float yaw = glm::radians(yawDeg);
    const float pitch = glm::radians(pitchDeg);
    return glm::normalize(
        glm::vec3(std::cos(pitch) * std::cos(yaw), std::sin(pitch), std::cos(pitch) * std::sin(yaw)));
}

void FlyCamera::update(const Input& input, double dt, bool mouseLook) {
    if (mouseLook) {
        const glm::dvec2 d = input.mouseDelta();
        yawDeg += static_cast<float>(d.x) * sensitivity;
        pitchDeg -= static_cast<float>(d.y) * sensitivity;
        pitchDeg = std::clamp(pitchDeg, -89.0f, 89.0f);
        yawDeg = std::fmod(yawDeg, 360.0f);
    }

    if (input.scroll() != 0.0) {
        speed = std::clamp(speed * std::pow(1.25, input.scroll()), 1.0, 50000.0);
    }

    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const glm::vec3 fwd = forward();
    const glm::vec3 right = glm::normalize(glm::cross(fwd, up));

    glm::vec3 dir(0.0f);
    if (input.down(Key::W)) dir += fwd;
    if (input.down(Key::S)) dir -= fwd;
    if (input.down(Key::D)) dir += right;
    if (input.down(Key::A)) dir -= right;
    if (input.down(Key::E) || input.down(Key::Space)) dir += up;
    if (input.down(Key::Q)) dir -= up;
    if (glm::dot(dir, dir) < 1e-6f) return;

    double multiplier = 1.0;
    if (input.down(Key::LeftShift)) multiplier *= 10.0;
    if (input.down(Key::LeftControl)) multiplier *= 0.1;

    position += glm::dvec3(glm::normalize(dir)) * (speed * multiplier * dt);
}

glm::mat4 FlyCamera::view(const world::WorldPos& origin) const {
    const glm::vec3 eye(position - origin);
    return glm::lookAt(eye, eye + forward(), glm::vec3(0.0f, 1.0f, 0.0f));
}

glm::mat4 FlyCamera::projection(float aspect) const {
    // Reverse-Z: zamienione near/far -> bliskie obiekty maja glebie 1, dalekie 0.
    // Razem z buforem glebi float daje to niemal rowna precyzje na calym dystansie
    // (brak "migotania" terenu kilometry od kamery).
    return glm::perspectiveRH_ZO(glm::radians(fovDeg), aspect, farPlane, nearPlane);
}

} // namespace kaput
