#pragma once

// Komponenty sceny. Model jest podobny do Roblox Studio:
//   - kazdy obiekt ma Id, Name, Transform i Hierarchy (drzewo rodzic/dzieci w Eksploratorze),
//   - "Part" (PartComponent) to widoczny ksztalt: blok, kula, walec, klin, plaszczyzna,
//   - obiekt bez Part to "Folder" - sluzy do grupowania.
// Nowy komponent: dodaj strukture tutaj, obsluz go w SceneSerializer i w panelu Wlasciwosci.

#include "kaput/core/UUID.h"
#include "kaput/geometry/Primitives.h"
#include "kaput/world/WorldTypes.h"

#include <entt/entity/entity.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string>
#include <vector>

namespace kaput::scene {

struct IdComponent {
    UUID id;
};

struct NameComponent {
    std::string name;
};

// Transformacja lokalna (wzgledem rodzica). Wszystko w double: obiekty moga stac
// tysiace kilometrow od srodka swiata.
struct TransformComponent {
    world::WorldPos position{0.0};
    glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
    glm::dvec3 scale{1.0}; // w Roblox: "Size" - rozmiar w metrach

    [[nodiscard]] glm::dmat4 localMatrix() const;
};

struct HierarchyComponent {
    entt::entity parent{entt::null};
    std::vector<entt::entity> children; // kolejnosc jak w Eksploratorze
};

struct PartComponent {
    geometry::PrimitiveShape shape = geometry::PrimitiveShape::Block;
    glm::vec3 color{0.64f, 0.64f, 0.66f};
};

} // namespace kaput::scene
