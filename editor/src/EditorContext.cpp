#include "EditorContext.h"

#include <kaput/shader/SurfaceShader.h>

#include <kaput/Engine.h>
#include <kaput/platform/Input.h>
#include <kaput/scene/SceneSerializer.h>

#include <imgui.h>

#include <algorithm>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace kaput::editor {

using geometry::PrimitiveShape;
using scene::Entity;

namespace {

// Klawisze dla API `input` w Lua (nazwy: docs/SCRIPTING.md).
unsigned queryInput(const Input& in, std::string_view key) {
    using scripting::kInputDown, scripting::kInputPressed, scripting::kInputReleased;
    // Gdy uzytkownik pisze w polu tekstowym (np. edytor kodu), gra nie dostaje klawiszy.
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) return 0;
    const auto bits = [&](Key k) {
        return (in.down(k) ? kInputDown : 0u) | (in.pressed(k) ? kInputPressed : 0u) |
               (in.released(k) ? kInputReleased : 0u);
    };
    if (key.size() == 1) {
        const char c = key[0];
        if (c >= 'a' && c <= 'z') return bits(static_cast<Key>(static_cast<int>(Key::A) + (c - 'a')));
        if (c >= '0' && c <= '9') return bits(static_cast<Key>(static_cast<int>(Key::Num0) + (c - '0')));
    }
    if (key.size() >= 2 && key[0] == 'f') {
        const int n = std::atoi(std::string(key.substr(1)).c_str());
        if (n >= 1 && n <= 12) return bits(static_cast<Key>(static_cast<int>(Key::F1) + n - 1));
    }
    static const std::pair<std::string_view, Key> named[] = {
        {"space", Key::Space}, {"enter", Key::Enter}, {"escape", Key::Escape}, {"tab", Key::Tab},
        {"backspace", Key::Backspace}, {"up", Key::Up}, {"down", Key::Down}, {"left", Key::Left},
        {"right", Key::Right}};
    for (const auto& [name, k] : named)
        if (key == name) return bits(k);
    if (key == "shift") return bits(Key::LeftShift) | bits(Key::RightShift);
    if (key == "ctrl") return bits(Key::LeftControl) | bits(Key::RightControl);
    if (key == "alt") return bits(Key::LeftAlt) | bits(Key::RightAlt);
    const auto mouse = [&](MouseButton b) {
        return (in.mouseDown(b) ? kInputDown : 0u) | (in.mousePressed(b) ? kInputPressed : 0u);
    };
    if (key == "mouse1") return mouse(MouseButton::Left);
    if (key == "mouse2") return mouse(MouseButton::Right);
    if (key == "mouse3") return mouse(MouseButton::Middle);
    return 0;
}

} // namespace

// --- LogBuffer ---------------------------------------------------------------

void LogBuffer::add(log::Level level, double time, std::string_view text) {
    std::lock_guard lock(m_mutex);
    m_entries.push_back({level, time, std::string(text)});
    if (m_entries.size() > kMaxEntries) m_entries.pop_front();
    ++m_version;
}

void LogBuffer::clear() {
    std::lock_guard lock(m_mutex);
    m_entries.clear();
    ++m_version;
}

std::vector<LogEntry> LogBuffer::snapshot() const {
    std::lock_guard lock(m_mutex);
    return {m_entries.begin(), m_entries.end()};
}

std::size_t LogBuffer::version() const {
    std::lock_guard lock(m_mutex);
    return m_version;
}

// --- zaznaczenie -------------------------------------------------------------

Entity EditorContext::selection() {
    if (!selectedId.valid()) return {};
    return scene.findById(selectedId);
}

void EditorContext::select(Entity entity) {
    selectedId = entity.valid() ? entity.id() : UUID(0);
    selectedSpecial = SpecialNode::None;
}

void EditorContext::selectSpecial(SpecialNode node) {
    selectedId = UUID(0);
    selectedSpecial = node;
}

void EditorContext::clearSelection() {
    selectedId = UUID(0);
    selectedSpecial = SpecialNode::None;
}

// --- edycja ------------------------------------------------------------------

void EditorContext::beginEdit() {
    // W trybie Graj zmiany sa tymczasowe (Stop przywraca scene) - nie zapisujemy ich do cofania.
    if (playing) return;
    undo.record(scene);
    dirty = true;
}

void EditorContext::performUndo() {
    if (playing) return;
    if (undo.undo(scene)) {
        dirty = true;
        log::info("Cofnieto");
    }
}

void EditorContext::performRedo() {
    if (playing) return;
    if (undo.redo(scene)) {
        dirty = true;
        log::info("Ponowiono");
    }
}

world::WorldPos EditorContext::spawnPosition() const {
    world::WorldPos p = camera.position + glm::dvec3(camera.forward()) * 25.0;
    if (sceneRenderer) {
        if (auto ground = sceneRenderer->terrainHeight(p.x, p.z)) p.y = std::max(p.y, *ground + 2.0);
    }
    // Wyrownanie do siatki przyciagania - nowe obiekty laduja "rowno".
    if (snap.enabled && snap.move > 0.0f) {
        const double s = snap.move;
        p = glm::round(p / s) * s;
    }
    return p;
}

