#pragma once

#include <cstdint>
#include <glm/glm.hpp>

namespace kaput::world {

// Drzewo lub krzew w chunku (world/Vegetation.h: placeTree) - po stronie CPU (fizyka, testy); renderer liczy
// te same drzewa na GPU (shaders/common/forest.glsl), bez tych danych.
struct TreeInstance {
    glm::vec3 position{0.0f}; // wzgledem naroznika chunka (y na siatce chunka)
    float scale = 1.0f;
    float rotation = 0.0f;    // wokol Y (rad)
    std::uint32_t kind = 0;   // gatunek rozmieszczenia * kTreeVariants + odmiana (losowanie placeTree)
    float presence = 0.0f;    // rosnie, gdy presence < gestosc lasu
    float tint = 0.0f;        // 0..1 odcien korony
    std::uint32_t geoKind = 0; // drzewo geometryczne (1.9b): geometry::TreeType * kTreeTypeVariants + odmiana
};


} // namespace kaput::world
