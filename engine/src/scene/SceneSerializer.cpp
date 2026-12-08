#include "kaput/scene/SceneSerializer.h"

#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <type_traits>

namespace kaput::scene {
namespace {

using nlohmann::json;

json vec3ToJson(const glm::dvec3& v) { return json::array({v.x, v.y, v.z}); }
json vec3ToJson(const glm::vec3& v) { return json::array({v.x, v.y, v.z}); }

json paramsToJson(const std::map<std::string, glm::vec4>& params) {
    json out = json::object();
    for (const auto& [name, v] : params) out[name] = json::array({v.x, v.y, v.z, v.w});
    return out;
}

std::map<std::string, glm::vec4> paramsFromJson(const json& j) {
    std::map<std::string, glm::vec4> out;
    if (!j.is_object()) return out;
    for (const auto& [name, v] : j.items()) {
        if (!v.is_array() || v.size() != 4 || !v[0].is_number()) continue;
        out[name] = glm::vec4(v[0].get<float>(), v[1].get<float>(), v[2].get<float>(), v[3].get<float>());
    }
    return out;
}

json materialToJson(const MaterialComponent& material) {
    json m = {{"source", material.source},
              {"params", paramsToJson(material.params)},
              {"transparent", material.transparent},
              {"doubleSided", material.doubleSided}};
    if (!material.textures.empty()) m["textures"] = material.textures;
    return m;
}

MaterialComponent materialFromJson(const json& m) {
    MaterialComponent material;
    material.source = m.value("source", std::string());
    material.transparent = m.value("transparent", false);
    material.doubleSided = m.value("doubleSided", false);
    material.params = paramsFromJson(m.value("params", json::object()));
    if (const auto t = m.find("textures"); t != m.end() && t->is_object())
        for (const auto& [name, path] : t->items())
            if (path.is_string()) material.textures[name] = path.get<std::string>();
    return material;
}

template <class V>
V vec3FromJson(const json& j, const V& fallback) {
    if (!j.is_array() || j.size() != 3) return fallback;
    using T = typename V::value_type;
    return V(j[0].get<T>(), j[1].get<T>(), j[2].get<T>());
}

// Atrybuty: liczba / bool / tekst wprost, wektor i kolor jako {"vec3": [...]} / {"color": [...]}.
json attributeToJson(const AttributeValue& value) {
    return std::visit(
        [](const auto& v) -> json {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, glm::dvec3>) return {{"vec3", vec3ToJson(v)}};
            else if constexpr (std::is_same_v<T, AttributeColor>) return {{"color", vec3ToJson(v.rgb)}};
            else return json(v);
        },
        value);
}

std::optional<AttributeValue> attributeFromJson(const json& j) {
    if (j.is_boolean()) return j.get<bool>();
    if (j.is_number()) return j.get<double>();
    if (j.is_string()) return j.get<std::string>();
    if (j.is_object()) {
        if (const auto v = j.find("vec3"); v != j.end()) return vec3FromJson(*v, glm::dvec3(0.0));
        if (const auto c = j.find("color"); c != j.end()) return AttributeColor{vec3FromJson(*c, glm::vec3(1.0f))};
    }
    return std::nullopt;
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
        if (part->drawDistance > 0.0f) e["part"]["drawDistance"] = part->drawDistance;
        if (part->material.valid()) e["part"]["material"] = part->material.value();
        if (!part->materialParams.empty()) e["part"]["materialParams"] = paramsToJson(part->materialParams);
    }
    if (const auto* light = reg.try_get<LightComponent>(handle)) {
        e["light"] = {{"type", light->type == LightType::Spot ? "Spot" : "Point"},
                      {"color", vec3ToJson(light->color)},
                      {"brightness", light->brightness},
                      {"range", light->range},
                      {"angle", light->angle},
                      {"enabled", light->enabled}};
    }
    if (const auto* script = reg.try_get<ScriptComponent>(handle)) {
        e["script"] = {{"source", script->source}, {"enabled", script->enabled}};
    }
    if (const auto* material = reg.try_get<MaterialComponent>(handle)) e["material"] = materialToJson(*material);
    if (const auto* attrs = reg.try_get<AttributesComponent>(handle); attrs && !attrs->values.empty()) {
        json a = json::object();
        for (const auto& [name, value] : attrs->values) a[name] = attributeToJson(value);
        e["attrs"] = std::move(a);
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
        {"shadows", s.lighting.shadows},
        {"shadowDistance", s.lighting.shadowDistance},
        {"cloudCover", s.lighting.cloudCover},
        {"cloudSpeed", s.lighting.cloudSpeed},
    };
    root["post"] = {
        {"autoExposure", s.post.autoExposure},
        {"exposure", s.post.exposure},
        {"bloom", s.post.bloom},
        {"contrast", s.post.contrast},
        {"saturation", s.post.saturation},
        {"temperature", s.post.temperature},
        {"vignette", s.post.vignette},
    };
    root["terrain"] = {
        {"enabled", s.terrain.enabled},
        {"seed", s.terrain.seed},
        {"viewDistance", s.terrain.viewDistance},
        {"water", s.terrain.water},
        {"waterColor", vec3ToJson(s.terrain.waterColor)},
        {"waterOpacity", s.terrain.waterOpacity},
        {"waterWaves", s.terrain.waterWaves},
        {"grass", s.terrain.grass},
        {"grassHeight", s.terrain.grassHeight},
        {"wind", s.terrain.wind},
        {"trees", s.terrain.trees},
        {"forestDensity", s.terrain.forestDensity},
    };
    root["physics"] = {
        {"gravity", vec3ToJson(s.physics.gravity)},
        {"fallenPartsDestroyHeight", s.physics.fallenPartsDestroyHeight},
    };
    root["player"] = {
        {"walkSpeed", s.player.walkSpeed}, {"jumpSpeed", s.player.jumpSpeed}, {"height", s.player.height},
        {"radius", s.player.radius},       {"maxSlope", s.player.maxSlopeDeg},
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
            s.lighting.shadows = it->value("shadows", s.lighting.shadows);
            s.lighting.shadowDistance = it->value("shadowDistance", s.lighting.shadowDistance);
            s.lighting.cloudCover = it->value("cloudCover", s.lighting.cloudCover);
            s.lighting.cloudSpeed = it->value("cloudSpeed", s.lighting.cloudSpeed);
        }
        if (const auto it = root.find("post"); it != root.end()) {
            s.post.autoExposure = it->value("autoExposure", s.post.autoExposure);
            s.post.exposure = it->value("exposure", s.post.exposure);
            s.post.bloom = it->value("bloom", s.post.bloom);
            s.post.contrast = it->value("contrast", s.post.contrast);
            s.post.saturation = it->value("saturation", s.post.saturation);
            s.post.temperature = it->value("temperature", s.post.temperature);
            s.post.vignette = it->value("vignette", s.post.vignette);
        }
        if (const auto it = root.find("terrain"); it != root.end()) {
            s.terrain.enabled = it->value("enabled", s.terrain.enabled);
            s.terrain.seed = it->value("seed", s.terrain.seed);
            s.terrain.viewDistance = it->value("viewDistance", s.terrain.viewDistance);
            s.terrain.water = it->value("water", s.terrain.water);
            s.terrain.waterColor = vec3FromJson(it->value("waterColor", json()), s.terrain.waterColor);
            s.terrain.waterOpacity = it->value("waterOpacity", s.terrain.waterOpacity);
            s.terrain.waterWaves = it->value("waterWaves", s.terrain.waterWaves);
            s.terrain.grass = it->value("grass", s.terrain.grass);
            s.terrain.grassHeight = it->value("grassHeight", s.terrain.grassHeight);
            s.terrain.wind = it->value("wind", s.terrain.wind);
            s.terrain.trees = it->value("trees", s.terrain.trees);
            s.terrain.forestDensity = std::clamp(it->value("forestDensity", s.terrain.forestDensity), 0.0f, 2.0f);
        }
        if (const auto it = root.find("physics"); it != root.end()) {
            s.physics.gravity = vec3FromJson(it->value("gravity", json()), s.physics.gravity);
            s.physics.fallenPartsDestroyHeight = it->value("fallenPartsDestroyHeight", s.physics.fallenPartsDestroyHeight);
        }
        if (const auto it = root.find("player"); it != root.end()) {
            s.player.walkSpeed = it->value("walkSpeed", s.player.walkSpeed);
            s.player.jumpSpeed = it->value("jumpSpeed", s.player.jumpSpeed);
            s.player.height = it->value("height", s.player.height);
            s.player.radius = it->value("radius", s.player.radius);
            s.player.maxSlopeDeg = it->value("maxSlope", s.player.maxSlopeDeg);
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
                part.drawDistance = std::max(0.0f, p->value("drawDistance", 0.0f));
                part.material = UUID(p->value("material", std::uint64_t{0}));
                part.materialParams = paramsFromJson(p->value("materialParams", json::object()));
                entity.add<PartComponent>(part);
            }
            if (const auto l = e.find("light"); l != e.end() && l->is_object()) {
                LightComponent light;
                light.type = l->value("type", std::string("Point")) == "Spot" ? LightType::Spot : LightType::Point;
                light.color = vec3FromJson(l->value("color", json()), light.color);
                light.brightness = l->value("brightness", light.brightness);
                light.range = l->value("range", light.range);
                light.angle = l->value("angle", light.angle);
                light.enabled = l->value("enabled", light.enabled);
                entity.add<LightComponent>(light);
            }
            if (const auto sc = e.find("script"); sc != e.end()) {
                ScriptComponent script;
                script.source = sc->value("source", std::string());
                script.enabled = sc->value("enabled", true);
                entity.add<ScriptComponent>(script);
            }
            if (const auto m = e.find("material"); m != e.end() && m->is_object())
                entity.add<MaterialComponent>(materialFromJson(*m));
            if (const auto a = e.find("attrs"); a != e.end() && a->is_object()) {
                AttributesComponent attrs;
                for (const auto& [name, value] : a->items())
                    if (auto v = attributeFromJson(value)) attrs.values.emplace(name, std::move(*v));
                entity.add<AttributesComponent>(std::move(attrs));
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

std::string SceneSerializer::materialToKmat(const std::string& name, const MaterialComponent& material) {
    json j = materialToJson(material);
    j["kmat"] = 1; // wersja formatu pliku materialu
    j["name"] = name;
    return j.dump(2);
}

bool SceneSerializer::materialFromKmat(const std::string& text, std::string& name, MaterialComponent& material,
                                       std::string* error) {
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("source")) {
        if (error) *error = "to nie jest plik materialu (.kmat)";
        return false;
    }
    name = j.value("name", std::string("Material"));
    material = materialFromJson(j);
    return true;
}

} // namespace kaput::scene