Entity EditorContext::insertPart(PrimitiveShape shape, Entity parent) {
    beginEdit();
    Entity e = scene.createPart(std::string(geometry::primitiveName(shape)), shape, parent);
    auto& t = e.transform();
    if (shape == PrimitiveShape::Block || shape == PrimitiveShape::Wedge) t.scale = {4.0, 1.0, 2.0};
    else if (shape == PrimitiveShape::Plane) t.scale = {16.0, 1.0, 16.0};
    else t.scale = glm::dvec3(2.0);

    const glm::dmat4 world = glm::translate(glm::dmat4(1.0), spawnPosition()) * glm::scale(glm::dmat4(1.0), t.scale);
    scene.setWorldMatrix(e, world);
    select(e);
    log::info("Wstawiono {}", e.name());
    return e;
}

Entity EditorContext::insertLight(scene::LightType type, Entity parent) {
    beginEdit();
    Entity e = scene.createLight(type == scene::LightType::Spot ? "Reflektor" : "Lampa", type, parent);
    if (!parent || !parent.has<scene::PartComponent>()) {
        const glm::dmat4 world = glm::translate(glm::dmat4(1.0), spawnPosition() + glm::dvec3(0.0, 3.0, 0.0)) *
                                 glm::mat4_cast(e.transform().rotation);
        scene.setWorldMatrix(e, world);
    }
    select(e);
    log::info("Wstawiono {}", e.name());
    return e;
}

Entity EditorContext::insertFolder(Entity parent) {
    beginEdit();
    Entity e = scene.createEntity("Folder", parent);
    select(e);
    return e;
}

// Szablony nowego skryptu - pokazuja najczestsze elementy API (docs/SCRIPTING.md).
constexpr const char* kScriptTemplate = R"(-- Skrypt działa po naciśnięciu "Graj" (F5). self = obiekt, w którym leży skrypt.
-- API: docs/SCRIPTING.md (ściągawka: przycisk "API" w tym oknie)
log.info("Start:", self)

scene.on("update", function(dt)
    -- co klatkę; dt = czas klatki w sekundach
end)

self:on("touch", function(other, contact)
    -- other = dotknięty obiekt (nil = teren), contact.speed = prędkość uderzenia
end)
)";

constexpr const char* kScriptTemplateRoot = R"(-- Skrypt działa po naciśnięciu "Graj" (F5). API: docs/SCRIPTING.md
log.info("Start sceny", scene.name)

scene.on("update", function(dt)
    -- co klatkę; dt = czas klatki w sekundach
end)
)";

Entity EditorContext::insertScript(Entity parent) {
    beginEdit();
    Entity e = scene.createScript("Script", parent ? kScriptTemplate : kScriptTemplateRoot, parent);
    select(e);
    openScript(e);
    return e;
}

namespace {
// Folder "Materialy" w korzeniu (tworzony w razie potrzeby) i wolna nazwa w nim.
Entity materialsFolder(scene::Scene& scene) {
    for (const entt::entity root : scene.roots()) {
        const Entity e(root, &scene);
        if (e.name() == "Materialy" && e.objectClass() == scene::ObjectClass::Folder) return e;
    }
    return scene.createEntity("Materialy");
}

std::string uniqueChildName(scene::Scene& scene, Entity folder, const std::string& base) {
    std::string name = base;
    for (int n = 2;; ++n) {
        bool taken = false;
        for (const entt::entity child : folder.children())
            if (Entity(child, &scene).name() == name) taken = true;
        if (!taken) return name;
        name = base + std::to_string(n);
    }
}
} // namespace

std::filesystem::path EditorContext::projectRoot() const {
    std::error_code ec;
    return scenePath.empty() ? std::filesystem::current_path(ec) : scenePath.parent_path();
}

std::vector<std::filesystem::path> EditorContext::materialLibrary() const {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    std::vector<std::filesystem::path> dirs{projectRoot() / "materials", std::filesystem::current_path(ec) / "assets" / "materials"};
    for (const auto& dir : dirs) {
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".kmat" &&
                std::find(files.begin(), files.end(), it->path()) == files.end())
                files.push_back(it->path());
    }
    std::sort(files.begin(), files.end(),
              [](const auto& a, const auto& b) { return a.filename() < b.filename(); });
    return files;
}

