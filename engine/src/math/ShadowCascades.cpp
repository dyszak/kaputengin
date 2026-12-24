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

std::uint32_t shadowReceiverMask(const ShadowCascades& cascades, const glm::mat4& viewProj, const glm::vec3& camera,
                                 const glm::vec3& sunDirection, const glm::vec3& center, float radius, bool foliage) {
    constexpr float kReach = 4000.0f, kSampleTexels = 6.0f;
    const glm::vec3 sun = glm::normalize(sunDirection);
    const float slant = 1.0f / std::max(sun.y, 0.1f);
    const glm::vec3 end = center - sun * kReach;
    const glm::mat4 t = glm::transpose(viewProj);
    const glm::vec4 planes[5] = {t[3] + t[0], t[3] - t[0], t[3] + t[1], t[3] - t[1], t[3]};
    const float wide = radius + cascades.texel[3] * kSampleTexels;
    for (const glm::vec4& p : planes) {
        const glm::vec3 n(p);
        if (std::max(glm::dot(n, center), glm::dot(n, end)) + p.w < -wide * glm::length(n)) return 0;
    }
    const glm::vec3 ab = end - center;
    const float along = std::clamp(glm::dot(camera - center, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
    const float nearest = glm::length(center + ab * along - camera);
    const float farthest = foliage ? std::max(glm::length(center - camera),
                                              glm::length(center - sun * (kFoliageShadowReach * slant) - camera))
                                   : 1e30f;
    std::uint32_t mask = 0;
    for (int k = 0; k < ShadowCascades::kCount; ++k) {
        if (nearest - radius - cascades.texel[k] * kSampleTexels > cascades.splits[k]) continue;
        if (k > 0 && farthest + radius < cascades.splits[k - 1]) continue;
        const glm::mat4& sm = cascades.viewProj[static_cast<std::size_t>(k)];
        const glm::vec4 s = sm * glm::vec4(center, 1.0f);
        const float r = radius * glm::length(glm::vec3(sm[0][0], sm[1][0], sm[2][0]));
        if (std::abs(s.x) <= 1.0f + r && std::abs(s.y) <= 1.0f + r) mask |= 1u << k;
    }
    return mask;
}

} // namespace kaput
