// Testy logiki swiata (bez okna i GPU). Uruchamiane przez CTest.
#include <kaput/core/JobSystem.h>
#include <kaput/core/Log.h>
#include <kaput/math/Frustum.h>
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

} // namespace

int main() {
    log::setMinLevel(log::Level::Warn);

    const std::vector<TestCase> tests = {
        {"chunkCoords", chunkCoords},       {"floatingOrigin", floatingOrigin},
        {"terrainDeterminism", terrainDeterminism}, {"chunkMesh", chunkMesh},
        {"frustum", frustum},               {"streaming", streaming},
    };

    for (const auto& t : tests) {
        const int before = g_failures;
        t.fn();
        std::printf("[%s] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }

    std::printf("\n%s (%d failure(s))\n", g_failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
