#pragma once

#include <cstdint>
#include <glm/glm.hpp>

namespace kaput::world {

// Drzewo lub krzew w chunku (world/Vegetation.h: placeTrees). Uklad zgodny z buforem GPU (TreeRenderer).
struct TreeInstance {
    glm::vec3 position{0.0f}; // wzgledem naroznika chunka (y na siatce chunka)
    float scale = 1.0f;
    float rotation = 0.0f;    // wokol Y (rad)
    std::uint32_t kind = 0;   // geometry::generateTree(kind, ...)
    float presence = 0.0f;    // rosnie, gdy presence < gestosc lasu
    float tint = 0.0f;        // 0..1 odcien korony
};
static_assert(sizeof(TreeInstance) == 32, "TreeInstance trafia wprost do bufora GPU (TreeRenderer)");


} // namespace kaput::world
