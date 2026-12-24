#include "kaput/math/ShadowClipmap.h"

#include <algorithm>
#include <cmath>

namespace kaput {

namespace {
constexpr double kSunTolerance = 1.4e-7; // 1 - cos(0.03 stopnia): mniejszy ruch slonca nie zmienia tresci stron
}

bool ShadowClipmap::update(const glm::vec3& sun, const glm::dvec3& camera, const glm::dvec3& floatingOrigin) {
    bool reset = !m_valid;
    const glm::dvec3 wanted = glm::normalize(glm::dvec3(sun));
    if (reset || 1.0 - glm::dot(wanted, m_sun) > kSunTolerance) {
        m_sun = wanted;
        const glm::dvec3 ref = std::abs(m_sun.y) > 0.99 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(0.0, 1.0, 0.0);
        m_right = glm::normalize(glm::cross(ref, m_sun));
        m_up = glm::cross(m_sun, m_right);
        reset = true;
    }
    const double z = glm::dot(m_sun, camera);
    if (reset || std::abs(z - m_depthCenter) > 1.5 * vsm::kDepthSnap) { // histereza: przesuniecie zakresu uniewaznia strony
        m_depthCenter = std::round(z / vsm::kDepthSnap) * vsm::kDepthSnap;
        reset = true;
    }
    m_depth = glm::vec4(glm::vec3(m_sun / vsm::kDepthRange),
                        static_cast<float>(0.5 + (glm::dot(m_sun, floatingOrigin) - m_depthCenter) / vsm::kDepthRange));
    const glm::dvec2 cam(glm::dot(m_right, camera), glm::dot(m_up, camera));
    const glm::dvec2 org(glm::dot(m_right, floatingOrigin), glm::dot(m_up, floatingOrigin));
    for (std::uint32_t k = 0; k < vsm::kLevels; ++k) {
        const double texel = shadowClipTexel(k), page = shadowClipPage(k);
        ShadowClipLevel& l = m_levels[k];
        const glm::dvec2 first = glm::floor(cam / page) - static_cast<double>(vsm::kWindow / 2);
        l.origin = glm::ivec2(first);
        const glm::dvec2 offset = (org - first * page) / texel;
        l.x = glm::vec4(glm::vec3(m_right / texel), static_cast<float>(offset.x));
        l.y = glm::vec4(glm::vec3(m_up / texel), static_cast<float>(offset.y));
    }
    m_valid = true;
    return reset;
}

glm::ivec4 ShadowClipmap::pageRect(std::uint32_t level, const glm::vec3& center, float radius) const {
    const ShadowClipLevel& l = m_levels[level];
    const glm::vec2 c(glm::dot(glm::vec3(l.x), center) + l.x.w, glm::dot(glm::vec3(l.y), center) + l.y.w);
    const float r = radius / static_cast<float>(shadowClipTexel(level)) + static_cast<float>(vsm::kPageBorder);
    const float page = static_cast<float>(vsm::kPageContent);
    return {glm::ivec2(glm::floor((c - r) / page)), glm::ivec2(glm::floor((c + r) / page))};
}

std::uint32_t shadowClipLevel(float distance, float pixelAngle, float quality) {
    const float texels = distance * pixelAngle / (quality * static_cast<float>(vsm::kFinestTexel));
    const float k = std::floor(std::log2(std::max(texels, 1.0f)));
    return static_cast<std::uint32_t>(std::min(k, static_cast<float>(vsm::kLevels - 1)));
}

std::uint32_t shadowPageSlot(std::uint32_t level, glm::ivec2 p) {
    constexpr int mask = static_cast<int>(vsm::kWindow) - 1;
    return (level * vsm::kWindow + static_cast<std::uint32_t>(p.y & mask)) * vsm::kWindow + static_cast<std::uint32_t>(p.x & mask);
}

} // namespace kaput
