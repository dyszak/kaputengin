#include "EditorContext.h"

#include <kaput/scene/SceneSerializer.h>

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace kaput::editor {

using geometry::PrimitiveShape;
using scene::Entity;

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

Entity EditorContext::insertFolder(Entity parent) {
    beginEdit();
    Entity e = scene.createEntity("Folder", parent);
    select(e);
    return e;
}

// Szablon nowego skryptu - pokazuje najczestsze elementy API (docs/SCRIPTING.md).
constexpr const char* kScriptTemplate = R"(-- Skrypt uruchamia się po naciśnięciu "Graj" (F5).
-- script.Parent to obiekt, w którym leży skrypt. API: docs/SCRIPTING.md
local part = script.Parent

print("Witaj z " .. part.Name)

RunService.Heartbeat:Connect(function(dt)
    -- wykonywane w każdej klatce; dt = czas klatki w sekundach
end)
)";

Entity EditorContext::insertScript(Entity parent) {
    beginEdit();
    Entity e = scene.createScript("Script", kScriptTemplate, parent);
    select(e);
    openScript(e);
    return e;
}

void EditorContext::openScript(Entity script) {
    if (script && script.has<scene::ScriptComponent>()) openScriptId = script.id();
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

void EditorContext::startPlay(PlayMode mode) {
    if (playing) return;
    playSnapshot = scene::SceneSerializer::toJson(scene);
    playing = true;
    playMode = mode;
    editorCamera = camera;
    playerMove = glm::dvec3(0.0);
    playerJump = false;
    log::info("{}", mode == PlayMode::Play ? "=== Graj ===" : "=== Uruchom (bez gracza) ===");

    physics = std::make_unique<physics::PhysicsWorld>(scene);
    scripts = std::make_unique<scripting::ScriptEngine>(scene);
    scripts->setPhysics(physics.get());
    if (mode == PlayMode::Play) spawnPlayer(); // przed skryptami - moga od razu znalezc workspace.Gracz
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
    bodyPart("Oko", PrimitiveShape::Block, {0.0, 1.58, 0.26}, {0.3, 0.08, 0.06}, {0.1f, 0.1f, 0.12f});
    playerId = player.id();
    playerBodyId = body.id();
    physics->spawnCharacter(playerSpawn, playerBodyId);

    playerCamera.yawDeg = camera.yawDeg;
    playerCamera.pitchDeg = -20.0f;
    playerCamera.distance = 12.0;
    playerFacing = std::atan2(std::cos(glm::radians(static_cast<double>(camera.yawDeg))),
                              std::sin(glm::radians(static_cast<double>(camera.yawDeg))));
}

void EditorContext::updatePlay(double dt) {
    if (!playing) return;
    if (hasPlayer()) physics->setCharacterInput(playerMove, playerJump);
    physics->update(dt);
    scripts->fireTouched(physics->takeContacts());
    scripts->update(dt);
    if (!hasPlayer()) return;

    auto state = physics->character();
    if (!state) return;
    if (state->position.y < physics->settings().fallenPartsDestroyHeight) {
        log::info("Gracz spadl - odrodzenie");
        physics->spawnCharacter(playerSpawn, playerBodyId);
        state = physics->character();
    }

    // Postac obraca sie w strone ruchu.
    if (glm::length(playerMove) > 0.1) playerFacing = std::atan2(playerMove.x, playerMove.z);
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
    addPart("Podloga", PrimitiveShape::Block, house, {0.0, 0.5, 0.0}, {14.0, 1.0, 12.0}, {0.45f, 0.42f, 0.40f});
    addPart("Sciana", PrimitiveShape::Block, house, {0.0, 4.0, -5.5}, {14.0, 6.0, 1.0}, wall);
    addPart("Sciana", PrimitiveShape::Block, house, {-6.5, 4.0, 0.0}, {1.0, 6.0, 10.0}, wall);
    addPart("Sciana", PrimitiveShape::Block, house, {6.5, 4.0, 0.0}, {1.0, 6.0, 10.0}, wall);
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

    // Fizyka: tu pojawia sie gracz (Graj, F5), obok stos skrzyn (Anchored = false) i przycisk z Touched.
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
    scene.createScript("Pilki", R"(-- Nadepnij przycisk, a z nieba spadnie piłka (Touched + Anchored = false).
local button = script.Parent
local ready = true
button.Touched:Connect(function(other)
    -- Gracz dotyka częścią ciała, której rodzicem jest "Gracz" (jak postać w Roblox).
    if not ready or other.Parent == nil or other.Parent.Name ~= "Gracz" then return end
    ready = false
    button.Color = Color3.fromRGB(60, 200, 80)
    local ball = Instance.new("Part")
    ball.Name = "Pilka"
    ball.Shape = "Sphere"
    ball.Size = Vector3.new(1.5, 1.5, 1.5)
    ball.Color = Color3.fromRGB(255, 220, 40)
    ball.Position = button.Position + Vector3.new(0, 12, 0)
    print("Pilka!")
    task.wait(1)
    button.Color = Color3.fromRGB(215, 40, 40)
    ready = true
end)
)", button);

    camera.position = base + glm::dvec3(10.0, 18.0, 40.0);
    camera.yawDeg = -100.0f;
    camera.pitchDeg = -20.0f;
    // Przykladowe skrypty: widac je po nacisnieciu "Graj" (F5).
    scene.createScript("Podskakiwanie", R"(-- Kula podskakuje i zmienia kolor.
local part = script.Parent
local start = part.Position
local t = 0
RunService.Heartbeat:Connect(function(dt)
    t = t + dt
    part.Position = start + Vector3.new(0, math.abs(math.sin(t * 3)) * 4, 0)
    part.Color = Color3.new(0.2, 0.55 + 0.4 * math.sin(t), 0.95)
end)
)", ball);
    scene.createScript("Obrot", R"(-- Walec obraca się, a co 2 sekundy nad nim pojawia się nowy klocek.
local part = script.Parent
local angle = 0
RunService.Heartbeat:Connect(function(dt)
    angle = angle + 90 * dt
    part.Rotation = Vector3.new(0, angle, 0)
end)
for i = 1, 5 do
    task.wait(2)
    local block = Instance.new("Part", part.Parent)
    block.Name = "Klocek" .. i
    block.Size = Vector3.new(2, 2, 2)
    block.Position = part.Position + Vector3.new(0, 6 + i * 2.5, 0)
    block.Color = Color3.fromRGB(255, 60 * i, 40)
    print("Utworzono " .. block.Name)
end
)", pillar);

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
