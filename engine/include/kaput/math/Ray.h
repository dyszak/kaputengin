#pragma once

#include <glm/glm.hpp>
#include <optional>

namespace kaput {

// Promien w double (pozycje swiata). direction powinien byc znormalizowany.
struct Ray {
    glm::dvec3 origin{0.0};
    glm::dvec3 direction{0.0, 0.0, -1.0};

    [[nodiscard]] glm::dvec3 at(double t) const { return origin + direction * t; }
};

// Przeciecie z AABB; zwraca odleglosc t >= 0 (lub brak). Promien z wnetrza: t = 0.
std::optional<double> intersectAabb(const Ray& ray, const glm::dvec3& min, const glm::dvec3& max);

// Przeciecie ze sfera; zwraca najblizsze t >= 0 (lub brak).
std::optional<double> intersectSphere(const Ray& ray, const glm::dvec3& center, double radius);

// Promien z kamery przez punkt ekranu. ndc w zakresie [-1, 1] (x w prawo, y w gore).
// invViewProj odwraca macierz projekcja*widok (reverse-Z: near = glebia 1).
// cameraOffset: przesuniecie przestrzeni renderowania (floating origin) - dodawane do wyniku.
Ray screenRay(const glm::vec2& ndc, const glm::mat4& invViewProj, const glm::dvec3& cameraOffset);

} // namespace kaput
