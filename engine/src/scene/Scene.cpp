#include "kaput/scene/Scene.h"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>

namespace kaput::scene {

glm::dmat4 TransformComponent::localMatrix() const {
    return glm::translate(glm::dmat4(1.0), position) * glm::mat4_cast(rotation) *
           glm::scale(glm::dmat4(1.0), scale);
}

Scene::Scene() {
    // add/emplace_or_replace/remove/destroy - tez do dziennika zmian.
    m_registry.on_construct<PartComponent>().connect<&Scene::onTracked>(*this);
    m_registry.on_update<PartComponent>().connect<&Scene::onTracked>(*this);
    m_registry.on_destroy<PartComponent>().connect<&Scene::onTracked>(*this);
    m_registry.on_update<TransformComponent>().connect<&Scene::onTracked>(*this);
}

Entity Scene::createEntity(const std::string& name, Entity parent, UUID id) {
    const entt::entity handle = m_registry.create();
    m_registry.emplace<IdComponent>(handle, id);
    m_registry.emplace<NameComponent>(handle, name);
    m_registry.emplace<TransformComponent>(handle);
    auto& hierarchy = m_registry.emplace<HierarchyComponent>(handle);
    m_byId[id] = handle;

    const bool hasParent = parent.valid() && parent.scene() == this;
    hierarchy.parent = hasParent ? parent.handle() : entt::null;
    siblingList(hierarchy.parent).push_back(handle);
    return {handle, this};
}

Entity Scene::createPart(const std::string& name, geometry::PrimitiveShape shape, Entity parent) {
    Entity e = createEntity(name, parent);
    e.add<PartComponent>(PartComponent{.shape = shape});
    return e;
}

Entity Scene::createScript(const std::string& name, const std::string& source, Entity parent) {
    Entity e = createEntity(name, parent);
    e.add<ScriptComponent>(ScriptComponent{.source = source});
    return e;
}

Entity Scene::createMaterial(const std::string& name, const std::string& source, Entity parent) {
    Entity e = createEntity(name, parent);
    e.add<MaterialComponent>(MaterialComponent{.source = source});
    return e;
}

Entity Scene::createLight(const std::string& name, LightType type, Entity parent) {
    Entity e = createEntity(name, parent);
    e.add<LightComponent>(LightComponent{.type = type});
    // Reflektor swieci wzdluz -Z; obrot o -90 stopni wokol X kieruje go w dol.
    if (type == LightType::Spot) e.transform().rotation = glm::angleAxis(glm::radians(-90.0), glm::dvec3(1.0, 0.0, 0.0));
    return e;
}

std::vector<entt::entity>& Scene::siblingList(entt::entity parent) {
    if (parent == entt::null) return m_roots;
    return m_registry.get<HierarchyComponent>(parent).children;
}

void Scene::detach(entt::entity entity) {
    auto& list = siblingList(m_registry.get<HierarchyComponent>(entity).parent);
    std::erase(list, entity);
}

void Scene::destroyEntity(Entity entity) {
    if (!entity.valid() || entity.scene() != this) return;

    // Kopia listy dzieci - destroyEntity modyfikuje ja w trakcie.
    const std::vector<entt::entity> children = entity.children();
    for (entt::entity child : children) destroyEntity({child, this});

    detach(entity.handle());
    m_byId.erase(entity.id());
    m_registry.destroy(entity.handle());
}

void Scene::clear() {
    m_registry.clear();
    m_roots.clear();
    m_byId.clear();
    touchAll();
}

Entity Scene::duplicate(Entity entity) {
    if (!entity.valid()) return {};
    return duplicateRecursive(entity, entity.parent());
}

Entity Scene::duplicateRecursive(Entity source, Entity parent) {
    // Uwaga: kopie wartosci, nie referencje - emplace do tej samej puli EnTT moze ja realokowac.
    const std::string name = source.name();
    const TransformComponent transform = source.transform();
    Entity copy = createEntity(name, parent);
    copy.transform() = transform;
    if (source.has<PartComponent>()) {
        const PartComponent part = source.get<PartComponent>();
        copy.add<PartComponent>(part);
    }
    if (source.has<AttributesComponent>()) {
        const AttributesComponent attrs = source.get<AttributesComponent>();
        copy.add<AttributesComponent>(attrs);
    }
    if (source.has<ScriptComponent>()) {
        const ScriptComponent script = source.get<ScriptComponent>();
        copy.add<ScriptComponent>(script);
    }
    if (source.has<MaterialComponent>()) {
        const MaterialComponent material = source.get<MaterialComponent>();
        copy.add<MaterialComponent>(material);
    }
    if (source.has<LightComponent>()) {
        const LightComponent light = source.get<LightComponent>();
        copy.add<LightComponent>(light);
    }

    const std::vector<entt::entity> children = source.children();
    for (entt::entity child : children) duplicateRecursive({child, this}, copy);
    return copy;
}

bool Scene::isAncestorOf(Entity ancestor, Entity entity) const {
    if (!ancestor.valid() || !entity.valid()) return false;
    entt::entity current = m_registry.get<HierarchyComponent>(entity.handle()).parent;
    while (current != entt::null) {
        if (current == ancestor.handle()) return true;
        current = m_registry.get<HierarchyComponent>(current).parent;
    }
    return false;
}

bool Scene::setParent(Entity child, Entity newParent, bool keepWorldTransform) {
    if (!child.valid()) return false;
    if (newParent.valid() && (newParent == child || isAncestorOf(child, newParent))) return false;

    const glm::dmat4 world = worldMatrix(child);
    detach(child.handle());
    const entt::entity parentHandle = newParent.valid() ? newParent.handle() : entt::null;
    child.get<HierarchyComponent>().parent = parentHandle;
    siblingList(parentHandle).push_back(child.handle());

    if (keepWorldTransform) setWorldMatrix(child, world);
    return true;
}

Entity Scene::findById(UUID id) {
    auto it = m_byId.find(id);
    return it == m_byId.end() ? Entity{} : Entity{it->second, this};
}

glm::dmat4 Scene::worldMatrix(Entity entity) const {
    glm::dmat4 result = m_registry.get<TransformComponent>(entity.handle()).localMatrix();
    entt::entity parent = m_registry.get<HierarchyComponent>(entity.handle()).parent;
    while (parent != entt::null) {
        result = m_registry.get<TransformComponent>(parent).localMatrix() * result;
        parent = m_registry.get<HierarchyComponent>(parent).parent;
    }
    return result;
}

void Scene::setWorldMatrix(Entity entity, const glm::dmat4& world) {
    glm::dmat4 local = world;
    const Entity parent = entity.parent();
    if (parent.valid()) local = glm::inverse(worldMatrix(parent)) * world;

    glm::dvec3 scale, translation, skew;
    glm::dquat rotation;
    glm::dvec4 perspective;
    if (!glm::decompose(local, scale, rotation, translation, skew, perspective)) return;

    auto& t = entity.transform();
    t.position = translation;
    t.rotation = glm::normalize(rotation);
    t.scale = scale;
}

std::optional<RaycastHit> Scene::raycast(const Ray& ray) {
    std::optional<RaycastHit> best;
    for (auto [handle, part] : m_registry.view<PartComponent>().each()) {
        const Entity e{handle, this};
        const glm::dmat4 world = worldMatrix(e);
        const glm::dmat4 inv = glm::inverse(world);

        // Promien w przestrzeni lokalnej obiektu (jednostkowy ksztalt w [-0.5, 0.5]).
        Ray local;
        local.origin = glm::dvec3(inv * glm::dvec4(ray.origin, 1.0));
        local.direction = glm::dvec3(inv * glm::dvec4(ray.direction, 0.0));

        std::optional<double> tLocal;
        if (part.shape == geometry::PrimitiveShape::Sphere) {
            tLocal = intersectSphere(local, glm::dvec3(0.0), 0.5);
        } else if (part.shape == geometry::PrimitiveShape::Plane) {
            tLocal = intersectAabb(local, {-0.5, -0.01, -0.5}, {0.5, 0.01, 0.5});
        } else {
            tLocal = intersectAabb(local, glm::dvec3(-0.5), glm::dvec3(0.5));
        }
        if (!tLocal) continue;

        // Odleglosc w przestrzeni swiata (skala moze byc niejednorodna).
        const glm::dvec3 hitWorld = glm::dvec3(world * glm::dvec4(local.at(*tLocal), 1.0));
        const double distance = glm::length(hitWorld - ray.origin);
        if (!best || distance < best->distance) best = RaycastHit{e, distance};
    }
    return best;
}

} // namespace kaput::scene
