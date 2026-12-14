#pragma once

#include "kaput/math/Ray.h"
#include "kaput/scene/Components.h"

#include <cstdint>
#include <entt/entity/registry.hpp>
#include <optional>
#include <type_traits>
#include <string>
#include <unordered_map>
#include <vector>

namespace kaput::scene {

class Scene;

// Ustawienia calej sceny (w Roblox: Lighting, Terrain, Workspace.Camera).
struct LightingSettings {
    glm::vec3 sunDirection{0.4f, 0.8f, 0.3f};
    glm::vec3 skyColor{0.62f, 0.75f, 0.90f};
    float fogDensity = 1.0f / 2600.0f;
    float ambient = 0.35f;
    bool shadows = true;          // cienie slonca (kaskadowe)
    float shadowDistance = 350.0f; // zasieg cieni od kamery (m)
    float cloudCover = 0.4f;       // zachmurzenie: 0 = bezchmurnie, 1 = pochmurno
    float cloudSpeed = 10.0f;      // predkosc wiatru niosacego chmury (m/s)
};

// Wyglad koncowego obrazu (jak Post Process Volume w UE / efekty Lighting w Roblox): ekspozycja, bloom,
// korekcja koloru. Obraz sceny jest liczony w HDR, te ustawienia decyduja, jak trafia na ekran.
struct PostProcessSettings {
    bool autoExposure = true; // adaptacja do jasnosci sceny (jak oko)
    float exposure = 0.0f;    // kompensacja w EV: +1 = 2x jasniej
    float bloom = 0.6f;       // poswiata jasnych miejsc (0 = brak)
    float contrast = 1.0f;
    float saturation = 1.0f;
    float temperature = 0.0f; // -1 zimno .. 1 cieplo
    float vignette = 0.25f;   // przyciemnienie rogow
};

struct TerrainSettings {
    bool enabled = true;
    std::uint32_t seed = 20261206;
    int viewDistance = 12; // w chunkach
    bool water = true;     // morze na poziomie 0
    glm::vec3 waterColor{0.05f, 0.20f, 0.28f};
    float waterOpacity = 0.8f;
    float waterWaves = 0.35f; // stan morza: 0 = gladko, 1 = sztorm (wysokie fale, biale grzywy)
    bool grass = true;          // trawa na terenie (gestosc i zasieg: ustawienia grafiki)
    float grassHeight = 0.5f;   // srednia wysokosc zdzbla (m)
    float wind = 0.4f;          // wiatr w trawie i koronach drzew: 0 = cisza, 1 = wichura
    bool trees = true;          // drzewa i krzewy na terenie (zasieg i szczegolowosc: ustawienia grafiki)
    float forestDensity = 1.0f; // gestosc lasu: 0 = bez drzew, 1 = naturalna, 2 = gesty las (world::kMaxForestDensity)
};

// Fizyka sceny (w Eksploratorze: "Physics").
struct PhysicsSceneSettings {
    glm::dvec3 gravity{0.0, -9.81, 0.0};
    double fallenPartsDestroyHeight = -1000.0;
};

// Postac gracza w trybie Graj (w Eksploratorze: "Player"); w Lua: player.walkSpeed itd.
struct PlayerSettings {
    double walkSpeed = 7.0;   // m/s
    double jumpSpeed = 7.5;   // m/s w gore przy skoku
    double height = 1.8;      // m
    double radius = 0.4;      // m
    double maxSlopeDeg = 50.0;
};

struct CameraSettings {
    world::WorldPos position{0.0, 150.0, 0.0};
    float yawDeg = -90.0f;
    float pitchDeg = -15.0f;
};

struct SceneSettings {
    std::string name = "Untitled";
    LightingSettings lighting;
    PostProcessSettings post;
    TerrainSettings terrain;
    PhysicsSceneSettings physics;
    PlayerSettings player;
    CameraSettings camera; // ostatnia pozycja kamery edytora
};

// Lekki uchwyt do encji (kopiuj swobodnie). Nie przechowuj go dluzej niz zyje encja -
// trwale referencje trzymaj jako UUID.
class Entity {
public:
    Entity() = default;
    Entity(entt::entity handle, Scene* scene) : m_handle(handle), m_scene(scene) {}

    [[nodiscard]] bool valid() const;
    explicit operator bool() const { return valid(); }

    template <class T, class... Args>
    T& add(Args&&... args);
    template <class T>
    [[nodiscard]] T& get();
    template <class T>
    [[nodiscard]] const T& get() const;
    template <class T>
    [[nodiscard]] bool has() const;
    template <class T>
    void remove();

    [[nodiscard]] UUID id() const { return get<IdComponent>().id; }
    [[nodiscard]] std::string& name() { return get<NameComponent>().name; }
    [[nodiscard]] const std::string& name() const { return get<NameComponent>().name; }
    [[nodiscard]] TransformComponent& transform() { return get<TransformComponent>(); }
    [[nodiscard]] Entity parent() const;
    [[nodiscard]] ObjectClass objectClass() const;
    [[nodiscard]] const std::vector<entt::entity>& children() const { return get<HierarchyComponent>().children; }

    [[nodiscard]] entt::entity handle() const { return m_handle; }
    [[nodiscard]] Scene* scene() const { return m_scene; }

