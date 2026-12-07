#include "kaput/math/ShadowCascades.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace kaput {

ShadowCascades computeShadowCascades(const ShadowCascadeDesc& d) {
    ShadowCascades out;
    const glm::mat4 invView = glm::inverse(d.view);
    const glm::vec3 eye(invView[3]);
    const glm::vec3 forward = -glm::normalize(glm::vec3(invView[2]));
    const float tanY = std::tan(d.fovYRadians * 0.5f);
    const float tanX = tanY * d.aspect;

    const glm::vec3 sun = glm::normalize(d.sunDirection);
    const glm::vec3 lightUp = std::abs(sun.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const float n = std::max(d.nearPlane, 0.01f);
    const float f = std::max(d.distance, n + 1.0f);
    const auto size = static_cast<float>(std::max<std::uint32_t>(d.mapSize, 1));

    float previous = n;
    for (int i = 0; i < ShadowCascades::kCount; ++i) {
        const float t = static_cast<float>(i + 1) / ShadowCascades::kCount;
        const float logSplit = n * std::pow(f / n, t);
        const float linSplit = n + (f - n) * t;
        const float split = d.lambda * logSplit + (1.0f - d.lambda) * linSplit;
        out.splits[i] = split;

        // Kula opisana na kawalku bryly [previous, split]: srodek na osi kamery, promien do najdalszego naroznika.
        // Promien zalezy tylko od fov/aspect/odleglosci - nie zmienia sie przy obrocie kamery.
        const float a = previous, b = split;
        const float k2 = tanX * tanX + tanY * tanY;
        // srodek na osi w odleglosci c, rownowaga odleglosci do naroznikow bliskiego i dalekiego (ograniczona do [a, b])
        const float c = std::clamp(0.5f * (a + b) * (1.0f + k2), a, b);
        const float radiusNear = std::sqrt((c - a) * (c - a) + a * a * k2);
        const float radiusFar = std::sqrt((b - c) * (b - c) + b * b * k2);
        float radius = std::max(radiusNear, radiusFar);
        radius = std::ceil(radius * 16.0f) / 16.0f; // stabilny rozmiar mimo bledow zaokraglen
        const glm::vec3 center = eye + forward * c;

        const float depthRange = 2.0f * radius + d.casterMargin;
        const glm::vec3 lightEye = center + sun * (radius + d.casterMargin);
        const glm::mat4 lightView = glm::lookAt(lightEye, center, lightUp);
        // Reverse-Z w ortho: bliska plaszczyzna (od slonca) -> 1, daleka -> 0.
        glm::mat4 proj = glm::orthoRH_ZO(-radius, radius, -radius, radius, depthRange, 0.0f);
        glm::mat4 m = proj * lightView;

        // Przesuniecie o cale teksele: punkt (0,0,0) przestrzeni renderowania trafia zawsze w ten sam ulamek teksela.
        glm::vec4 o = m * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        o *= size * 0.5f;
        const glm::vec2 snapped(std::round(o.x), std::round(o.y));
        const glm::vec2 delta = (snapped - glm::vec2(o)) * (2.0f / size);
        proj[3][0] += delta.x;
        proj[3][1] += delta.y;
        m = proj * lightView;

        out.viewProj[i] = m;
        out.texel[i] = 2.0f * radius / size;
        Frustum frustum = Frustum::fromMatrix(m);
        frustum.planes[5] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f); // od strony slonca nie odrzucamy (depth clamp)
        out.casterFrustum[i] = frustum;
        previous = split;
    }
    return out;
}

} // namespace kaput
