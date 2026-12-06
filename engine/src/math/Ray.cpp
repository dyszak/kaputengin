#include "kaput/math/Ray.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace kaput {

std::optional<double> intersectAabb(const Ray& ray, const glm::dvec3& min, const glm::dvec3& max) {
    double tMin = 0.0;
    double tMax = std::numeric_limits<double>::max();
    for (int axis = 0; axis < 3; ++axis) {
        const double o = ray.origin[axis];
        const double d = ray.direction[axis];
        if (std::abs(d) < 1e-12) {
            if (o < min[axis] || o > max[axis]) return std::nullopt;
            continue;
        }
        double t1 = (min[axis] - o) / d;
        double t2 = (max[axis] - o) / d;
        if (t1 > t2) std::swap(t1, t2);
        tMin = std::max(tMin, t1);
        tMax = std::min(tMax, t2);
        if (tMin > tMax) return std::nullopt;
    }
    return tMin;
}

std::optional<double> intersectSphere(const Ray& ray, const glm::dvec3& center, double radius) {
    const glm::dvec3 oc = ray.origin - center;
    const double a = glm::dot(ray.direction, ray.direction);
    const double b = glm::dot(oc, ray.direction);
    const double c = glm::dot(oc, oc) - radius * radius;
    const double disc = b * b - a * c;
    if (disc < 0.0) return std::nullopt;
    const double sq = std::sqrt(disc);
    double t = (-b - sq) / a;
    if (t < 0.0) t = (-b + sq) / a;
    if (t < 0.0) return std::nullopt;
    return t;
}

Ray screenRay(const glm::vec2& ndc, const glm::mat4& invViewProj, const glm::dvec3& cameraOffset) {
    // Reverse-Z: glebia 1 = plaszczyzna bliska, 0.5 = gdzies dalej.
    glm::vec4 nearPoint = invViewProj * glm::vec4(ndc, 1.0f, 1.0f);
    glm::vec4 farPoint = invViewProj * glm::vec4(ndc, 0.5f, 1.0f);
    nearPoint /= nearPoint.w;
    farPoint /= farPoint.w;

    Ray ray;
    ray.origin = cameraOffset + glm::dvec3(glm::vec3(nearPoint));
    ray.direction = glm::normalize(glm::dvec3(glm::vec3(farPoint) - glm::vec3(nearPoint)));
    return ray;
}

} // namespace kaput
