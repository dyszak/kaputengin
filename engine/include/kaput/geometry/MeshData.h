#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace kaput::geometry {

// Wspolny format wierzcholka siatek statycznych (teren, prymitywy).
struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv{0.0f}; // wspolrzedne tekstury (prymitywy: 0..1 na scianie; teren: 0)
};

// Siatka po stronie CPU (przed wyslaniem na GPU).
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

} // namespace kaput::geometry