Entity EditorContext::importMaterial(const std::filesystem::path& file, Entity forPart) {
    std::ifstream in(file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string name, error;
    scene::MaterialComponent component;
    if (!in || !scene::SceneSerializer::materialFromKmat(text, name, component, &error)) {
        const std::u8string fileName = file.filename().u8string();
        log::error("Nie mozna wczytac materialu {}: {}", std::string(fileName.begin(), fileName.end()),
                   error.empty() ? "blad odczytu" : error);
        return {};
    }
    beginEdit();
    Entity folder = materialsFolder(scene);
    Entity material = scene.createMaterial(uniqueChildName(scene, folder, name), component.source, folder);
    material.get<scene::MaterialComponent>() = std::move(component);
    if (forPart && forPart.has<scene::PartComponent>()) {
        forPart.get<scene::PartComponent>().material = material.id();
        log::info("Material {} z biblioteki przypisany do {}", material.name(), forPart.name());
    } else {
        select(material);
        log::info("Wstawiono material {} z biblioteki", material.name());
    }
    return material;
}

bool EditorContext::exportMaterial(Entity material) {
    if (!material || !material.has<scene::MaterialComponent>()) return false;
    const std::filesystem::path dir = projectRoot() / "materials";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string name = material.name() + ".kmat";
    const std::filesystem::path file = dir / std::filesystem::path(std::u8string(name.begin(), name.end()));
    std::ofstream out(file, std::ios::binary);
    out << scene::SceneSerializer::materialToKmat(material.name(), material.get<scene::MaterialComponent>());
    if (!out) {
        log::error("Nie mozna zapisac materials/{}", name);
        return false;
    }
    log::info("Zapisano material w bibliotece: materials/{}", name);
    return true;
}

Entity EditorContext::insertMaterial(Entity forPart) {
    beginEdit();
    // Folder "Materialy" w korzeniu - wspolne miejsce na materialy (w Lua: scene.find("Materialy/Nazwa")).
    Entity folder = materialsFolder(scene);
    const std::string name = uniqueChildName(scene, folder, "Material");
    Entity material = scene.createMaterial(name, std::string(shader::defaultMaterialSource()), folder);
    if (forPart && forPart.has<scene::PartComponent>()) {
        forPart.get<scene::PartComponent>().material = material.id();
        log::info("Wstawiono material {} i przypisano go do {}", name, forPart.name());
    } else {
        select(material);
        log::info("Wstawiono material {} (przypisz go Partom w Wlasciwosciach)", name);
    }
    openScript(material);
    return material;
}

void EditorContext::openScript(Entity script, int line) {
    if (!script || !(script.has<scene::ScriptComponent>() || script.has<scene::MaterialComponent>())) return;
    const UUID id = script.id();
    if (std::find(documents.scripts.begin(), documents.scripts.end(), id) == documents.scripts.end())
        documents.scripts.push_back(id);
    documents.active = DocumentKind::Script;
    documents.activeScript = id;
    documents.selectFrames = 3;
    documents.gotoLine = line;
}

void EditorContext::closeScript(UUID script) {
    auto& list = documents.scripts;
    const auto it = std::find(list.begin(), list.end(), script);
    if (it == list.end()) return;
    const auto index = static_cast<std::size_t>(it - list.begin());
    list.erase(it);
    if (documents.active == DocumentKind::Script && documents.activeScript == script) {
        // jak w przegladarce: sasiednia zakladka, a bez skryptow - scena
        if (!list.empty()) documents.activeScript = list[std::min(index, list.size() - 1)];
        else documents.active = DocumentKind::Scene;
        documents.selectFrames = 3;
    }
}

void EditorContext::openDocs(std::string_view entryId) {
    documents.docsOpen = true;
    documents.active = DocumentKind::Docs;
    documents.selectFrames = 3;
    documents.docsEntry = std::string(entryId);
    ++documents.docsRequest;
}

void EditorContext::showScene() {
    documents.active = DocumentKind::Scene;
    documents.selectFrames = 3;
}

std::string EditorContext::scriptChunkName(Entity script) {
    const Entity parent = script.parent();
    return (parent ? parent.name() + "." : std::string()) + script.name();
}

bool EditorContext::openScriptFromLog(std::string_view text) {
    // Blad shadera: "[Shader] Material:3: komunikat" (material po nazwie).
    if (const std::size_t tag = text.find("[Shader] "); tag != std::string_view::npos) {
        const std::string_view rest = text.substr(tag + 9);
        const std::size_t colon = rest.find(':');
        if (colon == std::string_view::npos) return false;
        int line = 0;
        for (std::size_t i = colon + 1; i < rest.size() && rest[i] >= '0' && rest[i] <= '9'; ++i) line = line * 10 + (rest[i] - '0');
        const std::string_view name = rest.substr(0, colon);
        for (const entt::entity handle : scene.registry().view<scene::MaterialComponent>()) {
            const Entity e(handle, &scene);
            if (e.name() == name) {
                openScript(e, line);
                return true;
            }
        }
        return false;
    }
    const std::size_t tag = text.find("[Lua] ");
    if (tag == std::string_view::npos) return false;
    const std::string_view rest = text.substr(tag + 6);
    // "Chunk:linia:" - nazwa moze zawierac dwukropek tylko w teorii, bierzemy pierwszy z numerem za nim
    for (std::size_t colon = rest.find(':'); colon != std::string_view::npos; colon = rest.find(':', colon + 1)) {
        std::size_t end = colon + 1;
        int line = 0;
        while (end < rest.size() && rest[end] >= '0' && rest[end] <= '9') line = line * 10 + (rest[end++] - '0');
        if (end == colon + 1 || end >= rest.size() || rest[end] != ':') continue;
        const std::string_view chunk = rest.substr(0, colon);
        for (const entt::entity handle : scene.registry().view<scene::ScriptComponent>()) {
            const Entity e(handle, &scene);
            if (scriptChunkName(e) == chunk) {
                openScript(e, line);
                return true;
            }
        }
        return false;
    }
    return false;
}

void EditorContext::deleteSelection() {
    Entity e = selection();
    if (!e) return;
    beginEdit();
    log::info("Usunieto {}", e.name());
    scene.destroyEntity(e);
    clearSelection();
}

void EditorContext::duplicateSelection() {
    Entity e = selection();
    if (!e) return;
    beginEdit();
    Entity copy = scene.duplicate(e);
    // Przesun kopie, zeby nie nachodzila na oryginal (jak Ctrl+D w Roblox Studio).
    copy.transform().position.y += std::max(1.0, copy.transform().scale.y);
    select(copy);
}

void EditorContext::focusSelection() {
    Entity e = selection();
    if (!e) return;
    const glm::dmat4 world = scene.worldMatrix(e);
    const glm::dvec3 center(world[3]);
    const double size = glm::length(glm::dvec3(glm::length(glm::dvec3(world[0])), glm::length(glm::dvec3(world[1])),
                                               glm::length(glm::dvec3(world[2]))));
    const double distance = std::max(6.0, size * 1.8);
    camera.position = center - glm::dvec3(camera.forward()) * distance;
}

// --- tryb Graj ---------------------------------------------------------------

physics::CharacterSettings EditorContext::characterSettings() const {
    const scene::PlayerSettings& p = scene.settings().player;
    physics::CharacterSettings cs;
    cs.walkSpeed = p.walkSpeed;
    cs.jumpSpeed = p.jumpSpeed;
    cs.height = p.height;
    cs.radius = std::min(p.radius, p.height * 0.5 - 0.05);
    cs.maxSlopeDeg = p.maxSlopeDeg;
    return cs;
}

physics::PhysicsSettings EditorContext::physicsSettings() const {
    physics::PhysicsSettings ps;
    ps.gravity = scene.settings().physics.gravity;
    ps.fallenPartsDestroyHeight = scene.settings().physics.fallenPartsDestroyHeight;
    return ps;
}

void EditorContext::startPlay(PlayMode mode) {
    if (playing) return;
    playSnapshot = scene::SceneSerializer::toJson(scene);
    playing = true;
    playMode = mode;
    editorCamera = camera;
    playerMove = glm::dvec3(0.0);
    playerJump = false;
    log::info("{}", mode == PlayMode::Play ? "=== Graj ===" : "=== Uruchom (bez gracza) ===");

    physics = std::make_unique<physics::PhysicsWorld>(scene, physicsSettings());
    scripts = std::make_unique<scripting::ScriptEngine>(scene);
    scripts->setPhysics(physics.get());
    if (mode == PlayMode::Play) {
        spawnPlayer(); // przed skryptami - od startu widza `player`
        scripts->setPlayer(playerId, playerBodyId);
    }
    if (engine) {
        Engine* eng = engine;
        scripts->setInput([eng](std::string_view key) { return queryInput(eng->input(), key); });
    }
    scripts->start();
}

void EditorContext::stopPlay() {
    if (!playing) return;
    scripts.reset(); // najpierw konczymy skrypty i fizyke, potem przywracamy scene
    physics.reset();
    std::string error;
    if (!scene::SceneSerializer::fromJson(scene, playSnapshot, &error)) log::error("Nie mozna przywrocic sceny: {}", error);
    playSnapshot.clear();
    playing = false;
    playerId = UUID(0);
    playerBodyId = UUID(0);
    camera = editorCamera;
    log::info("=== Stop (scena przywrocona) ===");
}

world::WorldPos EditorContext::findPlayerSpawn() {
    for (auto [handle, part] : scene.registry().view<scene::PartComponent>().each()) {
        const Entity e = scene.wrap(handle);
        if (e.name() != "SpawnLocation") continue;
        const glm::dmat4 world = scene.worldMatrix(e);
        const double halfHeight = 0.5 * glm::length(glm::dvec3(world[1]));
        return glm::dvec3(world[3]) + glm::dvec3(0.0, halfHeight + 0.1, 0.0);
    }
    // Bez SpawnLocation: tam, gdzie patrzy kamera (obiekt albo teren przed nia).
    const glm::dvec3 forward(camera.forward());
    if (auto hit = scene.raycast(Ray{camera.position, forward}); hit && hit->distance < 300.0)
        return camera.position + forward * hit->distance + glm::dvec3(0.0, 0.5, 0.0);
    glm::dvec3 flat(forward.x, 0.0, forward.z);
    flat = glm::length(flat) > 1e-6 ? glm::normalize(flat) : glm::dvec3(0.0, 0.0, -1.0);
    world::WorldPos p = camera.position + flat * 10.0;
    if (sceneRenderer) {
        if (auto ground = sceneRenderer->terrainHeight(p.x, p.z)) p.y = *ground + 0.5;
    }
    return p;
}

void EditorContext::spawnPlayer() {
    playerSpawn = findPlayerSpawn();
    // Wyglad postaci: czesci bez kolizji (zderza sie kapsula fizyki, nie one).
    Entity player = scene.createEntity("Gracz");
    player.transform().position = playerSpawn;
    auto bodyPart = [&](const char* name, PrimitiveShape shape, glm::dvec3 pos, glm::dvec3 size, glm::vec3 color) {
        Entity e = scene.createPart(name, shape, player);
        e.transform().position = pos;
        e.transform().scale = size;
        auto& part = e.get<scene::PartComponent>();
        part.color = color;
        part.anchored = true;
        part.canCollide = false;
        return e;
    };
    Entity body = bodyPart("Tulow", PrimitiveShape::Cylinder, {0.0, 0.62, 0.0}, {0.8, 1.24, 0.8}, {0.20f, 0.45f, 0.85f});
    bodyPart("Glowa", PrimitiveShape::Sphere, {0.0, 1.52, 0.0}, glm::dvec3(0.56), {0.96f, 0.80f, 0.62f});
    // Przod postaci = -Z (jak vec3.forward w Lua).
    bodyPart("Oko", PrimitiveShape::Block, {0.0, 1.58, -0.26}, {0.3, 0.08, 0.06}, {0.1f, 0.1f, 0.12f});
    playerId = player.id();
    playerBodyId = body.id();
    physics->spawnCharacter(playerSpawn, playerBodyId, characterSettings());

    playerCamera.yawDeg = camera.yawDeg;
    playerCamera.pitchDeg = -20.0f;
    playerCamera.distance = 12.0;
    const double yaw = glm::radians(static_cast<double>(camera.yawDeg));
    playerFacing = std::atan2(-std::cos(yaw), -std::sin(yaw));
}

void EditorContext::updatePlay(double dt) {
    if (!playing) return;
    if (hasPlayer()) physics->setCharacterInput(playerMove, playerJump);
    physics->update(dt);
    scripts->fireContacts(physics->takeContacts());
    scripts->update(dt);
    if (!hasPlayer()) return;

    auto state = physics->character();
    if (!state) return;
    if (state->position.y < physics->settings().fallenPartsDestroyHeight) {
        log::info("Gracz spadl - odrodzenie");
        physics->spawnCharacter(playerSpawn, playerBodyId, physics->characterSettings());
        state = physics->character();
    }

    // Postac obraca sie w strone ruchu.
    // Obrot o kat a wokol Y zamienia -Z na (-sin a, 0, -cos a) - postac patrzy w strone ruchu.
    if (glm::length(playerMove) > 0.1) playerFacing = std::atan2(-playerMove.x, -playerMove.z);
    if (Entity player = scene.findById(playerId)) {
        const glm::dmat4 world = glm::translate(glm::dmat4(1.0), state->position) *
                                 glm::mat4_cast(glm::angleAxis(playerFacing, glm::dvec3(0.0, 1.0, 0.0)));
        scene.setWorldMatrix(player, world);
    }

    // Kamera za graczem (nie wchodzi pod teren).
    camera.yawDeg = playerCamera.yawDeg;
    camera.pitchDeg = playerCamera.pitchDeg;
    const glm::dvec3 target = state->position + glm::dvec3(0.0, 1.5, 0.0);
    camera.position = target - glm::dvec3(camera.forward()) * playerCamera.distance;
    if (sceneRenderer) {
        if (auto ground = sceneRenderer->terrainHeight(camera.position.x, camera.position.z))
            camera.position.y = std::max(camera.position.y, *ground + 0.5);
    }
}

// --- pliki -------------------------------------------------------------------

void EditorContext::newScene() {
    stopPlay();
    scene.clear();
    scene.settings() = scene::SceneSettings{};
    undo.clear();
    clearSelection();
    scenePath.clear();
    dirty = false;
    camera.position = scene.settings().camera.position;
    camera.yawDeg = scene.settings().camera.yawDeg;
    camera.pitchDeg = scene.settings().camera.pitchDeg;
    log::info("Nowa scena");
}

void EditorContext::loadDemoScene() {
    newScene();
    scene.settings().name = "Demo";

    // Teren musi istniec, zeby postawic obiekty na ziemi.
    if (sceneRenderer) sceneRenderer->update(scene, camera.position);
    auto height = [&](double x, double z) {
        return sceneRenderer ? sceneRenderer->terrainHeight(x, z).value_or(0.0) : 0.0;
    };
    // Szukamy plaskiego ladu (wysokosc > 0 = nad woda) jak najblizej srodka swiata.
    glm::dvec3 base{0.0, height(0.0, 0.0), 0.0};
    bool found = false;
    for (int ring = 0; ring < 60 && !found; ++ring) {
        const double r = ring * 64.0;
        const int steps = std::max(1, ring * 8);
        for (int i = 0; i < steps && !found; ++i) {
            const double a = 6.283185307179586 * i / steps;
            const double x = std::round(r * std::cos(a)), z = std::round(r * std::sin(a));
            const double h = height(x, z);
            double spread = 0.0; // roznica wysokosci w obrebie ~40 m - miara plaskosci
            for (double dx : {-20.0, 20.0})
                for (double dz : {-20.0, 20.0}) spread = std::max(spread, std::abs(height(x + dx, z + dz) - h));
            if (h > 4.0 && spread < 3.0) {
                base = {x, std::floor(h), z};
                found = true;
            }
        }
    }

    auto addPart = [&](const char* name, PrimitiveShape shape, Entity parent, glm::dvec3 pos, glm::dvec3 size,
                       glm::vec3 color, double yawDeg = 0.0) {
        Entity e = scene.createPart(name, shape, parent);
        auto& t = e.transform();
        t.position = pos;
        t.scale = size;
        t.rotation = glm::angleAxis(glm::radians(yawDeg), glm::dvec3(0.0, 1.0, 0.0));
        e.get<scene::PartComponent>().color = color;
        return e;
    };

    // Domek (Folder z czesciami, pozycje wzgledem folderu).
    Entity house = scene.createEntity("Domek");
    house.transform().position = base;
    const glm::vec3 wall{0.86f, 0.80f, 0.70f};
    Entity floor = addPart("Podloga", PrimitiveShape::Block, house, {0.0, 0.5, 0.0}, {14.0, 1.0, 12.0}, {0.62f, 0.45f, 0.30f});
    Entity walls[] = {
        addPart("Sciana", PrimitiveShape::Block, house, {0.0, 4.0, -5.5}, {14.0, 6.0, 1.0}, wall),
        addPart("Sciana", PrimitiveShape::Block, house, {-6.5, 4.0, 0.0}, {1.0, 6.0, 10.0}, wall),
        addPart("Sciana", PrimitiveShape::Block, house, {6.5, 4.0, 0.0}, {1.0, 6.0, 10.0}, wall),
    };
    // Klin ma wysoka sciane od +Z, wiec obie polowki dachu "patrza" wysoka strona do srodka.
    addPart("Dach", PrimitiveShape::Wedge, house, {0.0, 8.5, -2.75}, {14.0, 3.0, 6.5}, {0.70f, 0.22f, 0.18f});
    addPart("Dach", PrimitiveShape::Wedge, house, {0.0, 8.5, 2.75}, {14.0, 3.0, 6.5}, {0.70f, 0.22f, 0.18f}, 180.0);

    // Kilka przykladowych ksztaltow obok.
    Entity props = scene.createEntity("Ksztalty");
    props.transform().position = base + glm::dvec3(20.0, 0.0, 0.0);
    Entity ball = addPart("Kula", PrimitiveShape::Sphere, props, {0.0, 3.0, 0.0}, glm::dvec3(4.0), {0.20f, 0.55f, 0.95f});
    Entity pillar = addPart("Walec", PrimitiveShape::Cylinder, props, {7.0, 3.0, 0.0}, {3.0, 6.0, 3.0}, {0.30f, 0.80f, 0.35f});
    addPart("Klin", PrimitiveShape::Wedge, props, {14.0, 1.5, 0.0}, {4.0, 3.0, 4.0}, {0.95f, 0.75f, 0.20f});
    addPart("Plyta", PrimitiveShape::Plane, props, {7.0, 0.1, 8.0}, {20.0, 1.0, 8.0}, {0.35f, 0.35f, 0.38f});

    // Materialy z wlasnym shaderem GLSL (docs/SHADERS.md) - kod w zakladce po podwojnym kliknieciu.
    Entity materials = scene.createEntity("Materialy");
    Entity lava = scene.createMaterial("Lawa", R"glsl(// Lawa: płynący szum i świecenie. Wartości parametrów zmienisz we Właściwościach.
uniform color Hot = color(1.0, 0.55, 0.1);    // najgorętsze miejsca
uniform color Cold = color(0.22, 0.05, 0.02); // zastygła skorupa
uniform float Speed = 0.25;                   // tempo płynięcia
uniform float Scale = 3.0;                    // wielkość plam

void surface(inout Surface s) {
    float n = fbm(s.localPos * Scale + vec3(0.0, time * Speed, time * Speed * 0.5));
    float heat = smoothstep(0.42, 0.72, n);
    s.albedo = mix(Cold, Hot, heat);
    s.emissive = Hot * heat * 1.6;
}
)glsl", materials);
    Entity wave = scene.createMaterial("Fala", R"glsl(// Fala: deformacja wierzchołków (vertex) + kolor zależny od wysokości.
uniform float Amplitude = 0.12; // siła falowania
uniform float Frequency = 9.0;  // liczba fal na wysokość
uniform color Tint = color(0.35, 0.85, 1.0);

void vertex(inout Vertex v) {
    v.position.xz *= 1.0 + Amplitude * sin(v.position.y * Frequency - time * 3.0);
}

void surface(inout Surface s) {
    float band = sin(s.localPos.y * Frequency - time * 3.0) * 0.5 + 0.5;
    s.albedo *= mix(vec3(1.0), Tint, band);
    s.emissive = Tint * band * 0.25;
}
)glsl", materials);
    ball.get<scene::PartComponent>().material = lava.id();
    pillar.get<scene::PartComponent>().material = wave.id();

    // Materialy z wbudowanej biblioteki (assets/materials/*.kmat): tekstury i wlasny fragment().
    auto libraryMaterial = [&](const char* name) -> Entity {
        std::error_code ec;
        std::ifstream in(std::filesystem::current_path(ec) / "assets" / "materials" / (std::string(name) + ".kmat"),
                         std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string materialName;
        scene::MaterialComponent component;
        if (!in || !scene::SceneSerializer::materialFromKmat(text, materialName, component)) return {};
        Entity m = scene.createMaterial(materialName, component.source, materials);
        m.get<scene::MaterialComponent>() = std::move(component);
        return m;
    };
    if (Entity brick = libraryMaterial("Cegla")) {
        for (Entity& w : walls) w.get<scene::PartComponent>().material = brick.id();
        // Ta sama cegla, inny odcien tylko dla jednej sciany (Wlasciwosci -> Parametry materialu (ten Part)).
        walls[0].get<scene::PartComponent>().materialParams["Odcien"] = glm::vec4(0.85f, 0.95f, 1.15f, 0.0f);
    }
    if (Entity planks = libraryMaterial("Deski")) floor.get<scene::PartComponent>().material = planks.id();
    if (Entity hologram = libraryMaterial("Hologram")) {
        Entity holo = addPart("Hologram", PrimitiveShape::Sphere, props, {-7.0, 3.5, 0.0}, glm::dvec3(3.5),
                              {0.2f, 0.9f, 1.0f});
        holo.get<scene::PartComponent>().material = hologram.id();
    }
    if (Entity metal = libraryMaterial("Metal")) { // PBR: metal odbija niebo i slonce
        Entity gold = addPart("Zlota kula", PrimitiveShape::Sphere, props, {-7.0, 1.75, 6.0}, glm::dvec3(2.5),
                              {0.95f, 0.8f, 0.45f});
        gold.get<scene::PartComponent>().material = metal.id();
    }

    // Swiatla (obiekty Light): lampa w domku, latarnia ze swiecacym kloszem (s.emissive + bloom) i reflektor.
    Entity glow = scene.createMaterial("Swiecenie", R"glsl(// Świecący materiał: kolor Partu jako światło własne (poświata = bloom).
uniform float Intensity = 4.0; // siła świecenia (powyżej 1 - poświata)

void surface(inout Surface s) {
    s.emissive = s.albedo * Intensity;
}
)glsl", materials);
    Entity houseLamp = scene.createLight("Lampa", scene::LightType::Point, house);
    houseLamp.transform().position = {0.0, 6.0, 0.0};
    houseLamp.get<scene::LightComponent>().range = 14.0f;
    Entity post = scene.createEntity("Latarnia");
    post.transform().position = base + glm::dvec3(8.0, 0.0, 12.0);
    addPart("Slup", PrimitiveShape::Cylinder, post, {0.0, 2.75, 0.0}, {0.3, 5.5, 0.3}, {0.15f, 0.15f, 0.17f});
    Entity shade = addPart("Klosz", PrimitiveShape::Sphere, post, {0.0, 5.8, 0.0}, glm::dvec3(0.7), {1.0f, 0.8f, 0.55f});
    shade.get<scene::PartComponent>().material = glow.id();
    Entity postLight = scene.createLight("Swiatlo", scene::LightType::Point, post);
    postLight.transform().position = {0.0, 5.0, 0.0}; // pod kloszem - kula nie zaslania wlasnego swiatla
    postLight.get<scene::LightComponent>().brightness = 8.0f;
    postLight.get<scene::LightComponent>().range = 20.0f;
    Entity spot = scene.createLight("Reflektor", scene::LightType::Spot, props);
    spot.transform().position = {-7.0, 8.0, 6.0};
    auto& spotLight = spot.get<scene::LightComponent>();
    spotLight.color = {0.55f, 0.75f, 1.0f};
    spotLight.brightness = 30.0f;
    spotLight.range = 14.0f;
    spotLight.angle = 40.0f;

    // Fizyka: tu pojawia sie gracz (Graj, F5), obok stos skrzyn (anchored = false) i przycisk z touch.
    addPart("SpawnLocation", PrimitiveShape::Block, {}, base + glm::dvec3(0.0, 0.5, 16.0), {6.0, 1.0, 6.0},
            {0.25f, 0.30f, 0.38f});
    Entity crates = scene.createEntity("Skrzynie");
    crates.transform().position = base + glm::dvec3(-18.0, 0.0, 14.0);
    for (int row = 0; row < 3; ++row) {
        for (int i = 0; i < 3 - row; ++i) {
            Entity crate = addPart("Skrzynia", PrimitiveShape::Block, crates,
                                   {(i - (2 - row) * 0.5) * 2.1, 1.05 + row * 2.05, 0.0}, glm::dvec3(2.0),
                                   {0.62f, 0.42f, 0.22f});
            crate.get<scene::PartComponent>().anchored = false;
        }
    }
    Entity button = addPart("Przycisk", PrimitiveShape::Cylinder, {}, base + glm::dvec3(-9.0, 0.15, 18.0),
                            {3.0, 0.3, 3.0}, {0.85f, 0.15f, 0.15f});
    scene.createScript("Pilki", R"lua(-- Nadepnij przycisk, a z nieba spadnie piłka.
-- "touch" dostaje drugi obiekt (nil = teren) i szczegóły styku: position, normal, speed.
local ready = true
self:on("touch", function(other)
    if not ready or other == nil or not (player and player:owns(other)) then return end
    ready = false
    self.color = color.green
    local ball = scene.create("Part", {
        name = "Pilka", shape = "sphere", size = vec3(1.5), color = color.yellow,
        position = self.position + vec3(0, 12, 0),
        velocity = vec3(0, 0, -3),
    })
    ball:on("touch", function(hit, contact)
        if contact.speed > 4 then
            log.info(string.format("Piłka uderzyła w %s (%.1f m/s)", hit and hit.name or "teren", contact.speed))
        end
    end)
    wait(1)
    self.color = color.red
    ready = true
end)
)lua", button);

    camera.position = base + glm::dvec3(10.0, 18.0, 40.0);
    camera.yawDeg = -100.0f;
    camera.pitchDeg = -20.0f;
    // Przykladowe skrypty: widac je po nacisnieciu "Graj" (F5).
    scene.createScript("Podskakiwanie", R"lua(-- Kula podskakuje i płynnie zmienia kolor.
local start = self.position
scene.on("update", function(dt)
    local t = time.now
    self.position = start + vec3(0, math.abs(math.sin(t * 3)) * 4, 0)
    self.color = color.hsv(200 + 40 * math.sin(t), 0.8, 0.95)
end)
)lua", ball);
    scene.createScript("Obrot", R"lua(-- Walec obraca się (zakotwiczony - popycha klocki), a co 2 s nad nim pojawia się nowy klocek.
scene.on("update", function(dt)
    self:rotate(vec3.up, 90 * dt)
end)

local count = 0
local timer
timer = every(2, function()
    count = count + 1
    local block = scene.create("Part", {
        name = "Klocek" .. count,
        parent = self.parent,
        size = vec3(2),
        position = self.position + vec3(0, 6 + count * 0.5, 0),
        color = color.hsv(count * 45, 0.8, 1),
        attrs = { numer = count },
    })
    log.info("Utworzono", block, "numer", block.attrs.numer)
    if count >= 5 then timer:off() end
end)
)lua", pillar);
    select(ball); // od razu widac gizmo i panel Wlasciwosci
    dirty = false;
    log::info("Wczytano scene demonstracyjna");
}

bool EditorContext::openScene(const std::filesystem::path& path) {
    stopPlay();
    std::string error;
    scene::Scene loaded;
    if (!scene::SceneSerializer::loadFromFile(loaded, path, &error)) {
        log::error("Nie mozna otworzyc {}: {}", path.string(), error);
        return false;
    }
    // Wczytujemy do sceny docelowej dopiero po udanym odczycie (blad nie niszczy pracy).
    scene::SceneSerializer::loadFromFile(scene, path, &error);
    undo.clear();
    clearSelection();
    scenePath = path;
    dirty = false;
    camera.position = scene.settings().camera.position;
    camera.yawDeg = scene.settings().camera.yawDeg;
    camera.pitchDeg = scene.settings().camera.pitchDeg;
    log::info("Otwarto {}", path.string());
    return true;
}

bool EditorContext::saveScene(const std::filesystem::path& path) {
    if (playing) {
        log::warn("Zatrzymaj gre (Stop), zeby zapisac scene");
        return false;
    }
    auto& cam = scene.settings().camera;
    cam.position = camera.position;
    cam.yawDeg = camera.yawDeg;
    cam.pitchDeg = camera.pitchDeg;

    std::string error;
    if (!scene::SceneSerializer::saveToFile(scene, path, &error)) {
        log::error("Zapis nie powiodl sie: {}", error);
        return false;
    }
    scenePath = path;
    dirty = false;
    log::info("Zapisano {}", path.string());
    return true;
}

bool EditorContext::save() {
    if (scenePath.empty()) {
        requestSaveAsDialog = true;
        return false;
    }
    return saveScene(scenePath);
}

std::string EditorContext::windowTitle() const {
    std::string title = "Kaput Studio - ";
    title += scenePath.empty() ? scene.settings().name : scenePath.filename().string();
    if (dirty) title += " *";
    return title;
}

} // namespace kaput::editor
