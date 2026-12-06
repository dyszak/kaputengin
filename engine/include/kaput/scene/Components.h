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
#include <map>
#include <string>
#include <variant>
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
    // Fizyka (jak w Roblox). Zakotwiczony Part stoi w miejscu (ale moze go przesuwac skrypt/gizmo),
    // niezakotwiczony spada i zderza sie z innymi. W edytorze domyslnie true, w Instance.new - false.
    bool anchored = true;
    bool canCollide = true;
    // Miejsce na przyszly material (wlasny shader uzytkownika) - zob. docs/SHADERS.md.
};

// Skrypt Lua (jak Script w Roblox). Zwykle dziecko Partu - w skrypcie dostepny jako script.Parent.
// Uruchamiany tylko w trybie Graj (scripting::ScriptEngine), edytor go nie wykonuje.
struct ScriptComponent {
    std::string source;
    bool enabled = true;
};

// Wlasne dane obiektu (w Lua: obj.attrs.hp = 100). Zapisywane w scenie i kopiowane przy duplikowaniu.
struct AttributeColor {
    glm::vec3 rgb{1.0f};
    friend bool operator==(const AttributeColor&, const AttributeColor&) = default;
};
using AttributeValue = std::variant<double, bool, std::string, glm::dvec3, AttributeColor>;

struct AttributesComponent {
    std::map<std::string, AttributeValue> values; // posortowane -> stabilny zapis
};

// Nazwa klasy jak w Roblox (Part / Script / Folder) - uzywana w edytorze i API Lua.
enum class ObjectClass { Folder, Part, Script };

} // namespace kaput::scene