    friend bool operator==(const Entity& a, const Entity& b) {
        return a.m_handle == b.m_handle && a.m_scene == b.m_scene;
    }

private:
    entt::entity m_handle{entt::null};
    Scene* m_scene = nullptr;
};

struct RaycastHit {
    Entity entity;
    double distance = 0.0;
};

// Dziennik zmian (1.8c): encje, ktorych Transform / Part / hierarchia mogly sie zmienic od ostatniego
// Scene::takeChanges (zapis przez Entity::get<T>() bez const, transform(), add/remove komponentow, usuniecie).
// Jeden odbiorca na scene (renderer Partow). all = trzeba przejrzec wszystko (nowa scena, clear, przepelnienie).
// Encje moga sie powtarzac; zmiana rodzica dotyczy tez potomkow (odbiorca przechodzi poddrzewo).
struct SceneChanges {
    std::vector<entt::entity> entities;
    bool all = true;
};

// Scena: rejestr encji (EnTT) + drzewo hierarchii + ustawienia.
class Scene {
public:
    Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    Entity createEntity(const std::string& name, Entity parent = {}, UUID id = UUID());
    // Tworzy "Part" (widoczny ksztalt) - skrot dla createEntity + PartComponent.
    Entity createPart(const std::string& name, geometry::PrimitiveShape shape, Entity parent = {});
    // Tworzy skrypt Lua (ScriptComponent), zwykle jako dziecko Partu.
    Entity createScript(const std::string& name, const std::string& source, Entity parent = {});
    // Tworzy material z wlasnym shaderem (MaterialComponent).
    Entity createMaterial(const std::string& name, const std::string& source, Entity parent = {});
    // Tworzy swiatlo (LightComponent); reflektor domyslnie swieci w dol.
    Entity createLight(const std::string& name, LightType type, Entity parent = {});
    void destroyEntity(Entity entity); // usuwa tez wszystkie dzieci
    Entity duplicate(Entity entity);   // gleboka kopia z nowymi UUID, ten sam rodzic
    void clear();

    // Zwraca false, jesli zmiana stworzylaby cykl (np. rodzic do wlasnego dziecka).
    bool setParent(Entity child, Entity newParent, bool keepWorldTransform = true);
    [[nodiscard]] bool isAncestorOf(Entity ancestor, Entity entity) const;

    [[nodiscard]] Entity findById(UUID id);
    [[nodiscard]] Entity wrap(entt::entity handle) { return {handle, this}; }
    [[nodiscard]] const std::vector<entt::entity>& roots() const { return m_roots; }
    [[nodiscard]] std::size_t entityCount() const { return m_byId.size(); }

    [[nodiscard]] glm::dmat4 worldMatrix(Entity entity) const;
    void setWorldMatrix(Entity entity, const glm::dmat4& world);

    // Najblizszy trafiony Part (dokladnie dla kuli, OBB dla pozostalych ksztaltow).
    [[nodiscard]] std::optional<RaycastHit> raycast(const Ray& ray);

    // Dziennik zmian (SceneChanges). Kod piszacy wprost przez registry() (view, get) musi wolac touch.
    void touch(entt::entity entity) {
        if (m_changes.all) return;
        m_changes.entities.push_back(entity);
        if (m_changes.entities.size() > 4 * m_byId.size() + 4096) touchAll(); // nikt nie odbiera - nie rosnij
    }
    void touchAll() {
        m_changes.all = true;
        m_changes.entities.clear();
    }
    [[nodiscard]] SceneChanges takeChanges() {
        SceneChanges out = std::move(m_changes);
        m_changes = SceneChanges{{}, false};
        return out;
    }

    [[nodiscard]] entt::registry& registry() { return m_registry; }
    [[nodiscard]] const entt::registry& registry() const { return m_registry; }
    [[nodiscard]] SceneSettings& settings() { return m_settings; }
    [[nodiscard]] const SceneSettings& settings() const { return m_settings; }

private:
    std::vector<entt::entity>& siblingList(entt::entity parent);
    void detach(entt::entity entity);
    Entity duplicateRecursive(Entity source, Entity parent);
    void onTracked(entt::registry&, entt::entity entity) { touch(entity); }

    entt::registry m_registry;
    SceneChanges m_changes;
    std::vector<entt::entity> m_roots;
    std::unordered_map<UUID, entt::entity> m_byId;
    SceneSettings m_settings;
};

// --- implementacja szablonow Entity ---

inline bool Entity::valid() const { return m_scene && m_scene->registry().valid(m_handle); }

template <class T, class... Args>
T& Entity::add(Args&&... args) {
    return m_scene->registry().emplace_or_replace<T>(m_handle, std::forward<Args>(args)...);
}
template <class T>
T& Entity::get() {
    // Dostep do zapisu - mozliwa zmiana (dziennik zmian renderera).
    if constexpr (std::is_same_v<T, TransformComponent> || std::is_same_v<T, PartComponent> ||
                  std::is_same_v<T, HierarchyComponent>)
        m_scene->touch(m_handle);
    return m_scene->registry().get<T>(m_handle);
}
template <class T>
const T& Entity::get() const {
    return m_scene->registry().get<T>(m_handle);
}
template <class T>
bool Entity::has() const {
    return m_scene->registry().all_of<T>(m_handle);
}
template <class T>
void Entity::remove() {
    m_scene->registry().remove<T>(m_handle);
}

inline Entity Entity::parent() const { return {get<HierarchyComponent>().parent, m_scene}; }

inline ObjectClass Entity::objectClass() const {
    if (has<PartComponent>()) return ObjectClass::Part;
    if (has<ScriptComponent>()) return ObjectClass::Script;
    if (has<MaterialComponent>()) return ObjectClass::Material;
    if (has<LightComponent>()) return ObjectClass::Light;
    return ObjectClass::Folder;
}

inline const char* className(ObjectClass c) {
    switch (c) {
    case ObjectClass::Part: return "Part";
    case ObjectClass::Script: return "Script";
    case ObjectClass::Material: return "Material";
    case ObjectClass::Light: return "Light";
    default: return "Folder";
    }
}

} // namespace kaput::scene
