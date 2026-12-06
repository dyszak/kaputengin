#include "kaput/scene/SceneSerializer.h"

#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace kaput::scene {
namespace {

using nlohmann::json;

json vec3ToJson(const glm::dvec3& v) { return json::array({v.x, v.y, v.z}); }
json vec3ToJson(const glm::vec3& v) { return json::array({v.x, v.y, v.z}); }

template <class V>
V vec3FromJson(const json& j, const V& fallback) {
    if (!j.is_array() || j.size() != 3) return fallback;
    using T = typename V::value_type;
    return V(j[0].get<T>(), j[1].get<T>(), j[2].get<T>());
}

void writeEntity(const Scene& scene, entt::entity handle, json& out) {
    const auto& reg = scene.registry();
    const auto& t = reg.get<TransformComponent>(handle);
    const auto& h = reg.get<HierarchyComponent>(handle);

    json e;
    e["id"] = reg.get<IdComponent>(handle).id.value();
    e["name"] = reg.get<NameComponent>(handle).name;
    e["parent"] = h.parent == entt::null ? 0 : reg.get<IdComponent>(h.parent).id.value();
    e["transform"] = {
        {"position", vec3ToJson(t.position)},
        {"rotation", json::array({t.rotation.w, t.rotation.x, t.rotation.y, t.rotation.z})},
        {"scale", vec3ToJson(t.scale)},
    };
    if (const auto* part = reg.try_get<PartComponent>(handle)) {
        e["part"] = {
            {"shape", std::string(geometry::primitiveName(part->shape))},
            {"color", vec3ToJson(part->color)},
            {"anchored", part->anchored},
            {"canCollide", part->canCollide},
        };
    }
    if (const auto* script = reg.try_get<ScriptComponent>(handle)) {
        e["script"] = {{"source", script->source}, {"enabled", script->enabled}};
    }
    out.push_back(std::move(e));

    // Dzieci po rodzicu (w kolejnosci z Eksploratora), zeby odczyt mogl je od razu podpiac.
    for (entt::entity child : h.children) writeEntity(scene, child, out);
}

} // namespace

std::string SceneSerializer::toJson(const Scene& scene) {
    const auto& s = scene.settings();
    json root;
    root["format"] = "kaputengin.scene";
    root["version"] = kFormatVersion;
    root["name"] = s.name;
    root["lighting"] = {
        {"sunDirection", vec3ToJson(s.lighting.sunDirection)},
        {"skyColor", vec3ToJson(s.lighting.skyColor)},
        {"fogDensity", s.lighting.fogDensity},
        {"ambient", s.lighting.ambient},
    };
    root["terrain"] = {
        {"enabled", s.terrain.enabled},
        {"seed", s.terrain.seed},
        {"viewDistance", s.terrain.viewDistance},
    };
    root["camera"] = {
        {"position", vec3ToJson(s.camera.position)},
        {"yaw", s.camera.yawDeg},
        {"pitch", s.camera.pitchDeg},
    };

    json entities = json::array();
    for (entt::entity e : scene.roots()) writeEntity(scene, e, entities);
    root["entities"] = std::move(entities);
    return root.dump(2);
}

bool SceneSerializer::fromJson(Scene& scene, const std::string& text, std::string* error) {
    try {
        const json root = json::parse(text);
        if (root.value("format", "") != "kaputengin.scene") throw std::runtime_error("not a kaputengin scene");
        if (root.value("version", 0) > kFormatVersion) throw std::runtime_error("scene from a newer engine version");

        scene.clear();
        SceneSettings& s = scene.settings();
        s = SceneSettings{};
        s.name = root.value("name", "Untitled");

        if (const auto it = root.find("lighting"); it != root.end()) {
            s.lighting.sunDirection = vec3FromJson(it->value("sunDirection", json()), s.lighting.sunDirection);
            s.lighting.skyColor = vec3FromJson(it->value("skyColor", json()), s.lighting.skyColor);
            s.lighting.fogDensity = it->value("fogDensity", s.lighting.fogDensity);
            s.lighting.ambient = it->value("ambient", s.lighting.ambient);
        }
        if (const auto it = root.find("terrain"); it != root.end()) {
            s.terrain.enabled = it->value("enabled", s.terrain.enabled);
            s.terrain.seed = it->value("seed", s.terrain.seed);
            s.terrain.viewDistance = it->value("viewDistance", s.terrain.viewDistance);
        }
        if (const auto it = root.find("camera"); it != root.end()) {
            s.camera.position = vec3FromJson(it->value("position", json()), s.camera.position);
            s.camera.yawDeg = it->value("yaw", s.camera.yawDeg);
            s.camera.pitchDeg = it->value("pitch", s.camera.pitchDeg);
        }

        for (const json& e : root.value("entities", json::array())) {
            const UUID id(e.at("id").get<std::uint64_t>());
            const std::uint64_t parentId = e.value("parent", std::uint64_t{0});
            Entity parent = parentId ? scene.findById(UUID(parentId)) : Entity{};

            Entity entity = scene.createEntity(e.value("name", "Object"), parent, id);
            if (const auto t = e.find("transform"); t != e.end()) {
                auto& tr = entity.transform();
                tr.position = vec3FromJson(t->value("position", json()), tr.position);
                tr.scale = vec3FromJson(t->value("scale", json()), tr.scale);
                const json r = t->value("rotation", json());
                if (r.is_array() && r.size() == 4) {
                    const glm::dquat q(r[0].get<double>(), r[1].get<double>(), r[2].get<double>(),
                                       r[3].get<double>());
                    // Normalizuj tylko gdy trzeba - inaczej zapis->odczyt->zapis nie bylby identyczny.
                    tr.rotation = std::abs(glm::length(q) - 1.0) > 1e-9 ? glm::normalize(q) : q;
                }
            }
            if (const auto p = e.find("part"); p != e.end()) {
                PartComponent part;
                geometry::primitiveFromName(p->value("shape", "Block"), part.shape);
                part.color = vec3FromJson(p->value("color", json()), part.color);
                part.anchored = p->value("anchored", true);
                part.canCollide = p->value("canCollide", true);
                entity.add<PartComponent>(part);
            }
            if (const auto sc = e.find("script"); sc != e.end()) {
                ScriptComponent script;
                script.source = sc->value("source", std::string());
                script.enabled = sc->value("enabled", true);
                entity.add<ScriptComponent>(script);
            }
        }
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return false;
    }
}

bool SceneSerializer::saveToFile(const Scene& scene, const std::filesystem::path& path, std::string* error) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        if (error) *error = "cannot open file for writing: " + path.string();
        return false;
    }
    file << toJson(scene);
    return static_cast<bool>(file);
}

bool SceneSerializer::loadFromFile(Scene& scene, const std::filesystem::path& path, std::string* error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error) *error = "cannot open file: " + path.string();
        return false;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return fromJson(scene, buffer.str(), error);
}

} // namespace kaput::scene
