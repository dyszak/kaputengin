// Testy logiki silnika (bez okna i GPU). Uruchamiane przez CTest.
#include <kaput/core/JobSystem.h>
#include <kaput/core/Log.h>
#include <kaput/geometry/Primitives.h>
#include <kaput/math/Frustum.h>
#include <kaput/math/Ray.h>
#include <kaput/scene/Scene.h>
#include <kaput/scene/SceneSerializer.h>
#include <kaput/scripting/ScriptEngine.h>
#include <kaput/world/ChunkMesher.h>
#include <kaput/world/FloatingOrigin.h>
#include <kaput/world/TerrainGenerator.h>
#include <kaput/world/WorldStreamer.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace kaput;
using namespace kaput::world;

namespace {

int g_failures = 0;

#define CHECK(expr)                                                                  \
    do {                                                                             \
        if (!(expr)) {                                                               \
            std::printf("  FAILED: %s  (%s:%d)\n", #expr, __FILE__, __LINE__);       \
            ++g_failures;                                                            \
        }                                                                            \
    } while (0)

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

void chunkCoords() {
    CHECK((chunkCoordFromWorld({0.0, 0.0, 0.0}, 256.0) == ChunkCoord{0, 0}));
    CHECK((chunkCoordFromWorld({255.9, 0.0, 256.0}, 256.0) == ChunkCoord{0, 1}));
    CHECK((chunkCoordFromWorld({-0.1, 0.0, -256.0}, 256.0) == ChunkCoord{-1, -1}));
    CHECK((chunkCoordFromWorld({-256.1, 0.0, 1e7}, 256.0) == ChunkCoord{-2, 39062}));
    CHECK(chunkOrigin({-2, 3}, 256.0) == WorldPos(-512.0, 0.0, 768.0));
}

void floatingOrigin() {
    FloatingOrigin origin(1000.0, 256.0);
    CHECK(!origin.update({500.0, 0.0, 500.0}));
    CHECK(origin.rebaseCount() == 0);

    // 10 000 km od srodka swiata.
    const WorldPos far{1.0e7 + 123.456, 50.0, -3.0e6 + 0.25};
    CHECK(origin.update(far));
    CHECK(origin.rebaseCount() == 1);
    CHECK(std::fmod(origin.origin().x, 256.0) == 0.0);

    // Lokalna pozycja jest mala i precyzyjna (mm), mimo ogromnych wspolrzednych swiata.
    const glm::vec3 local = origin.toLocal(far);
    CHECK(std::abs(local.x) < 256.0f && std::abs(local.z) < 256.0f);
    const WorldPos back = origin.toWorld(local);
    CHECK(std::abs(back.x - far.x) < 1e-3 && std::abs(back.z - far.z) < 1e-3);
}

void terrainDeterminism() {
    TerrainSettings s;
    s.seed = 42;
    const TerrainGenerator a(s), b(s);
    s.seed = 43;
    const TerrainGenerator c(s);

    bool anyDifferent = false;
    for (int i = 0; i < 100; ++i) {
        const double x = i * 97.3 - 4000.0, z = i * -51.7 + 1.0e6;
        const double ha = a.heightAt(x, z);
        CHECK(std::isfinite(ha));
        CHECK(ha == b.heightAt(x, z));
        if (ha != c.heightAt(x, z)) anyDifferent = true;
    }
    CHECK(anyDifferent);
}

void chunkMesh() {
    const TerrainGenerator terrain;
    const int base = 32;
    const ChunkMeshData m = buildChunkMesh(terrain, {0, 0}, 0, 256.0, base);
    CHECK(m.resolution == 32);
    CHECK(m.vertices.size() == 33u * 33u + 4u * 33u);
    CHECK(m.indices.size() == 32u * 32u * 6u + 4u * 32u * 12u);
    CHECK(m.minY <= m.maxY);
    for (auto idx : m.indices) CHECK(idx < m.vertices.size());

    const ChunkMeshData lod2 = buildChunkMesh(terrain, {0, 0}, 2, 256.0, base);
    CHECK(lod2.resolution == 8);

    // Wspolna krawedz sasiednich chunkow musi miec identyczne wysokosci (brak szczelin).
    const ChunkMeshData right = buildChunkMesh(terrain, {1, 0}, 0, 256.0, base);
    const std::size_t vpr = 33;
    for (std::size_t z = 0; z < vpr; ++z) {
        CHECK(m.vertices[z * vpr + 32].position.y == right.vertices[z * vpr + 0].position.y);
    }
}

void frustum() {
    const glm::mat4 proj = glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.5f, 1000.0f);
    const glm::mat4 view = glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const Frustum f = Frustum::fromMatrix(proj * view);
    CHECK(f.intersectsAabb({-1.0f, -1.0f, -11.0f}, {1.0f, 1.0f, -9.0f}));   // przed kamera
    CHECK(!f.intersectsAabb({-1.0f, -1.0f, 9.0f}, {1.0f, 1.0f, 11.0f}));    // za kamera
    CHECK(!f.intersectsAabb({-1.0f, -1.0f, -2000.0f}, {1.0f, 1.0f, -1500.0f})); // za far plane

    // Reverse-Z (jak w FlyCamera): near/far zamienione, culling musi dzialac tak samo.
    const glm::mat4 rev = glm::perspectiveRH_ZO(glm::radians(70.0f), 16.0f / 9.0f, 1000.0f, 0.5f);
    const Frustum r = Frustum::fromMatrix(rev * view);
    CHECK(r.intersectsAabb({-1.0f, -1.0f, -11.0f}, {1.0f, 1.0f, -9.0f}));
    CHECK(!r.intersectsAabb({-1.0f, -1.0f, 9.0f}, {1.0f, 1.0f, 11.0f}));
    CHECK(!r.intersectsAabb({-1.0f, -1.0f, -2000.0f}, {1.0f, 1.0f, -1500.0f}));
    CHECK(!r.intersectsAabb({50.0f, -1.0f, -11.0f}, {52.0f, 1.0f, -9.0f})); // poza bokiem
}

void streaming() {
    JobSystem jobs(2);
    auto terrain = std::make_shared<TerrainGenerator>();

    StreamingSettings s;
    s.viewDistance = 3;
    s.baseResolution = 8;
    s.lodDistances = {1.5};
    s.maxUploadsPerFrame = 100;

    std::unordered_set<ChunkCoord, ChunkCoordHash> loaded;
    int unloads = 0;
    {
        WorldStreamer streamer(terrain, jobs, s);
        streamer.setCallbacks([&](ChunkMeshData&& m) { loaded.insert(m.coord); },
                              [&](ChunkCoord c) {
                                  loaded.erase(c);
                                  ++unloads;
                              });

        auto pumpUntil = [&](const WorldPos& focus, auto done) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (std::chrono::steady_clock::now() < deadline) {
                streamer.update(focus);
                if (done()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return false;
        };

        const WorldPos start{128.0, 0.0, 128.0};
        CHECK(pumpUntil(start, [&] {
            const auto& st = streamer.stats();
            return st.jobsInFlight == 0 && st.residentChunks == st.desiredChunks && st.desiredChunks > 0;
        }));
        CHECK(loaded.size() == streamer.stats().desiredChunks);
        CHECK(loaded.count({0, 0}) == 1);

        // Odlatujemy daleko: wszystkie stare chunki musza zostac wyladowane.
        const WorldPos far{1.0e6, 0.0, 1.0e6};
        const auto oldCount = loaded.size();
        CHECK(pumpUntil(far, [&] {
            const auto& st = streamer.stats();
            return st.jobsInFlight == 0 && st.residentChunks == st.desiredChunks;
        }));
        CHECK(unloads == static_cast<int>(oldCount));
        CHECK(loaded.count({0, 0}) == 0);
        CHECK(loaded.count(chunkCoordFromWorld(far, s.chunkSize)) == 1);
    } // destruktor streamera nie moze sie zawiesic
}

// --- scena -------------------------------------------------------------------

bool nearlyEqual(const glm::dmat4& a, const glm::dmat4& b, double eps = 1e-9) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (std::abs(a[c][r] - b[c][r]) > eps) return false;
    return true;
}

void sceneHierarchy() {
    scene::Scene s;
    auto folder = s.createEntity("Folder");
    auto a = s.createPart("A", geometry::PrimitiveShape::Block, folder);
    auto b = s.createPart("B", geometry::PrimitiveShape::Sphere, a);
    CHECK(s.entityCount() == 3);
    CHECK(s.roots().size() == 1);
    CHECK(b.parent() == a);
    CHECK(s.isAncestorOf(folder, b));
    CHECK(!s.setParent(folder, b)); // cykl
    CHECK(s.findById(b.id()) == b);

    // Zmiana rodzica zachowuje pozycje w swiecie.
    folder.transform().position = {100.0, 0.0, 0.0};
    a.transform().position = {0.0, 5.0, 0.0};
    a.transform().rotation = glm::angleAxis(0.7, glm::dvec3(0.0, 1.0, 0.0));
    a.transform().scale = {2.0, 3.0, 4.0};
    const glm::dmat4 before = s.worldMatrix(a);
    CHECK(s.setParent(a, scene::Entity{}));
    CHECK(s.roots().size() == 2);
    CHECK(nearlyEqual(before, s.worldMatrix(a), 1e-6));

    auto copy = s.duplicate(a);
    CHECK(copy.id() != a.id());
    CHECK(copy.children().size() == 1);
    CHECK(s.entityCount() == 5);

    const UUID bId = b.id(); // po usunieciu uchwyt b jest niewazny
    s.destroyEntity(a);
    CHECK(s.entityCount() == 3);
    CHECK(!b.valid());
    CHECK(!s.findById(bId));
}

void sceneSerialization() {
    scene::Scene s;
    s.settings().name = "Test";
    s.settings().terrain.seed = 77;
    s.settings().lighting.fogDensity = 0.01f;
    auto folder = s.createEntity("Grupa");
    auto part = s.createPart("Kula", geometry::PrimitiveShape::Sphere, folder);
    part.transform().position = {1.0e7 + 0.125, 12.5, -3.0};
    part.transform().rotation = glm::normalize(glm::dquat(0.9, 0.1, 0.3, 0.0));
    part.get<scene::PartComponent>().color = {1.0f, 0.5f, 0.25f};
    s.createScript("Skrypt", "print('hej')\n", part);

    const std::string json = scene::SceneSerializer::toJson(s);
    scene::Scene loaded;
    std::string error;
    CHECK(scene::SceneSerializer::fromJson(loaded, json, &error));
    CHECK(loaded.settings().name == "Test");
    CHECK(loaded.settings().terrain.seed == 77);
    CHECK(loaded.entityCount() == 3);

    auto p = loaded.findById(part.id());
    CHECK(p.valid());
    if (p) {
        CHECK(p.name() == "Kula");
        CHECK(p.parent().id() == folder.id());
        CHECK(p.transform().position == part.transform().position); // double bez strat
        CHECK(p.get<scene::PartComponent>().shape == geometry::PrimitiveShape::Sphere);
        CHECK(nearlyEqual(loaded.worldMatrix(p), s.worldMatrix(part), 1e-9));
        CHECK(p.children().size() == 1);
        if (p.children().size() == 1) {
            auto sc = loaded.wrap(p.children()[0]);
            CHECK(sc.objectClass() == scene::ObjectClass::Script);
            CHECK(sc.get<scene::ScriptComponent>().source == "print('hej')\n");
        }
    }
    CHECK(scene::SceneSerializer::toJson(loaded) == json); // stabilny format

    CHECK(!scene::SceneSerializer::fromJson(loaded, "{ \"format\": \"inny\" }", &error));
}

void picking() {
    Ray ray{{0.0, 0.0, 10.0}, {0.0, 0.0, -1.0}};
    auto t = intersectAabb(ray, glm::dvec3(-1.0), glm::dvec3(1.0));
    CHECK(t && std::abs(*t - 9.0) < 1e-9);
    t = intersectSphere(ray, {0.0, 0.0, 0.0}, 2.0);
    CHECK(t && std::abs(*t - 8.0) < 1e-9);
    CHECK(!intersectAabb(ray, {5.0, 5.0, -1.0}, {6.0, 6.0, 1.0}));

    scene::Scene s;
    auto nearPart = s.createPart("Blisko", geometry::PrimitiveShape::Block);
    nearPart.transform().position = {0.0, 0.0, 2.0};
    auto farPart = s.createPart("Daleko", geometry::PrimitiveShape::Sphere);
    farPart.transform().position = {0.0, 0.0, -5.0};
    farPart.transform().scale = glm::dvec3(4.0);
    auto hit = s.raycast(ray);
    CHECK(hit && hit->entity == nearPart && std::abs(hit->distance - 7.5) < 1e-9);

    s.destroyEntity(nearPart);
    hit = s.raycast(ray);
    CHECK(hit && hit->entity == farPart && std::abs(hit->distance - 13.0) < 1e-9);
}

void primitives() {
    using geometry::PrimitiveShape;
    for (int i = 0; i < static_cast<int>(PrimitiveShape::Count); ++i) {
        const auto shape = static_cast<PrimitiveShape>(i);
        const geometry::MeshData m = geometry::makePrimitive(shape);
        CHECK(!m.vertices.empty() && m.indices.size() % 3 == 0);

        PrimitiveShape parsed{};
        CHECK(geometry::primitiveFromName(geometry::primitiveName(shape), parsed) && parsed == shape);

        for (std::size_t t = 0; t < m.indices.size(); t += 3) {
            const auto& a = m.vertices[m.indices[t]];
            const auto& b = m.vertices[m.indices[t + 1]];
            const auto& c = m.vertices[m.indices[t + 2]];
            CHECK(glm::all(glm::lessThanEqual(glm::abs(a.position), glm::vec3(0.5001f))));
            // Trojkaty CCW patrzac z zewnatrz (zgodnie z normalna) - wazne dla backface cullingu.
            const glm::vec3 geometric = glm::cross(b.position - a.position, c.position - a.position);
            if (glm::length(geometric) > 1e-6f) CHECK(glm::dot(geometric, a.normal + b.normal + c.normal) > 0.0f);
        }
    }
    CHECK(geometry::makeBlock().indices.size() == 36);
}

void luaScripts() {
    scene::Scene s;
    auto part = s.createPart("Kostka", geometry::PrimitiveShape::Block);
    part.transform().position = {0.0, 10.0, 0.0};
    s.createScript("Skrypt", R"(
        local part = script.Parent
        assert(part.Name == "Kostka" and part.ClassName == "Part" and part:IsA("BasePart"))
        part.Color = Color3.fromRGB(255, 0, 0)
        RunService.Heartbeat:Connect(function(dt)
            part.Position = part.Position + Vector3.new(0, dt, 0)
        end)
        local waited = task.wait(0.5)
        assert(waited >= 0.5)
        local p = Instance.new("Part", workspace)
        p.Name = "Nowy"
        p.Position = Vector3.new(1, 2, 3)
        assert(workspace:FindFirstChild("Nowy") == p)
        assert((Vector3.new(1, 2, 2) * 2).Magnitude == 6)
    )", part);

    scripting::ScriptEngine engine(s);
    engine.start();
    CHECK(engine.stats().scriptsStarted == 1);
    CHECK(engine.stats().errors == 0);
    CHECK(engine.stats().heartbeatConnections == 0); // liczone w update()

    auto findByName = [&](const std::string& name) {
        for (entt::entity e : s.roots())
            if (s.wrap(e).name() == name) return s.wrap(e);
        return scene::Entity{};
    };
    CHECK(!findByName("Nowy"));
    for (int i = 0; i < 10; ++i) engine.update(0.1);
    CHECK(engine.stats().errors == 0);
    CHECK(engine.stats().heartbeatConnections == 1);
    CHECK(std::abs(part.transform().position.y - 11.0) < 1e-9);
    CHECK(part.get<scene::PartComponent>().color == glm::vec3(1.0f, 0.0f, 0.0f));
    auto created = findByName("Nowy");
    CHECK(created.valid());
    if (created) CHECK(created.transform().position == glm::dvec3(1.0, 2.0, 3.0));

    // Bledy nie przerywaja silnika, a piaskownica nie daje dostepu do systemu.
    CHECK(!engine.run("error('test-blad')"));
    CHECK(engine.lastError().find("test-blad") != std::string::npos);
    CHECK(!engine.run("to nie jest lua"));
    CHECK(engine.run("assert(io == nil and os == nil and require == nil and dofile == nil)"));
    CHECK(!engine.run("while true do end")); // przerwane po ~1 s
    CHECK(engine.run("local ok = pcall(function() return workspace.Nieznane end) assert(not ok)"));
}

} // namespace
int main() {
    log::setMinLevel(log::Level::Warn);

    const std::vector<TestCase> tests = {
        {"chunkCoords", chunkCoords},       {"floatingOrigin", floatingOrigin},
        {"terrainDeterminism", terrainDeterminism}, {"chunkMesh", chunkMesh},
        {"frustum", frustum},               {"streaming", streaming},
        {"sceneHierarchy", sceneHierarchy}, {"sceneSerialization", sceneSerialization},
        {"picking", picking},               {"primitives", primitives},
        {"luaScripts", luaScripts},
    };

    for (const auto& t : tests) {
        const int before = g_failures;
        t.fn();
        std::printf("[%s] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }

    std::printf("\n%s (%d failure(s))\n", g_failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
