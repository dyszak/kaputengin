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
    // Odleglosc rysowania (m): dalej od kamery Part (i jego cien) nie jest rysowany; 0 = bez limitu
    // (male obiekty i tak znikaja, gdy sa mniejsze niz GraphicsSettings::minObjectSize ekranu).
    float drawDistance = 0.0f;
    // Material (obiekt z MaterialComponent) - wlasny shader; 0 = domyslny wyglad. Zob. docs/SHADERS.md.
    UUID material{0};
    // Wartosci parametrow materialu tylko dla tego Partu (pierwszenstwo przed wartosciami materialu).
    std::map<std::string, glm::vec4> materialParams;
};

// Skrypt Lua (jak Script w Roblox). Zwykle dziecko Partu - w skrypcie dostepny jako script.Parent.
// Uruchamiany tylko w trybie Graj (scripting::ScriptEngine), edytor go nie wykonuje.
struct ScriptComponent {
    std::string source;
    bool enabled = true;
};

// Material z wlasnym shaderem (docs/SHADERS.md): kod GLSL z funkcja surface(), wartosci parametrow
// (linie `uniform` w kodzie) i stan renderowania. Party wskazuja go przez PartComponent::material.
struct MaterialComponent {
    std::string source;
    std::map<std::string, glm::vec4> params; // wartosci ustawione w Wlasciwosciach / z Lua (reszta: domyslne z kodu)
    std::map<std::string, std::string> textures; // sampler2D: sciezki ustawione poza kodem (reszta: z kodu)
    bool transparent = false; // mieszanie alfa (Surface.alpha), rysowany po nieprzezroczystych
    bool doubleSided = false; // bez odrzucania tylnych scian
};

// Swiatlo (lampa): punktowe swieci we wszystkie strony, reflektor - stozkiem wzdluz osi -Z obiektu ("przod").
// Pozycja i kierunek z transformacji - jako dziecko Partu swieci z jego srodka i obraca sie razem z nim.
// Liczone na GPU w klastrach (math/LightClusters.h) - setki lamp w scenie sa w porzadku.
enum class LightType { Point, Spot };

struct LightComponent {
    LightType type = LightType::Point;
    glm::vec3 color{1.0f, 0.82f, 0.6f}; // jak na ekranie (cieple swiatlo zarowki)
    float brightness = 5.0f;            // jasnosc (w 1 m od lampy: tyle co pelne slonce x jasnosc)
    float range = 16.0f;                // zasieg w metrach - dalej swiatlo gasnie do zera
    float angle = 60.0f;                // reflektor: pelny kat stozka w stopniach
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
enum class ObjectClass { Folder, Part, Script, Material, Light };

} // namespace kaput::scene
