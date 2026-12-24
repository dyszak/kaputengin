// Testy logiki silnika (bez okna i GPU). Uruchamiane przez CTest.
#include <kaput/core/Image.h>
#include <kaput/core/JobSystem.h>
#include <kaput/core/Log.h>
#include <kaput/geometry/CanopyMap.h>
#include <kaput/geometry/ClusterMesh.h>
#include <kaput/geometry/Primitives.h>
#include <kaput/geometry/TreeGenerator.h>
#include <kaput/geometry/TreeGeometry.h>
#include <kaput/geometry/VoxelMesh.h>
#include <kaput/math/DistanceCulling.h>
#include <kaput/math/Frustum.h>
#include <kaput/math/LightClusters.h>
#include <kaput/render/GraphicsSettings.h>
#include <kaput/math/ShadowCascades.h>
#include <kaput/math/ShadowClipmap.h>
#include <kaput/math/Ray.h>
#include <kaput/physics/PhysicsWorld.h>
#include <kaput/scene/Scene.h>
#include <kaput/scene/SceneSerializer.h>
#include <kaput/scripting/ApiDocs.h>
#include <kaput/scripting/LuaLexer.h>
#include <kaput/scripting/ScriptEngine.h>
#include <kaput/shader/SurfaceShader.h>
#include <kaput/world/ChunkMesher.h>
#include <kaput/world/FloatingOrigin.h>
#include <kaput/world/ForestProxy.h>
#include <kaput/world/TerrainGenerator.h>
#include <kaput/world/Vegetation.h>
#include <kaput/world/WorldStreamer.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <thread>
#include <unordered_map>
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

void trees() {
    using namespace geometry;
    // Drzewa geometryczne (1.9): liscie/igly z trojkatow, rozsadny budzet trojkatow, deterministyczne.
    for (int type = 0; type < kTreeTypeCount; ++type)
        for (int variant = 0; variant < kTreeTypeVariants; ++variant) {
            const auto t = static_cast<TreeType>(type);
            const TreeMesh m = generateTreeGeometry(t, variant);
            const std::size_t triangles = m.indices.size() / 3;
            bool inRange = true, finite = true, cards = false, foliage = false;
            for (std::uint32_t i : m.indices) inRange = inRange && i < m.vertices.size();
            for (const TreeVertex& v : m.vertices) {
                finite = finite && std::isfinite(v.position.x + v.position.y + v.position.z + v.normal.x + v.wind.w) &&
                         v.wind.x >= 0.0f && v.wind.x <= 1.0f && v.wind.y >= 0.0f && v.wind.y <= 1.0f;
                const int surface = static_cast<int>(v.wind.w);
                cards = cards || surface == 1 || surface == 2;
                foliage = foliage || surface >= 3;
            }
            if (std::getenv("KAPUT_TREE_STATS"))
                std::printf("%s %d: %zu tri, %zu vert, h %.1f, w %.1f\n", treeTypeName(t), variant, triangles,
                            m.vertices.size(), m.boundsMax.y, m.boundsMax.x - m.boundsMin.x);
            CHECK(inRange && finite && !cards && m.indices.size() % 3 == 0);
            // Kolejnosc wierzcholkow zgodna z normalnymi (shadery klastrow odwracaja normalna tylu trojkata).
            std::size_t reversed = 0;
            for (std::size_t i = 0; inRange && i + 2 < m.indices.size(); i += 3) {
                const TreeVertex& a = m.vertices[m.indices[i]];
                const TreeVertex& b = m.vertices[m.indices[i + 1]];
                const TreeVertex& c = m.vertices[m.indices[i + 2]];
                const glm::vec3 g = glm::cross(b.position - a.position, c.position - a.position);
                if (glm::dot(g, a.normal + b.normal + c.normal) < 0.0f) ++reversed;
            }
            CHECK(reversed == 0);
            CHECK(foliage == (t != TreeType::Dead));
            CHECK(triangles > 500 && triangles < 80000);
            CHECK(m.boundsMin.y > -0.5f && m.boundsMax.y > 1.0f && m.boundsMax.y < 30.0f);
            CHECK(generateTreeGeometry(t, variant).indices.size() == m.indices.size());
            // Pien do kolizji (fizyka) bez budowania siatki - jak w siatce.
            const TreeTrunk trunk = treeTrunk(t, variant);
            CHECK(trunk.radius == m.trunkRadius && trunk.height == m.trunkHeight);
            CHECK((t == TreeType::Bush) == (trunk.height == 0.0f));
        }
    // Hierarchia klastrow drzewa z liscmi jako elementami: kazdy poziom wyraznie mniejszy, najgrubszy maly.
    {
        const TreeMesh m = generateTreeGeometry(TreeType::Oak, 0);
        MeshData mesh;
        std::vector<glm::vec4> extra;
        std::vector<std::uint8_t> foliage;
        for (const TreeVertex& v : m.vertices) {
            mesh.vertices.push_back({v.position, v.normal, v.uv});
            extra.push_back(v.wind);
            foliage.push_back(v.wind.w >= 3.0f ? 1 : 0);
        }
        mesh.indices = m.indices;
        ClusterBuildOptions options;
        options.extra = extra;
        options.foliage = foliage;
        const ClusterMesh cm = buildClusterMesh(mesh, options);
        CHECK(cm.extra.size() == cm.vertices.size() && cm.vertices.size() > mesh.vertices.size());
        std::vector<std::size_t> perLevel(cm.levelCount, 0), foliagePerLevel(cm.levelCount, 0);
        for (const MeshCluster& c : cm.clusters) {
            const auto depth = static_cast<std::size_t>(cm.groups[c.group].depth);
            perLevel[depth] += c.triangleCount;
            for (std::uint32_t t = 0; t < c.triangleCount; ++t)
                if (cm.extra[cm.clusterVertices[c.vertexOffset + cm.clusterTriangles[c.triangleOffset + t * 3]]].w >= 3.0f)
                    ++foliagePerLevel[depth];
        }
        if (std::getenv("KAPUT_TREE_STATS"))
            for (std::size_t d = 0; d < perLevel.size(); ++d)
                std::printf("level %zu: %zu tri (%zu foliage)\n", d, perLevel[d], foliagePerLevel[d]);
        CHECK(perLevel.size() > 4 && perLevel.back() < perLevel.front() / 20);
        CHECK(foliagePerLevel[1] > foliagePerLevel[0] / 4 && foliagePerLevel[1] < foliagePerLevel[0]);
    }

    // Rozmieszczenie: deterministyczne, w chunku, na siatce terenu, niezalezne od LOD siatki (poza wysokoscia).
    world::TerrainSettings ts;
    ts.seed = 20261206;
    const world::TerrainGenerator terrain(ts);
    std::size_t total = 0, present = 0, conifers = 0;
    for (int cz = -6; cz <= 6; cz += 3)
        for (int cx = -6; cx <= 6; cx += 3) {
            const world::ChunkCoord coord{cx, cz};
            const auto mesh = world::buildChunkMesh(terrain, coord, 0, 256.0, 64);
            const auto a = world::placeTrees(terrain, mesh, 256.0);
            const auto b = world::placeTrees(terrain, world::buildChunkMesh(terrain, coord, 2, 256.0, 64), 256.0);
            CHECK(a.size() == b.size());
            for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
                CHECK(a[i].position.x == b[i].position.x && a[i].kind == b[i].kind && a[i].presence == b[i].presence);
            for (const auto& t : a) {
                CHECK(t.position.x >= 0.0f && t.position.x <= 256.0f && t.position.z >= 0.0f && t.position.z <= 256.0f);
                CHECK(t.position.y > 4.0f && t.kind < static_cast<std::uint32_t>(kTreeKinds));
                CHECK(std::abs(world::sampleChunkMesh(mesh, 256.0, t.position.x, t.position.z) - t.position.y) < 1e-3f);
                ++total;
                if (world::treePresent(t, 1.0f)) ++present;
                if (treeSpecies(static_cast<int>(t.kind)) == TreeSpecies::Conifer) ++conifers;
                // Drzewo geometryczne (1.9b, to samo w common/forest.glsl): gatunek zgodny z rodzajem.
                CHECK(t.geoKind < static_cast<std::uint32_t>(kTreeGeometryKinds));
                const TreeType geo = treeTypeOf(static_cast<int>(t.geoKind));
                const bool needles = geo == TreeType::Pine || geo == TreeType::Spruce;
                CHECK((treeSpecies(static_cast<int>(t.kind)) == TreeSpecies::Bush) == (geo == TreeType::Bush));
                CHECK((treeSpecies(static_cast<int>(t.kind)) == TreeSpecies::Conifer) == needles);
            }
        }
    CHECK(total > 500 && present > 100 && present < total && conifers > 0);

    // Siatka lasu (GPU liczy drzewa z niej i z siatki terenu): probki co 32 m, interpolacja trafia w probki,
    // wysokosci komorek obejmuja siatke; gestosc prawdziwego lasu (kandydaci co 4 m).
    {
        const world::ChunkCoord coord{1, -2};
        const auto grid = world::forestGrid(terrain, coord, 256.0);
        CHECK(grid.cells == 8 && grid.samples.size() == 81u);
        const glm::vec4 s = world::sampleForest(grid, 64.0f, 96.0f);
        CHECK(glm::length(s - grid.samples[3 * 9 + 2]) < 1e-4f);
        CHECK(std::abs(grid.samples[0].z - static_cast<float>(terrain.heightAt(256.0, -512.0))) < 1e-3f);
        const auto mesh = world::buildChunkMesh(terrain, coord, 1, 256.0, 64);
        const auto heights = world::forestCellHeights(mesh, 256.0);
        CHECK(heights.size() == 64u);
        for (const auto& t : world::placeTrees(terrain, mesh, 256.0)) {
            const auto cell = static_cast<std::size_t>(static_cast<int>(t.position.z / 32.0f) * 8 + static_cast<int>(t.position.x / 32.0f));
            CHECK(t.position.y >= heights[cell].x - 1e-3f && t.position.y <= heights[cell].y + 1e-3f);
        }
    }
    // Daleki las (1.11): maska komorek obejmuje kazda korone (takze z pasa sasiada), laka zostaje pusta; zasieg korony
    // wystarcza najszerszym gatunkom.
    {
        float reach = 0.0f;
        for (int kind = 0; kind < kTreeGeometryKinds; ++kind) {
            if (treeTypeOf(kind) == TreeType::Bush || treeTypeOf(kind) == TreeType::Sapling) continue;
            const TreeMesh m = generateTreeGeometry(treeTypeOf(kind), kind % kTreeTypeVariants);
            for (const TreeVertex& v : m.vertices) reach = std::max(reach, std::hypot(v.position.x, v.position.z));
        }
        CHECK(reach * 1.25f <= world::kForestCrownReach);
        // Poza chunkiem siatka lasu jest przedluzona (jak na GPU): liniowo z dwoch skrajnych punktow.
        const world::ForestGrid edge = world::forestGrid(terrain, {3, -2}, 256.0);
        const glm::vec4 inner = world::sampleForest(edge, 224.0f, 64.0f), rim = world::sampleForest(edge, 256.0f, 64.0f);
        CHECK(glm::length(world::sampleForest(edge, 268.0f, 64.0f) - (rim + (rim - inner) * (12.0f / 32.0f))) < 0.01f);
        std::size_t set = 0, checked = 0;
        const std::uint32_t seed = world::forestSeed(terrain);
        for (int i = 0; i < 25; ++i) {
            const world::ChunkCoord coord{(i % 5 - 2) * 3, (i / 5 - 2) * 3};
            const auto grid = world::forestGrid(terrain, coord, 256.0);
            const std::uint64_t mask = world::forestProxyCells(seed, coord, grid, 256.0);
            for (int b = 0; b < 64; ++b) set += (mask >> b) & 1u;
            for (const auto& t : world::placeTrees(terrain, world::buildChunkMesh(terrain, coord, 3, 256.0, 64), 256.0)) {
                if (!world::inForestProxy(t)) continue;
                const int cell = static_cast<int>(t.position.z / 32.0f) * 8 + static_cast<int>(t.position.x / 32.0f);
                CHECK(((mask >> cell) & 1u) != 0u);
                ++checked;
            }
        }
        CHECK(checked > 100 && set > 0 && set < 25 * 64);
    }
    {
        // Najgestszy las w okolicy: w pelnym lesie (las ~1) setki drzew na ha.
        std::size_t best = 0;
        for (int i = 0; i < 169; ++i) {
            const world::ChunkCoord coord{(i % 13 - 6) * 2, (i / 13 - 6) * 2};
            std::size_t n = 0;
            for (const auto& t : world::placeTrees(terrain, world::buildChunkMesh(terrain, coord, 3, 256.0, 64), 256.0))
                if (world::treePresent(t, 1.0f)) ++n;
            best = std::max(best, n);
        }
        CHECK(best > 1500); // chunk = 6,55 ha -> > 230 / ha
    }

    // Kolizje pni (fizyka): promien poziomy w pien drzewa trafia; bez drzew w scenie - nie.
    world::ChunkCoord coord{0, 0};
    std::vector<world::TreeInstance> placed;
    const world::TreeInstance* tree = nullptr;
    for (int i = 0; i < 169 && !tree; ++i) { // pierwszy chunk z drzewem (nie morze/laka)
        coord = {i % 13 - 6, i / 13 - 6};
        placed = world::placeTrees(terrain, world::buildChunkMesh(terrain, coord, 0, world::kDefaultChunkSize, 64),
                                   world::kDefaultChunkSize);
        for (const auto& t : placed)
            if (world::treePresent(t, 1.0f) &&
                treeTrunk(treeTypeOf(static_cast<int>(t.geoKind)), static_cast<int>(t.geoKind) % kTreeTypeVariants).height > 2.0f) {
                tree = &t;
                break;
            }
    }
    CHECK(tree != nullptr);
    if (tree) {
        const world::WorldPos root = world::chunkOrigin(coord) + glm::dvec3(tree->position);
        for (const bool enabled : {true, false}) {
            scene::Scene s;
            s.settings().terrain.seed = ts.seed;
            s.settings().terrain.trees = enabled;
            physics::PhysicsWorld world(s);
            const auto hit = world.raycast(root + glm::dvec3(-4.0, 1.2, 0.0), {1.0, 0.0, 0.0}, 4.0);
            CHECK(enabled ? (hit && hit->distance < 4.0 && hit->normal.x < -0.5) : !hit);
        }
    }
}

void distanceCulling() {
    // Fov 60 stopni: projScale = 1 / tan(30) ~ 1.73. Kostka 1 m (promien ~0.87 m).
    ObjectCulling c{.camera = glm::vec3(0.0f), .projScale = 1.0f / std::tan(glm::radians(30.0f)), .minScreenSize = 0.004f};
    const glm::vec3 half(0.5f);
    auto at = [&](float z, float drawDistance) { return visibleAtDistance(c, glm::vec3(0, 0, z) - half, glm::vec3(0, 0, z) + half, drawDistance); };
    CHECK(at(-10.0f, 0.0f));          // blisko
    CHECK(at(-300.0f, 0.0f));         // ~0.5% ekranu - jeszcze widoczna
    CHECK(!at(-500.0f, 0.0f));        // ~0.3% - za mala
    CHECK(!at(-50.0f, 40.0f));        // dalej niz jej drawDistance
    CHECK(at(-30.0f, 40.0f));
    c.camera = glm::vec3(0.0f, 0.0f, -10.0f);
    CHECK(at(-10.0f, 0.1f));          // kamera w srodku obiektu - zawsze widoczny
    c = ObjectCulling{};              // wylaczone
    CHECK(at(-100000.0f, 0.0f));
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

// Dziennik zmian sceny (1.8c): renderer Partow przelicza tylko zmienione.
void sceneChanges() {
    scene::Scene s;
    CHECK(s.takeChanges().all); // nowa scena - wszystko
    CHECK(!s.takeChanges().all && s.takeChanges().entities.empty());
    auto folder = s.createEntity("Folder");
    auto a = s.createPart("A", geometry::PrimitiveShape::Block, folder);
    auto has = [](const scene::SceneChanges& c, entt::entity e) {
        return std::find(c.entities.begin(), c.entities.end(), e) != c.entities.end();
    };
    CHECK(has(s.takeChanges(), a.handle())); // nowy Part (on_construct)
    const scene::Entity& ca = a;
    (void)ca.get<scene::PartComponent>().color; // odczyt const - bez wpisu
    (void)s.registry().get<scene::PartComponent>(a.handle());
    CHECK(s.takeChanges().entities.empty());
    a.transform().position.x = 5.0;
    CHECK(has(s.takeChanges(), a.handle()));
    a.get<scene::PartComponent>().color = {1.0f, 0.0f, 0.0f};
    CHECK(has(s.takeChanges(), a.handle()));
    folder.transform().position.y = 2.0; // rodzic - odbiorca przechodzi poddrzewo
    CHECK(has(s.takeChanges(), folder.handle()));
    s.setWorldMatrix(a, glm::translate(glm::dmat4(1.0), glm::dvec3(1.0)));
    CHECK(has(s.takeChanges(), a.handle()));
    auto b = s.createPart("B", geometry::PrimitiveShape::Sphere);
    (void)s.takeChanges();
    CHECK(s.setParent(b, a));
    CHECK(has(s.takeChanges(), b.handle()));
    const entt::entity bh = b.handle();
    s.destroyEntity(a); // usuwa tez B
    CHECK(has(s.takeChanges(), bh));
    // przepelnienie bez odbiorcy -> all
    auto c = s.createPart("C", geometry::PrimitiveShape::Block);
    for (int i = 0; i < 10000; ++i) c.transform().position.x = i;
    CHECK(s.takeChanges().all);
    s.clear();
    CHECK(s.takeChanges().all);
}

void sceneSerialization() {
    scene::Scene s;
    s.settings().name = "Test";
    s.settings().terrain.seed = 77;
    s.settings().lighting.fogDensity = 0.01f;
    s.settings().lighting.cloudCover = 0.75f;
    s.settings().lighting.cloudSpeed = 3.0f;
    auto folder = s.createEntity("Grupa");
    auto part = s.createPart("Kula", geometry::PrimitiveShape::Sphere, folder);
    part.transform().position = {1.0e7 + 0.125, 12.5, -3.0};
    part.transform().rotation = glm::normalize(glm::dquat(0.9, 0.1, 0.3, 0.0));
    part.get<scene::PartComponent>().color = {1.0f, 0.5f, 0.25f};
    part.get<scene::PartComponent>().drawDistance = 150.0f;
    s.createScript("Skrypt", "print('hej')\n", part);

    const std::string json = scene::SceneSerializer::toJson(s);
    scene::Scene loaded;
    std::string error;
    CHECK(scene::SceneSerializer::fromJson(loaded, json, &error));
    CHECK(loaded.settings().name == "Test");
    CHECK(loaded.settings().terrain.seed == 77);
    CHECK(loaded.settings().lighting.cloudCover == 0.75f && loaded.settings().lighting.cloudSpeed == 3.0f);
    CHECK(loaded.entityCount() == 3);

    auto p = loaded.findById(part.id());
    CHECK(p.valid());
    if (p) {
        CHECK(p.name() == "Kula");
        CHECK(p.parent().id() == folder.id());
        CHECK(p.transform().position == part.transform().position); // double bez strat
        CHECK(p.get<scene::PartComponent>().shape == geometry::PrimitiveShape::Sphere);
        CHECK(p.get<scene::PartComponent>().drawDistance == 150.0f);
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

// Wirtualna geometria (1.7a): klastry, hierarchia uproszczen, ciecie bez dziur, cache binarny.
bool near(float a, float b, float eps) { return std::abs(a - b) <= eps; }

// Daleki las bez instancji (1.11): kazde miejsce ma dokladnie jedna postac, kolumny i mapy koron.
void forestProxy() {
    using namespace world;
    // Regula: dla kazdej komorki 32 m rysuja ja albo drzewa, albo dokladnie jeden wezel; brak dziur i podwojnych.
    const float margin = kForestCrownReach;
    const glm::vec2 heights(-10.0f, 60.0f);
    std::size_t trees = 0, proxies = 0, both = 0, levelsSeen[3] = {};
    for (const float switchDistance : {200.0f, 620.0f, 1285.0f, 2600.0f})
        for (const float treeDistance : {500.0f, 900.0f, 2500.0f})
            for (const float shadow : {0.0f, 350.0f, 525.0f}) {
                const ForestProxyRule rule{switchDistance, std::min(shadow, treeDistance), treeDistance};
                for (int step = 0; step < 90; ++step) {
                    const float along = static_cast<float>(step) * 61.0f;
                    const glm::vec3 camera(-along, 20.0f + static_cast<float>(step % 5) * 90.0f, 128.0f - along * 0.4f);
                    for (int finest = 0; finest <= kForestProxyNone; ++finest)
                        for (int cz = 0; cz < 8; ++cz)
                            for (int cx = 0; cx < 8; ++cx) {
                                int drawn = 0;
                                for (int l = finest; l < kForestProxyLevels; ++l)
                                    if (forestProxyDrawn(rule, camera, l, cx >> l, cz >> l, finest, margin, heights)) {
                                        ++drawn;
                                        ++levelsSeen[l];
                                    }
                                CHECK(drawn <= 1);
                                // Drzewa komorki: w zasiegu i nie zastapione.
                                const glm::vec2 own = forestProxyDistances(camera, 0, cx, cz, margin, heights);
                                const bool hidden = forestProxyHidesTrees(rule, camera, cx, cz, finest, margin, heights);
                                const bool full = own.y <= treeDistance && !hidden; // cala komorka z drzewami
                                if (finest == kForestProxyNone) {
                                    CHECK(drawn == 0 && !hidden);
                                    continue;
                                }
                                CHECK(drawn == 1 || full);  // bez dziur
                                if (hidden) CHECK(drawn == 1); // drzewa znikaja tylko tam, gdzie jest proxy
                                trees += full && drawn == 0;
                                proxies += drawn == 1 && !full;
                                both += drawn == 1 && full; // pas nakladki szerokosci komorki
                            }
                }
            }
    CHECK(trees > 1000 && proxies > 1000 && both > 0 && both < proxies / 5);
    CHECK(levelsSeen[0] > 0 && levelsSeen[1] > 0 && levelsSeen[2] > 0);
    // Prog: dwa razy wiekszy = dwa razy blizej; 4K jak 1080p (ten sam kat).
    CHECK(near(forestProxySwitchDistance(1.428f, 900.0f, 1.0f), 1285.2f, 0.5f));
    CHECK(near(forestProxySwitchDistance(1.428f, 900.0f, 2.0f) * 2.0f, forestProxySwitchDistance(1.428f, 900.0f, 1.0f), 0.01f));
    CHECK(near(forestProxySwitchDistance(1.428f, 2160.0f, 1.0f), forestProxySwitchDistance(1.428f, 1080.0f, 1.0f), 0.01f));
    // Strony: pelna maska = wszystkie wezly od poziomu finest, pojedyncza komorka = po jednym na poziom.
    CHECK(forestProxyPages(~0ull, 0) == kForestProxyNodes && forestProxyPages(~0ull, 2) == 4);
    CHECK(forestProxyPages(1ull << 37, 0) == 3 && forestProxyPages(0, 0) == 0);
    CHECK(forestProxyOccupied(1ull << 37, 0, 5, 4) && forestProxyOccupied(1ull << 37, 1, 2, 2) &&
          !forestProxyOccupied(1ull << 37, 1, 3, 2));

    // Kolumna: gora nigdy ponizej, dol nigdy powyzej prawdziwego (z dokladnoscia kroku), takze na cala wysokosc wezla.
    for (const float range : {9.0f, 31.0f, 140.0f})
        for (int i = 0; i < 200; ++i) {
            ForestColumn c;
            c.top = range * (0.05f + 0.95f * static_cast<float>(i) / 199.0f);
            c.bottom = i % 3 == 0 ? 0.0f : c.top * 0.8f;
            c.normal = {std::cos(static_cast<float>(i)) * 0.9f, std::sin(static_cast<float>(i)) * 0.9f};
            c.type = static_cast<std::uint32_t>(i % 8);
            c.tint = static_cast<float>(i % 16) / 15.0f;
            c.trunk = i % 2 == 0;
            const std::uint32_t bits = encodeForestColumn(c, range);
            const ForestColumn d = decodeForestColumn(bits, range);
            CHECK(bits != 0 && d.top >= c.top - range * 1e-3f && d.top <= c.top + range / 250.0f);
            CHECK(d.bottom <= c.bottom + range * 1e-3f && d.bottom >= c.bottom - range / 62.0f);
            CHECK(glm::length(d.normal - c.normal) < 0.06f && d.type == c.type && near(d.tint, c.tint, 0.01f) && d.trunk == c.trunk);
        }

    // Mapa korony: deb z gory jest pelniejszy w srodku niz na skraju, dol pod gora, normalna na zewnatrz.
    using namespace geometry;
    const CanopyMap map = buildCanopyMap(buildVoxelMesh(buildTreeClusterMesh(TreeType::Oak, 0)), TreeType::Oak, 0);
    CHECK(!map.empty() && map.halfWidth > 2.0f && map.height > 5.0f && map.trunkRadius > 0.05f && map.crownBase > 0.1f);
    int inner = 0, outer = 0, innerAll = 0, outerAll = 0;
    float outward = 0.0f;
    for (int z = 0; z < CanopyMap::kDim; ++z)
        for (int x = 0; x < CanopyMap::kDim; ++x) {
            const glm::vec2 p = (glm::vec2(x, z) + 0.5f) / (CanopyMap::kDim * 0.5f) - 1.0f;
            const glm::uvec2 t = map.texels[static_cast<std::size_t>(z * CanopyMap::kDim + x)];
            const bool present = (t.x & 0xFFFFu) != 0;
            const float r = glm::length(p);
            (r < 0.5f ? innerAll : outerAll)++;
            if (!present) continue;
            (r < 0.5f ? inner : outer)++;
            CHECK((t.x >> 16) <= (t.x & 0xFFFFu));
            const glm::vec2 n = glm::vec2(static_cast<float>(t.y & 255u), static_cast<float>((t.y >> 8) & 255u)) / 127.0f - 1.0f;
            outward += glm::dot(n, p);
        }
    CHECK(inner * 2 > innerAll && inner * outerAll > outer * innerAll && outward > 0.0f);
}

// Woksele dla daleka (1.10): kodowanie, szescian (sciany kryja, wnetrze puste), drzewo (poziomy, rozmiar, trafienia).
void voxels() {
    using namespace geometry;
    for (const glm::vec3 n : {glm::vec3(0, 1, 0), glm::vec3(0, 0, -1), glm::normalize(glm::vec3(1, -2, 3))}) {
        VoxelSample s;
        s.normal = n;
        s.opacity = 0.6f;
        s.ao = 0.4f;
        s.surface = 3;
        const VoxelSample d = decodeVoxel(encodeVoxel(s));
        CHECK(glm::dot(d.normal, n) > 0.995f && std::abs(d.opacity - 0.6f) < 0.01f && std::abs(d.ao - 0.4f) < 0.04f &&
              d.surface == 3);
    }
    {
        const ClusterMesh box = buildClusterMesh(makeBlock());
        const VoxelMesh v = buildVoxelMesh(box, {.resolution = 8, .levels = 2});
        CHECK(v.levels.size() == 2);
        CHECK(std::abs(v.levels[1].origin.w - 2.0f * v.levels[0].origin.w) < 1e-6f);
        const auto hit = voxelRaycast(v, 0, {0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 1.0f});
        CHECK(hit && std::abs(hit->t - 4.5f) < 0.07f); // srodek woksela ze sciana z = -0.5
        if (hit) {
            const auto bits = voxelAt(v, 0, hit->voxel);
            CHECK(bits && decodeVoxel(*bits).opacity > 0.9f && decodeVoxel(*bits).normal.z < -0.9f);
        }
        const auto coarse = voxelRaycast(v, 1, {0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 1.0f});
        CHECK(coarse && std::abs(coarse->t - 4.5f) < 0.2f);
        CHECK(!voxelRaycast(v, 0, {0.0f, 2.0f, -5.0f}, {0.0f, 0.0f, 1.0f})); // obok
        CHECK(!voxelAt(v, 0, glm::ivec3(4, 4, 4)));                       // wnetrze puste
        const auto side = voxelRaycast(v, 0, {5.0f, 0.1f, 0.2f}, {-2.0f, 0.0f, 0.0f}); // kierunek nienormowany
        CHECK(side && std::abs(side->t - 2.25f) < 0.04f);
    }
    {
        const ClusterMesh tree = buildTreeClusterMesh(TreeType::Oak, 0);
        const VoxelMesh v = buildVoxelMesh(tree);
        const VoxelMesh again = buildVoxelMesh(tree);
        CHECK(v.voxels == again.voxels && v.bricks.size() == again.bricks.size());
        CHECK(v.levels.size() == 5 && v.voxels.size() > 1000 && v.bytes() < 8u * 1024 * 1024);
        for (std::size_t l = 1; l < v.levels.size(); ++l) CHECK(v.levels[l].brickCount < v.levels[l - 1].brickCount);
        CHECK(v.levels[0].dims.x <= 17 && v.levels[0].dims.y <= 17 && v.levels[0].dims.z <= 17);
        std::size_t leaves = 0, bark = 0;
        for (std::uint32_t bits : v.voxels) {
            const std::uint32_t s = decodeVoxel(bits).surface;
            leaves += s == 3 ? 1 : 0;
            bark += s == 0 ? 1 : 0;
        }
        CHECK(leaves > bark && bark > 0);
        // Korona z gory i z boku pokryta; liscie w gornej czesci korony maja normalne ku gorze (swiatlo z gory).
        const glm::vec3 c(tree.bounds);
        for (std::uint32_t l = 0; l < v.levels.size(); ++l) {
            int hits = 0;
            for (int i = -2; i <= 2; ++i)
                for (int j = -2; j <= 2; ++j) {
                    const glm::vec3 o = c + glm::vec3(static_cast<float>(i), 0.0f, static_cast<float>(j)) * (tree.bounds.w * 0.12f);
                    hits += voxelRaycast(v, l, o + glm::vec3(0.0f, 100.0f, 0.0f), {0.0f, -1.0f, 0.0f}) ? 1 : 0;
                }
            CHECK(hits >= 15); // woksele zostaja z prawdopodobienstwem = krycie (rzadki srodek korony debu)
            int side = 0;
            for (int i = -2; i <= 2; ++i)
                for (int j = -2; j <= 2; ++j) {
                    const glm::vec3 o = c + glm::vec3(-100.0f, tree.bounds.w * (0.2f + 0.12f * static_cast<float>(i)),
                                                      tree.bounds.w * 0.12f * static_cast<float>(j));
                    side += voxelRaycast(v, l, o, {1.0f, 0.0f, 0.0f}) ? 1 : 0;
                }
            if (std::getenv("KAPUT_TREE_STATS")) std::printf("level %u: %d/25 hits from side\n", l, side);
            CHECK(side >= 15);
            const VoxelLevel& level = v.levels[l];
            float up = 0.0f;
            int count = 0;
            for (int z = 0; z < static_cast<int>(level.dims.z * 4); ++z)
                for (int y = 0; y < static_cast<int>(level.dims.y * 4); ++y)
                    for (int x = 0; x < static_cast<int>(level.dims.x * 4); ++x) {
                        const float py = level.origin.y + (static_cast<float>(y) + 0.5f) * level.origin.w;
                        if (py < c.y + tree.bounds.w * 0.3f) continue;
                        const auto bits = voxelAt(v, l, {x, y, z});
                        if (!bits || decodeVoxel(*bits).surface != 3) continue;
                        up += decodeVoxel(*bits).normal.y;
                        ++count;
                    }
            if (std::getenv("KAPUT_TREE_STATS")) std::printf("level %u: %d/25 hits from above, top leaves %d normal.y %.2f\n", l, hits, count, up / static_cast<float>(std::max(count, 1)));
            if (l <= 2) CHECK(count > 0);
            if (count >= 3) CHECK(up / static_cast<float>(count) > 0.4f);
        }
        if (std::getenv("KAPUT_TREE_STATS"))
            std::printf("oak voxels: %zu levels, %zu bricks, %zu voxels, %zu KB\n", v.levels.size(), v.bricks.size(),
                        v.voxels.size(), v.bytes() / 1024);
    }
}

void clusterMesh() {
    using namespace kaput::geometry;
    const MeshData sphere = makeSphere(256, 128); // ~65 tys. trojkatow, szew UV i bieguny
    const ClusterMesh cm = buildClusterMesh(sphere);
    CHECK(cm.sourceTriangles == sphere.indices.size() / 3);
    CHECK(!cm.clusters.empty() && !cm.groups.empty() && !cm.nodes.empty());
    CHECK(cm.levelCount >= 5);

    std::uint32_t level0 = 0;
    bool limits = true, indices = true, errors = true, groupsOk = true;
    for (std::size_t i = 0; i < cm.clusters.size(); ++i) {
        const MeshCluster& c = cm.clusters[i];
        limits &= c.triangleCount > 0 && c.triangleCount <= kClusterMaxTriangles && c.vertexCount <= kClusterMaxVertices;
        for (std::uint32_t k = 0; k < c.triangleCount * 3; ++k) indices &= cm.clusterTriangles[c.triangleOffset + k] < c.vertexCount;
        for (std::uint32_t k = 0; k < c.vertexCount; ++k) indices &= cm.clusterVertices[c.vertexOffset + k] < cm.vertices.size();
        errors &= c.lodError <= c.parentError;
        const ClusterGroup& g = cm.groups[c.group];
        groupsOk &= i >= g.clusterOffset && i < g.clusterOffset + g.clusterCount;
        if (c.refined < 0) level0 += c.triangleCount;
    }
    CHECK(limits);
    CHECK(indices);
    CHECK(errors);
    CHECK(groupsOk);
    CHECK(level0 == cm.sourceTriangles);

    // Pole powierzchni wybranych trojkatow (ciecie bez dziur i podwojnych klastrow ~ pole kuli).
    auto area = [&](const std::vector<std::uint32_t>& sel) {
        double a = 0.0;
        for (std::uint32_t ci : sel) {
            const MeshCluster& c = cm.clusters[ci];
            for (std::uint32_t t = 0; t < c.triangleCount; ++t) {
                glm::vec3 p[3];
                for (int k = 0; k < 3; ++k)
                    p[k] = cm.vertices[cm.clusterVertices[c.vertexOffset + cm.clusterTriangles[c.triangleOffset + t * 3 + k]]].position;
                a += 0.5 * glm::length(glm::cross(p[1] - p[0], p[2] - p[0]));
            }
        }
        return a;
    };
    const std::vector<std::uint32_t> all = [&] {
        std::vector<std::uint32_t> v;
        for (std::uint32_t i = 0; i < cm.clusters.size(); ++i)
            if (cm.clusters[i].refined < 0) v.push_back(i);
        return v;
    }();
    const double fullArea = area(all);

    ClusterView view;
    view.proj = 1.0f / std::tan(glm::radians(30.0f));
    view.threshold = 0.0f; // bez bledu: tylko geometria oryginalna
    view.camera = glm::vec3(0.0f, 0.0f, 3.0f);
    const auto exact = selectClusters(cm, view);
    CHECK(exact == all);

    view.threshold = 1.0f / 1080.0f;
    std::uint32_t previous = ~0u;
    bool monotonic = true, validCut = true, areaOk = true;
    for (float d = 1.5f; d < 5000.0f; d *= 2.0f) {
        view.camera = glm::vec3(0.0f, 0.0f, d);
        const auto sel = selectClusters(cm, view);
        const std::uint32_t tris = clusterTriangleCount(cm, sel);
        monotonic &= tris <= previous + previous / 20;
        previous = tris;
        // Klaster i jego bezposrednie uproszczenie nigdy razem.
        std::unordered_set<std::uint32_t> selectedGroups;
        for (std::uint32_t c : sel) selectedGroups.insert(cm.clusters[c].group);
        for (std::uint32_t c : sel)
            if (cm.clusters[c].refined >= 0) validCut &= !selectedGroups.count(static_cast<std::uint32_t>(cm.clusters[c].refined));
        // Uproszczona kula ma mniejsze pole (do ~6% przy jednym klastrze); dziura lub podwojny klaster - skok.
        const double a = area(sel);
        areaOk &= a > fullArea * 0.9 && a < fullArea * 1.005;
    }
    CHECK(monotonic);
    CHECK(validCut);
    CHECK(areaOk);
    view.camera = glm::vec3(0.0f, 0.0f, 3000.0f);
    CHECK(clusterTriangleCount(cm, selectClusters(cm, view)) < cm.sourceTriangles / 50);

    // Cache binarny: te same dane (z danymi dodatkowymi wierzcholka), uszkodzony = blad.
    ClusterMesh withExtra = cm;
    withExtra.extra.assign(cm.vertices.size(), glm::vec4(0.25f, 0.5f, 0.75f, 1.0f));
    ClusterMesh extraLoaded;
    CHECK(deserializeClusterMesh(serializeClusterMesh(withExtra), extraLoaded) && extraLoaded.extra == withExtra.extra);
    const std::vector<std::uint8_t> bytes = serializeClusterMesh(cm);
    ClusterMesh loaded;
    CHECK(deserializeClusterMesh(bytes, loaded));
    CHECK(loaded.clusters.size() == cm.clusters.size() && loaded.nodes.size() == cm.nodes.size() &&
          loaded.levelCount == cm.levelCount && loaded.clusterTriangles == cm.clusterTriangles);
    view.camera = glm::vec3(0.0f, 0.0f, 20.0f);
    CHECK(selectClusters(loaded, view) == selectClusters(cm, view));
    std::vector<std::uint8_t> broken(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(bytes.size() / 2));
    ClusterMesh bad;
    CHECK(!deserializeClusterMesh(broken, bad));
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
    s.createScript("Skrypt", R"lua(
        assert(self.name == "Kostka" and self.class == "Part" and self:isA("Part") and self:isA("Object"))
        assert(script.class == "Script" and script.parent == self)
        self.color = color.hex("#ff0000")
        assert(self.color.hex == "#ff0000" and self.color == color.rgb(255, 0, 0))
        scene.on("update", function(dt)
            self.position = self.position + vec3(0, dt, 0)
        end)
        local waited = wait(0.5)
        assert(waited >= 0.5)
        local p = scene.create("Part", { name = "Nowy", position = vec3(1, 2, 3), shape = "SPHERE",
                                         attrs = { hp = 10, tag = "wrog", dir = vec3.up, tint = color.blue } })
        assert(p.anchored == false and p.shape == "sphere" and p.size == vec3(2))
        assert(scene.find("Nowy") == p and #scene.findAll("Nowy") == 1)
        assert(p.attrs.hp == 10 and p.attrs.tag == "wrog" and p.attrs.dir == vec3.up and p.attrs.tint == color.blue)
        p.attrs.hp = p.attrs.hp - 3
        p.attrs.tag = nil
        local n = 0
        for k, v in pairs(p.attrs) do n = n + 1 end
        assert(n == 3)
        -- typy
        assert((vec3(1, 2, 2) * 2).length == 6 and vec3(3).x == 3 and vec3(1, 2, 3):with{y = 0} == vec3(1, 0, 3))
        local q = quat.axis(vec3.up, 90)
        assert((q * vec3.forward - vec3.left).length < 1e-9)
        assert(math.abs(quat.euler(0, 45, 0).euler.y - 45) < 1e-9)
        assert(color.hsv(120, 1, 1) == color(0, 1, 0))
        -- hierarchia i sciezki
        local folder = scene.create("Folder", { name = "Domek" })
        local wall = scene.create("Part", { name = "Sciana", parent = folder, anchored = true })
        assert(scene.find("Domek/Sciana") == wall and folder:find("Sciana") == wall and folder:child("Sciana") == wall)
        assert(wall:isDescendantOf(folder) and #folder:descendants() == 1)
        wall:lookAt(wall.position + vec3(1, 0, 0))
        assert((wall.rotation.forward - vec3.right).length < 1e-6)
        local copy = wall:clone({ name = "Kopia" })
        assert(copy.parent == folder and copy.name == "Kopia" and copy ~= wall)
        -- zdarzenia: destroy, timery
        destroyed = false
        copy:on("destroy", function() destroyed = true end)
        copy:destroy()
        assert(copy.alive == false and not pcall(function() return copy.name end))
        ticks = 0
        local timer = every(0.1, function() ticks = ticks + 1 end)
        delay(0.25, function() timer:off() end)
        _G.ok = true
    )lua", part);

    scripting::ScriptEngine engine(s);
    engine.start();
    CHECK(engine.stats().scriptsStarted == 1);
    CHECK(engine.stats().errors == 0);

    for (int i = 0; i < 10; ++i) engine.update(0.1);
    CHECK(engine.stats().errors == 0);
    CHECK(engine.stats().updateConnections == 1);
    CHECK(std::abs(part.transform().position.y - 11.0) < 1e-9);
    CHECK(part.get<scene::PartComponent>().color == glm::vec3(1.0f, 0.0f, 0.0f));
    CHECK(engine.run("assert(_G.ok == true)"));
    CHECK(engine.run("assert(destroyed == nil)")); // zmienne skryptu nie wyciekaja do innych skryptow
    for (int i = 0; i < 10; ++i) engine.update(0.1);
    CHECK(engine.stats().errors == 0);

    // Atrybuty trafiaja do sceny i przetrwaja zapis/odczyt.
    scene::Entity created;
    for (entt::entity e : s.roots())
        if (s.wrap(e).name() == "Nowy") created = s.wrap(e);
    CHECK(created.valid());
    if (created) {
        CHECK(created.transform().position == glm::dvec3(1.0, 2.0, 3.0));
        const std::string json = scene::SceneSerializer::toJson(s);
        scene::Scene loaded;
        CHECK(scene::SceneSerializer::fromJson(loaded, json));
        const auto& attrs = loaded.findById(created.id()).get<scene::AttributesComponent>().values;
        CHECK(attrs.size() == 3);
        CHECK(std::get<double>(attrs.at("hp")) == 7.0);
        CHECK(std::get<glm::dvec3>(attrs.at("dir")) == glm::dvec3(0.0, 1.0, 0.0));
        CHECK(scene::SceneSerializer::toJson(loaded) == json);
    }

    // Bledy nie przerywaja silnika, a piaskownica nie daje dostepu do systemu.
    CHECK(!engine.run("error('test-blad')"));
    CHECK(engine.lastError().find("test-blad") != std::string::npos);
    CHECK(!engine.run("to nie jest lua"));
    CHECK(engine.run("assert(io == nil and os == nil and require == nil and dofile == nil)"));
    CHECK(!engine.run("while true do end")); // przerwane po ~1 s
    CHECK(!engine.run("scene.find('Nowy').nieznane = 1"));
    CHECK(engine.lastError().find("nieznane") != std::string::npos);
    CHECK(engine.run("assert(player == nil and input.down('w') == false and time.now > 0)"));
}

void simulate(physics::PhysicsWorld& world, double seconds) {
    for (double t = 0.0; t < seconds; t += 1.0 / 60.0) world.update(1.0 / 60.0);
}

void physicsBodies() {
    scene::Scene s;
    s.settings().terrain.enabled = false;
    auto floor = s.createPart("Podloga", geometry::PrimitiveShape::Block);
    floor.transform().scale = {20.0, 1.0, 20.0}; // zakotwiczona (domyslnie)
    auto box = s.createPart("Skrzynka", geometry::PrimitiveShape::Block);
    box.get<scene::PartComponent>().anchored = false;
    box.transform().position = {0.0, 5.0, 0.0};
    box.transform().scale = {2.0, 2.0, 2.0};
    auto ghost = s.createPart("Duch", geometry::PrimitiveShape::Sphere);
    ghost.get<scene::PartComponent>().anchored = false;
    ghost.get<scene::PartComponent>().canCollide = false;
    ghost.transform().position = {3.0, 5.0, 0.0};
    const UUID boxId = box.id(), ghostId = ghost.id(), floorId = floor.id();

    physics::PhysicsSettings ps;
    ps.fallenPartsDestroyHeight = -50.0;
    physics::PhysicsWorld world(s, ps);
    simulate(world, 2.0);
    CHECK(world.stats().bodies == 3);

    // Skrzynka spadla na podloge (gora podlogi y = 0.5, polowa skrzynki = 1).
    const double boxY = s.findById(boxId).transform().position.y;
    CHECK(std::abs(boxY - 1.5) < 0.05);
    CHECK(floor.transform().position == WorldPos(0.0)); // zakotwiczona stoi

    bool touchedFloor = false;
    for (const auto& c : world.takeContacts()) touchedFloor |= c.part == boxId && c.other == floorId;
    CHECK(touchedFloor);

    // CanCollide = false: przelatuje przez podloge i znika ponizej FallenPartsDestroyHeight.
    simulate(world, 4.0);
    CHECK(!s.findById(ghostId));

    // Predkosc / impuls i przesuniecie skryptem.
    world.setLinearVelocity(boxId, {0.0, 10.0, 0.0});
    world.update(1.0 / 60.0);
    CHECK(s.findById(boxId).transform().position.y > boxY);
    s.findById(boxId).transform().position = {0.0, 20.0, 0.0};
    world.update(1.0 / 60.0);
    CHECK(s.findById(boxId).transform().position.y > 19.0);

    // Zmiana Anchored w trakcie gry: skrzynka zawisa w powietrzu.
    s.findById(boxId).get<scene::PartComponent>().anchored = true;
    simulate(world, 1.0);
    CHECK(std::abs(s.findById(boxId).transform().position.y - 20.0) < 0.5);
}

void physicsTerrainAndCharacter() {
    scene::Scene s; // teren wlaczony
    const TerrainGenerator terrain(TerrainSettings{.seed = s.settings().terrain.seed});
    const double ground = terrain.heightAt(10.0, 10.0);

    auto ball = s.createPart("Pilka", geometry::PrimitiveShape::Sphere);
    ball.get<scene::PartComponent>().anchored = false;
    ball.transform().position = {10.0, ground + 5.0, 10.0};
    const UUID ballId = ball.id();

    auto pad = s.createPart("Platforma", geometry::PrimitiveShape::Block);
    pad.transform().scale = {6.0, 1.0, 6.0};
    pad.transform().position = {40.0, terrain.heightAt(40.0, 40.0) + 30.0, 40.0};
    const UUID padId = pad.id();
    auto avatar = s.createEntity("Gracz");
    const UUID avatarId = avatar.id();

    physics::PhysicsWorld world(s);
    simulate(world, 3.0);
    CHECK(world.stats().terrainChunks > 0);
    const double ballY = s.findById(ballId).transform().position.y;
    CHECK(ballY > ground - 1.0 && ballY < ground + 2.0); // lezy na terenie (moze sie toczyc)

    // Gracz laduje na platformie, chodzi i skacze.
    const WorldPos padTop = pad.transform().position + glm::dvec3(0.0, 0.5, 0.0);
    world.spawnCharacter(padTop + glm::dvec3(0.0, 2.0, 0.0), avatarId);
    simulate(world, 1.5);
    auto st = world.character();
    CHECK(st && st->onGround);
    CHECK(st && std::abs(st->position.y - padTop.y) < 0.1);
    bool touchedPad = false;
    for (const auto& c : world.takeContacts()) touchedPad |= c.part == avatarId && c.other == padId;
    CHECK(touchedPad);

    world.setCharacterInput({1.0, 0.0, 0.0}, false);
    simulate(world, 0.25);
    st = world.character();
    CHECK(st && st->position.x > padTop.x + 1.0);
    world.setCharacterInput({0.0, 0.0, 0.0}, true);
    simulate(world, 0.2);
    st = world.character();
    CHECK(st && !st->onGround && st->position.y > padTop.y + 0.5);
    world.setCharacterInput({0.0, 0.0, 0.0}, false);
    simulate(world, 1.5);
    st = world.character();
    CHECK(st && st->onGround);
}

void luaPhysics() {
    scene::Scene s;
    s.settings().terrain.enabled = false;
    auto floor = s.createPart("Podloga", geometry::PrimitiveShape::Block);
    floor.transform().scale = {30.0, 1.0, 30.0};
    s.createScript("Pulapka", R"lua(
        local floor = self
        assert(floor.anchored == true and floor.collide == true)
        assert(floor.drawDistance == 0)
        floor.drawDistance = 500
        assert(floor.drawDistance == 500)
        floor.drawDistance = 0
        hits, ends, maxSpeed = 0, 0, 0
        floor:on("touch", function(other, contact)
            hits = hits + 1
            lastHit = other.name
            maxSpeed = math.max(maxSpeed, contact.speed)
            assert(contact.normal.y > 0.9 and not contact.terrain) -- od podlogi w strone kuli
            other.color = color.red
        end)
        floor:on("touchEnd", function(other) ends = ends + 1 end)
        local ball = scene.create("Part", { name = "Kula", shape = "sphere", position = vec3(0, 6, 0) })
        wait(2)
        assert(hits == 1 and lastHit == "Kula", "touch: " .. tostring(hits))
        assert(maxSpeed > 5, "predkosc uderzenia " .. maxSpeed)
        assert(ball.position.y < 2.5 and ball.mass > 0)
        -- raycast w dol trafia kule, z pominieciem kuli - podloge
        local hit = scene.raycast(vec3(0, 20, 0), vec3.down)
        assert(hit and hit.object == ball and hit.normal.y > 0.9, "raycast")
        hit = scene.raycast(vec3(0, 20, 0), vec3.down, 100, ball)
        assert(hit and hit.object == floor and math.abs(hit.position.y - 0.5) < 1e-3)
        assert(scene.raycast(vec3(0, 20, 0), vec3.up) == nil)
        -- odbicie: touchEnd, potem zawieszenie w powietrzu
        ball.velocity = vec3(0, 20, 0)
        wait(0.2)
        assert(ends >= 1 and ball.velocity.y > 5 and ball.position.y > 2)
        ball.anchored = true
        local y = ball.position.y
        wait(0.5)
        assert(math.abs(ball.position.y - y) < 1e-6)
        scene.gravity = vec3(0, 0, 0)
        assert(scene.gravity == vec3.zero)
        _G.done = true
    )lua", floor);

    physics::PhysicsWorld world(s);
    scripting::ScriptEngine engine(s);
    engine.setPhysics(&world);
    engine.start();
    for (int i = 0; i < 4 * 60; ++i) {
        world.update(1.0 / 60.0);
        engine.fireContacts(world.takeContacts());
        engine.update(1.0 / 60.0);
    }
    CHECK(engine.stats().errors == 0);
    CHECK(engine.run("assert(_G.done == true)"));
}

// Usuwanie obiektow w trakcie gry (z fizyka, kontaktami i skryptami) - regresja crasha.
void deleteDuringPlay() {
    scene::Scene s; // z terenem
    auto floor = s.createPart("Podloga", geometry::PrimitiveShape::Block);
    floor.transform().scale = {40.0, 1.0, 40.0};
    floor.transform().position = {0.0, 400.0, 0.0};
    auto folder = s.createEntity("Skrzynie");
    for (int i = 0; i < 6; ++i) {
        auto crate = s.createPart("Skrzynia", geometry::PrimitiveShape::Block, folder);
        crate.get<scene::PartComponent>().anchored = false;
        crate.transform().position = {i * 1.1 - 3.0, 402.0 + i * 2.0, 0.0};
    }
    auto avatar = s.createEntity("Gracz");
    auto body = s.createPart("Tulow", geometry::PrimitiveShape::Cylinder, avatar);
    body.get<scene::PartComponent>().canCollide = false;
    s.createScript("Niszczyciel", R"lua(
        self:on("touch", function(other)
            if other and other.name == "Skrzynia" and other.alive then other:destroy() end
        end)
        every(0.3, function()
            local list = scene.findAll("Skrzynia")
            if #list > 0 then list[1].parent:destroy() end -- caly folder razem z dziecmi
        end)
    )lua", floor);

    physics::PhysicsWorld world(s);
    world.spawnCharacter({0.0, 401.0, 0.0}, body.id());
    scripting::ScriptEngine engine(s);
    engine.setPhysics(&world);
    engine.setPlayer(avatar.id(), body.id());
    engine.start();
    const UUID floorId = floor.id();
    for (int i = 0; i < 90; ++i) {
        if (i == 40) s.destroyEntity(s.findById(avatar.id())); // usuniecie wygladu gracza
        if (i == 60) s.destroyEntity(s.findById(floorId));    // usuniecie obiektu ze skryptem i kontaktami
        world.update(1.0 / 60.0);
        engine.fireContacts(world.takeContacts());
        engine.update(1.0 / 60.0);
    }
    CHECK(engine.stats().errors == 0);
    CHECK(s.entityCount() == 0); // skrypt byl dzieckiem podlogi - zniknal razem z nia
    CHECK(world.stats().bodies == 0);
}

void sceneSettingsSerialization() {
    scene::Scene s;
    s.settings().physics.gravity = {0.0, -3.7, 0.0};
    s.settings().player.walkSpeed = 12.5;
    s.settings().player.jumpSpeed = 3.0;
    const std::string json = scene::SceneSerializer::toJson(s);
    scene::Scene loaded;
    CHECK(scene::SceneSerializer::fromJson(loaded, json));
    CHECK(loaded.settings().physics.gravity == glm::dvec3(0.0, -3.7, 0.0));
    CHECK(loaded.settings().player.walkSpeed == 12.5);
    CHECK(loaded.settings().player.jumpSpeed == 3.0);
}

} // namespace
void luaLexer() {
    using scripting::TokenKind;
    scripting::LexState st;
    std::vector<scripting::Token> t;
    scripting::tokenizeLine(R"(local s = "hi" .. x -- koniec)", st, t);
    std::vector<TokenKind> kinds;
    for (const auto& tok : t)
        if (tok.kind != TokenKind::Whitespace) kinds.push_back(tok.kind);
    CHECK((kinds == std::vector<TokenKind>{TokenKind::Keyword, TokenKind::Identifier, TokenKind::Operator,
                                           TokenKind::String, TokenKind::Operator, TokenKind::Identifier,
                                           TokenKind::Comment}));
    // dlugi komentarz przez kilka linii
    scripting::tokenizeLine("x = 1 --[[ start", st, t);
    CHECK(st.longLevel == 0 && st.longComment && t.back().kind == TokenKind::Comment);
    scripting::tokenizeLine("srodek", st, t);
    CHECK(t.size() == 1 && t[0].kind == TokenKind::Comment);
    scripting::tokenizeLine("]] y = 0x1F", st, t);
    CHECK(st.longLevel == -1 && t.front().kind == TokenKind::Comment && t.back().kind == TokenKind::Number);

    CHECK(!scripting::checkSyntax("local a = 1\nif a then print(a) end"));
    const auto err = scripting::checkSyntax("local a = 1\nif a then\n");
    CHECK(err && err->line == 3 && !err->message.empty());
    const auto err2 = scripting::checkSyntax("local a = 1\nlocal = 2");
    CHECK(err2 && err2->line == 2);
}

// Wszystko, co opisuje dokumentacja edytora (ApiDocs), istnieje w Lua - i odwrotnie dla modulow.
void apiDocs() {
    using scripting::ApiKind;
    std::string code = "local o = scene.create('Part')\nlocal v = vec3(1, 2, 3)\nlocal q = quat.euler(0, 90, 0)\n"
                       "local c = color(1, 0, 0)\nlocal cn = every(1, function() end)\n";
    const std::unordered_set<std::string_view> skipOwners = {"Player", "Contact", "RayHit", "glsl", "Surface", "Vertex", "frame"};
    const std::unordered_set<std::string> mayBeNil = {"self", "script", "player", "Object.parent", "Object.enabled",
                                                      "Object.material", "Object.source", "Object.transparent",
                                                      "Object.doubleSided", "Object.brightness", "Object.range",
                                                      "Object.angle", "Object.lightType"};
    std::unordered_map<std::string, std::string> documented; // owner -> lista nazw w Lua
    for (const scripting::ApiEntry& e : scripting::apiEntries()) {
        CHECK(!e.signature.empty() && !e.summary.empty());
        CHECK(scripting::findApi(scripting::apiId(e)) == &e);
        if (e.kind == ApiKind::Event) continue;
        documented[std::string(e.owner)] += "[\"" + std::string(e.name) + "\"]=true,";
        if (skipOwners.contains(e.owner) || mayBeNil.contains(std::string(e.owner) + "." + std::string(e.name)) ||
            mayBeNil.contains(std::string(e.name)))
            continue;
        static const std::unordered_map<std::string_view, std::string_view> receiver = {
            {"Object", "o"}, {"vec3", "v"}, {"vec3lib", "vec3"}, {"quat", "q"}, {"quatlib", "quat"},
            {"color", "c"},  {"colorlib", "color"}, {"Connection", "cn"}};
        std::string expr;
        if (e.owner.empty()) expr = std::string(e.name);
        else {
            auto it = receiver.find(e.owner);
            expr = std::string(it != receiver.end() ? it->second : e.owner) + "." + std::string(e.name);
        }
        code += "assert(" + expr + " ~= nil, 'brak w Lua: " + expr + "')\n";
    }
    auto set = [&](std::string_view owner) { return "{" + documented[std::string(owner)] + "}"; };
    code += "local function same(t, doc, what) for k in pairs(t) do assert(doc[k], 'brak w dokumentacji: ' .. what .. '.' .. k) end end\n";
    code += "same(scene, " + set("scene") + ", 'scene')\nsame(input, " + set("input") + ", 'input')\n";
    code += "same(log, " + set("log") + ", 'log')\nsame(time, " + set("time") + ", 'time')\n";
    code += "same(vec3, " + set("vec3lib") + ", 'vec3')\nsame(quat, " + set("quatlib") + ", 'quat')\n";
    code += "same(color, " + set("colorlib") + ", 'color')\n";
    // globalne: wszystko poza rzadko uzywana reszta biblioteki standardowej Lua
    code += "local base = {_G=true,_VERSION=true,collectgarbage=true,load=true,rawequal=true,rawget=true,rawlen=true,"
            "rawset=true,xpcall=true,warn=true}\n";
    code += "local g = " + set("") + "\nfor k in pairs(_G) do assert(g[k] or base[k], 'brak w dokumentacji: ' .. k) end\n";

    scene::Scene s;
    scripting::ScriptEngine engine(s);
    const bool ok = engine.run(code, "apiDocs");
    if (!ok) std::printf("    %s\n", engine.lastError().c_str());
    CHECK(ok);
}

bool hasItem(const scripting::Completion& c, std::string_view label) {
    for (const auto& item : c.items)
        if (item.label == label) return true;
    return false;
}

void apiCompletion() {
    using scripting::completeAt;
    auto at = [](std::string_view text) { return completeAt(text, text.size()); };

    auto c = at("scene.fi");
    CHECK(c.replaceFrom == 6 && hasItem(c, "find") && hasItem(c, "findAll") && !hasItem(c, "create"));
    c = at("self:de");
    CHECK(hasItem(c, "destroy") && hasItem(c, "descendants") && !hasItem(c, "position"));
    c = at("self.pos");
    CHECK(hasItem(c, "position") && !hasItem(c, "destroy"));
    c = at("local v = vec3(1, 2, 3)\nv.");
    CHECK(hasItem(c, "normalized") && hasItem(c, "x") && !hasItem(c, "dot"));
    c = at("local p = scene.find(\"a\"):clone()\np:cl");
    CHECK(hasItem(c, "clone"));
    c = at("for _, kid in ipairs(scene.findAll(\"x\")) do\n  kid:isD");
    CHECK(hasItem(c, "isDescendantOf"));
    c = at("self:on(\"to");
    CHECK(c.inString && c.items.size() >= 2 && c.items[0].label == "touch" && c.items[1].label == "touchEnd");
    c = at("scene.on(\"");
    CHECK(c.inString && hasItem(c, "update"));
    c = at("if input.down(\"sp");
    CHECK(hasItem(c, "space"));
    c = at("self:on(\"touch\", function(other, contact)\n  log.info(contact.sp");
    CHECK(hasItem(c, "speed"));
    c = at("lo");
    CHECK(hasItem(c, "local") && hasItem(c, "log"));
    c = at("-- scene.fi");
    CHECK(c.items.empty());
    c = at("wa");
    CHECK(!c.items.empty() && c.items.front().label == "wait");

    const std::string_view code = "local hit = scene.raycast(self.position, vec3.down, 10)\nself:on(\"touch\", fn)";
    auto r = scripting::resolveAt(code, code.find("raycast") + 2);
    CHECK(r && scripting::apiId(*r->entry) == "scene.raycast");
    r = scripting::resolveAt(code, code.find("down") + 1);
    CHECK(r && scripting::apiId(*r->entry) == "vec3.down");
    r = scripting::resolveAt(code, code.find("position") + 1);
    CHECK(r && scripting::apiId(*r->entry) == "Object.position");
    r = scripting::resolveAt(code, code.find("touch") + 1);
    CHECK(r && scripting::apiId(*r->entry) == "Object@touch");
    CHECK(!scripting::resolveAt(code, code.find("hit") + 1));

    const std::string_view call = "scene.raycast(self.position, vec3.down, ";
    auto info = scripting::callAt(call, call.size());
    CHECK(info && scripting::apiId(*info->entry) == "scene.raycast" && info->argument == 2);
    const std::string_view inTable = "scene.create(\"Part\", { position = vec3(1, 2, 3), ";
    info = scripting::callAt(inTable, inTable.size());
    CHECK(info && scripting::apiId(*info->entry) == "scene.create" && info->argument == 1);
    CHECK(scripting::expressionType("", "scene.find('a'):child('b').position.normalized", 0) == "vec3");
}

void asyncLog() {
    // Odbiorniki dostaja wiadomosc synchronicznie, konsola w osobnym watku (log nie blokuje gry).
    std::vector<std::string> received;
    std::thread::id sinkThread;
    const int sink = log::addSink([&](log::Level, double, std::string_view message) {
        received.emplace_back(message);
        sinkThread = std::this_thread::get_id();
    });
    for (int i = 0; i < 5; ++i) log::warn("asyncLog {}", i);
    CHECK(received.size() == 5 && received.front() == "asyncLog 0" && received.back() == "asyncLog 4");
    CHECK(sinkThread == std::this_thread::get_id());
    log::flush(); // po flush wszystko jest juz wypisane (nie moze sie zawiesic)
    log::removeSink(sink);
    log::warn("po usunieciu odbiornika");
    CHECK(received.size() == 5);
    log::flush();
}

// Shadery "surface" materialow: parametry (uniform), generowanie, kompilacja w locie, bledy z numerem linii.
void surfaceShader() {
    using namespace kaput::shader;
    const std::string src = "// komentarz z polskimi znakami: \xc5\xbc\xc3\xb3\xc5\x82\xc4\x87\n"
                            "uniform float Speed = 2.5;   // szybkosc\n"
                            "uniform color Glow = color(1, 0.5, 0);\n"
                            "uniform vec2 Tile = vec2(3);\n"
                            "uniform bool Pulse = true;\n"
                            "void surface(inout Surface s) {\n"
                            "    s.emissive = Glow * noise(s.localPos * Speed) * (Pulse ? 1.0 : 0.0);\n"
                            "    s.albedo *= fbm(vec3(Tile, time));\n"
                            "}\n";
    const SurfaceInfo info = parseSurfaceShader(src);
    CHECK(info.errors.empty() && info.hasSurface && !info.hasVertex);
    CHECK(info.params.size() == 4);
    const ParamInfo* speed = info.find("Speed");
    CHECK(speed && speed->type == ParamType::Float && speed->defaultValue.x == 2.5f && speed->comment == "szybkosc");
    const ParamInfo* glow = info.find("Glow");
    CHECK(glow && glow->type == ParamType::Color && glow->offset == 16 && glow->defaultValue.y == 0.5f);
    const ParamInfo* tile = info.find("Tile");
    CHECK(tile && tile->offset == 32 && tile->defaultValue.y == 3.0f); // std140: vec2 wyrownany do 8
    CHECK(info.find("Pulse") && info.find("Pulse")->offset == 40 && info.uniformSize == 48);

    const CompiledSurface ok = compileSurfaceShader(src);
    if (!ok.errors.empty()) std::printf("    %d: %s\n", ok.errors[0].line, ok.errors[0].message.c_str());
    CHECK(ok.ok() && ok.vertex.size() > 10 && ok.fragment[0] == 0x07230203u); // magic SPIR-V
    // wariant klastrowy (1.8b): piksele bufora widocznosci
    if (!ok.clusterErrors.empty())
        std::printf("    cluster %d: %s\n", ok.clusterErrors[0].line, ok.clusterErrors[0].message.c_str());
    CHECK(ok.clusterErrors.empty() && !ok.clusterFragment.empty() && ok.clusterFragment[0] == 0x07230203u);
    // 1.8d: parametry wariantu klastrowego z bloku instancji (wartosci per Part) albo materialu
    const std::string clusterSrc = generateClusterSurfaceShader(src, info);
    CHECK(clusterSrc.find("KaputParamBlock") != std::string::npos && clusterSrc.find("Speed = kp.Speed;") != std::string::npos);

    std::map<std::string, glm::vec4> values{{"Speed", glm::vec4(7.0f)}};
    const std::vector<std::byte> packed = packParams(info, values);
    float f = 0.0f;
    std::memcpy(&f, packed.data(), 4);
    CHECK(packed.size() == 48 && f == 7.0f);
    std::memcpy(&f, packed.data() + 16, 4);
    CHECK(f == 1.0f); // Glow.r domyslne

    // blad w kodzie uzytkownika -> numer linii z kodu uzytkownika
    const CompiledSurface bad = compileSurfaceShader("uniform float A = 1.0;\nvoid surface(inout Surface s) {\n  s.albedo = nope;\n}\n");
    CHECK(!bad.ok() && !bad.errors.empty() && bad.errors[0].line == 3);
    // zla wartosc domyslna, nieobslugiwany typ, brak surface()
    CHECK(parseSurfaceShader("uniform vec3 C = vec3(1, 2);\n").errors.size() == 1);
    CHECK(parseSurfaceShader("uniform mat4 M;\n").errors.at(0).line == 1);
    CHECK(compileSurfaceShader("uniform float A = 1.0;\n").errors.at(0).line == 1);
    // vertex(): deformacja; kod surface() nie trafia do etapu wierzcholka (discard tylko we fragmentach)
    const CompiledSurface wave = compileSurfaceShader(
        "void vertex(inout Vertex v) { v.position.y += sin(time + v.position.x) * 0.1; }\n"
        "void surface(inout Surface s) { if (s.localPos.x > 0.4) discard; }\n");
    if (!wave.errors.empty()) std::printf("    %d: %s\n", wave.errors[0].line, wave.errors[0].message.c_str());
    CHECK(wave.ok() && wave.info.hasVertex && wave.clusterFragment.empty()); // vertex() - tylko klasycznie
    // domyslny szablon materialu sie kompiluje
    CHECK(compileSurfaceShader(defaultMaterialSource()).ok());
}

// Materialy w scenie: zapis/odczyt, duplikowanie, API Lua (part.material, setParam/param).
void materials() {
    scene::Scene s;
    auto folder = s.createEntity("Materialy");
    auto lava = s.createMaterial("Lawa", "uniform float Speed = 1.0;\nuniform color Glow = color(1, 0, 0);\n"
                                         "uniform vec2 Tile = vec2(2);\nvoid surface(inout Surface s) { s.emissive = Glow; }\n",
                                 folder);
    lava.get<scene::MaterialComponent>().params["Speed"] = glm::vec4(3.0f, 0, 0, 0);
    lava.get<scene::MaterialComponent>().transparent = true;
    auto part = s.createPart("Kostka", geometry::PrimitiveShape::Block);
    part.get<scene::PartComponent>().material = lava.id();
    CHECK(lava.objectClass() == scene::ObjectClass::Material);

    // zapis -> odczyt
    const std::string json = scene::SceneSerializer::toJson(s);
    scene::Scene loaded;
    CHECK(scene::SceneSerializer::fromJson(loaded, json));
    auto lava2 = loaded.findById(lava.id());
    CHECK(lava2 && lava2.has<scene::MaterialComponent>());
    CHECK(lava2.get<scene::MaterialComponent>().params.at("Speed").x == 3.0f);
    CHECK(lava2.get<scene::MaterialComponent>().transparent);
    CHECK(loaded.findById(part.id()).get<scene::PartComponent>().material == lava.id());
    CHECK(scene::SceneSerializer::toJson(loaded) == json);

    // duplikat Partu wskazuje ten sam material, duplikat materialu kopiuje kod
    auto partCopy = s.duplicate(part);
    CHECK(partCopy.get<scene::PartComponent>().material == lava.id());
    auto lavaCopy = s.duplicate(lava);
    CHECK(lavaCopy.has<scene::MaterialComponent>() && lavaCopy.get<scene::MaterialComponent>().source ==
                                                         lava.get<scene::MaterialComponent>().source);

    scripting::ScriptEngine engine(s);
    const bool ok = engine.run(R"lua(
        local lawa = scene.find("Materialy/Lawa")
        assert(lawa:isA("Material") and lawa.class == "Material")
        local p = scene.find("Kostka")
        assert(p.material == lawa)
        assert(lawa:param("Speed") == 3)
        lawa:setParam("Speed", 5)
        lawa:setParam("Glow", color(0, 1, 0))
        lawa:setParam("Tile", {4, 8})
        assert(lawa:param("Glow") == color(0, 1, 0))
        assert(lawa:param("Tile")[2] == 8)
        assert(not pcall(function() lawa:setParam("Brak", 1) end))
        assert(not pcall(function() p.material = scene.find("Materialy") end)) -- Folder to nie material
        lawa.doubleSided = true
        p.material = nil
        local nowy = scene.create("Material", { name = "Nowy" })
        assert(nowy:isA("Material") and nowy.source:find("surface"))
        p.material = nowy
        local kopia = lawa:clone({ name = "Kopia" })
        assert(kopia:isA("Material") and kopia:param("Speed") == 5 and kopia.parent == lawa.parent)
    )lua", "materials");
    if (!ok) std::printf("    %s\n", engine.lastError().c_str());
    CHECK(ok);
    const auto& mc = lava.get<scene::MaterialComponent>();
    CHECK(mc.params.at("Speed").x == 5.0f && mc.params.at("Glow").y == 1.0f && mc.params.at("Tile").y == 8.0f);
    CHECK(mc.doubleSided);
    const scene::Entity nowy = s.findById(part.get<scene::PartComponent>().material);
    CHECK(nowy && nowy.name() == "Nowy");
}

// Edytor kodu w trybie GLSL: leksyka, podpowiedzi (Surface, parametry), Ctrl+klik, sygnatury.
void shaderCompletion() {
    using namespace kaput::scripting;
    LexState st;
    std::vector<Token> tokens;
    tokenizeGlslLine("vec3 c = mix(a, b, 0.5); // x", st, tokens);
    CHECK(tokens.front().kind == TokenKind::Keyword && tokens.back().kind == TokenKind::Comment);
    tokenizeGlslLine("float a; /* start", st, tokens);
    CHECK(st.longComment);
    tokenizeGlslLine("koniec */ int b;", st, tokens);
    CHECK(!st.longComment && tokens.front().kind == TokenKind::Comment && tokens.back().kind == TokenKind::Punct);

    const std::string code = "uniform float Speed = 1.0;\nvoid surface(inout Surface s) {\n    s.al";
    auto c = completeShaderAt(code, code.size());
    CHECK(hasItem(c, "albedo") && hasItem(c, "alpha") && !hasItem(c, "position2"));
    const std::string code2 = "uniform float Speed = 1.0;\nvoid surface(inout Surface s) {\n    float x = Spe";
    c = completeShaderAt(code2, code2.size());
    CHECK(hasItem(c, "Speed"));
    const std::string code3 = "void surface(inout Surface s) {\n    s.emissive = vec3(no";
    c = completeShaderAt(code3, code3.size());
    CHECK(hasItem(c, "noise") && hasItem(c, "normalize"));
    const std::string code4 = "void vertex(inout Vertex v) {\n    v.";
    c = completeShaderAt(code4, code4.size());
    CHECK(hasItem(c, "position") && hasItem(c, "normal") && !hasItem(c, "albedo"));
    CHECK(completeShaderAt("// s.al", 7).items.empty()); // komentarz

    const std::string code5 = "void surface(inout Surface s) { s.albedo = mix(s.albedo, vec3(1.0), ";
    auto span = resolveShaderAt(code5, code5.find("albedo") + 2);
    CHECK(span && apiId(*span->entry) == "Surface.albedo" && findApi("Surface.albedo"));
    span = resolveShaderAt(code5, code5.find("mix") + 1);
    CHECK(span && apiId(*span->entry) == "glsl.mix");
    const auto call = callShaderAt(code5, code5.size());
    CHECK(call && call->entry->name == "mix" && call->argument == 2);
    // podpowiedzi Lua nie widza wpisow shaderow
    CHECK(!hasItem(completeAt("smoothst", 8), "smoothstep"));
}

// Shadery, ciag dalszy: tekstury, fragment(), straznik petli, parametry per Part, biblioteka .kmat, obrazy, UV.
void shaderFeatures() {
    using namespace kaput::shader;

    // Straznik petli: warunki for/while dostaja licznik, reszta kodu (i numery linii) bez zmian.
    const std::string loops = "for (int i = 0; i < n; ++i) x += f(i);\n"
                              "while (true) { // while (komentarz)\n"
                              "}\n"
                              "for (;;) {}\n"
                              "do { y++; } while (y < 3);\n"
                              "float forest = 1.0; /* for (a;b;c) */\n";
    const std::string guarded = guardLoops(loops);
    CHECK(guarded.find("for (int i = 0;( i < n) && kaputLoop(); ++i)") != std::string::npos);
    CHECK(guarded.find("while ((true) && kaputLoop())") != std::string::npos);
    CHECK(guarded.find("for (; kaputLoop();)") != std::string::npos);
    CHECK(guarded.find("while ((y < 3) && kaputLoop());") != std::string::npos);
    CHECK(guarded.find("// while (komentarz)") != std::string::npos);
    CHECK(guarded.find("/* for (a;b;c) */") != std::string::npos);
    CHECK(guarded.find("float forest") != std::string::npos);
    CHECK(std::count(guarded.begin(), guarded.end(), '\n') == std::count(loops.begin(), loops.end(), '\n'));

    // Petla bez konca w shaderze kompiluje sie (licznik ja przerwie na GPU).
    const CompiledSurface endless =
        compileSurfaceShader("void surface(inout Surface s) {\n    float x = 0.0;\n    while (true) { x += 1.0; }\n"
                             "    s.albedo = vec3(x);\n}\n");
    CHECK(endless.ok());

    // Tekstury: sampler2D z domyslna sciezka, binding 1.., poza blokiem UBO.
    const std::string texSrc = "uniform sampler2D Albedo = \"assets/textures/cegla.png\"; // cegla\n"
                               "uniform float Scale = 2.0;\n"
                               "uniform sampler2D Mask;\n"
                               "void surface(inout Surface s) {\n"
                               "    s.albedo = texture(Albedo, s.tiledUv / Scale).rgb * texture(Mask, s.uv).r;\n"
                               "    s.albedo += triplanar(Mask, s.worldPos, s.normal).rgb * 0.1;\n"
                               "}\n";
    const SurfaceInfo texInfo = parseSurfaceShader(texSrc);
    CHECK(texInfo.errors.empty() && texInfo.textureCount == 2);
    CHECK(texInfo.find("Albedo")->type == ParamType::Texture && texInfo.find("Albedo")->binding == 1);
    CHECK(texInfo.find("Albedo")->defaultTexture == "assets/textures/cegla.png");
    CHECK(texInfo.find("Mask")->binding == 2 && texInfo.find("Mask")->defaultTexture.empty());
    CHECK(texInfo.find("Scale")->offset == 0 && texInfo.uniformSize == 16);
    const CompiledSurface texCompiled = compileSurfaceShader(texSrc);
    if (!texCompiled.ok())
        for (const auto& e : texCompiled.errors) std::printf("    %d: %s\n", e.line, e.message.c_str());
    CHECK(texCompiled.ok());
    CHECK(!parseSurfaceShader("uniform sampler2D A = cegla.png;\n").errors.empty()); // bez cudzyslowu
    std::string many;
    for (int i = 0; i <= kMaxTextures; ++i) many += "uniform sampler2D T" + std::to_string(i) + ";\n";
    CHECK(parseSurfaceShader(many).errors.size() == 1); // jedna za duzo

    // fragment(): pelny kolor, surface() nie jest wtedy wymagane; vertex() moze uzywac UV.
    const std::string fragSrc = "uniform color Tint = color(0, 1, 1);\n"
                                "void vertex(inout Vertex v) { v.position += v.normal * 0.01 * v.uv.x; }\n"
                                "vec4 fragment(Surface s) {\n"
                                "    for (int i = 0; i < 4; ++i) s.albedo *= 0.9;\n"
                                "    return vec4(Tint * s.albedo, 0.5);\n"
                                "}\n";
    const SurfaceInfo fragInfo = parseSurfaceShader(fragSrc);
    CHECK(fragInfo.hasFragment && !fragInfo.hasSurface && fragInfo.hasVertex);
    const CompiledSurface fragCompiled = compileSurfaceShader(fragSrc);
    if (!fragCompiled.ok())
        for (const auto& e : fragCompiled.errors) std::printf("    %d: %s\n", e.line, e.message.c_str());
    CHECK(fragCompiled.ok());
    CHECK(!compileSurfaceShader("uniform float A = 1.0;\n").ok()); // ani surface, ani fragment

    // Parametry per Part maja pierwszenstwo przed wartosciami materialu.
    const SurfaceInfo pInfo = parseSurfaceShader("uniform float A = 1.0;\nuniform float B = 2.0;\nvoid surface(inout Surface s) {}\n");
    const std::map<std::string, glm::vec4> matValues{{"A", glm::vec4(5.0f)}};
    const std::map<std::string, glm::vec4> partValues{{"B", glm::vec4(7.0f)}};
    const auto packed = packParams(pInfo, matValues, &partValues);
    float a = 0.0f, b = 0.0f;
    std::memcpy(&a, packed.data(), 4);
    std::memcpy(&b, packed.data() + 4, 4);
    CHECK(a == 5.0f && b == 7.0f);

    // Wbudowana biblioteka materialow kompiluje sie bez bledow.
    int libraryCount = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(KAPUT_SOURCE_DIR "/assets/materials", ec), end; !ec && it != end;
         it.increment(ec)) {
        std::ifstream in(it->path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string name;
        scene::MaterialComponent material;
        CHECK(scene::SceneSerializer::materialFromKmat(text, name, material));
        const CompiledSurface compiled = compileSurfaceShader(material.source);
        if (!compiled.ok())
            for (const auto& e : compiled.errors) std::printf("    %s:%d: %s\n", name.c_str(), e.line, e.message.c_str());
        CHECK(compiled.ok());
        // wariant klastrowy (1.8b) - kazdy material bez vertex()
        for (const auto& e : compiled.clusterErrors)
            std::printf("    %s (klastry):%d: %s\n", name.c_str(), e.line, e.message.c_str());
        CHECK(compiled.clusterErrors.empty() && compiled.clusterFragment.empty() == compiled.info.hasVertex);
        // tekstury z kodu istnieja w repozytorium
        for (const ParamInfo& p : compiled.info.params)
            if (p.type == ParamType::Texture && !p.defaultTexture.empty())
                CHECK(std::filesystem::exists(std::string(KAPUT_SOURCE_DIR "/") + p.defaultTexture));
        ++libraryCount;
    }
    CHECK(libraryCount >= 5);
}

// Zapis materialow: tekstury, wartosci per Part, plik .kmat; Lua part:setParam; obrazy; UV prymitywow.
void materialData() {
    scene::Scene s;
    auto folder = s.createEntity("Materialy");
    auto brick = s.createMaterial("Cegla",
                                  "uniform sampler2D Tex = \"a.png\";\nuniform float Scale = 2.0;\n"
                                  "uniform color Tint = color(1);\nvoid surface(inout Surface s) {}\n",
                                  folder);
    brick.get<scene::MaterialComponent>().textures["Tex"] = "b.png";
    auto wall = s.createPart("Sciana", geometry::PrimitiveShape::Block);
    wall.get<scene::PartComponent>().material = brick.id();
    wall.get<scene::PartComponent>().materialParams["Scale"] = glm::vec4(4.0f, 0, 0, 0);

    const std::string json = scene::SceneSerializer::toJson(s);
    scene::Scene loaded;
    CHECK(scene::SceneSerializer::fromJson(loaded, json));
    CHECK(loaded.findById(brick.id()).get<scene::MaterialComponent>().textures.at("Tex") == "b.png");
    CHECK(loaded.findById(wall.id()).get<scene::PartComponent>().materialParams.at("Scale").x == 4.0f);
    CHECK(scene::SceneSerializer::toJson(loaded) == json);

    // .kmat: nazwa + kod + wartosci + tekstury
    const std::string kmat = scene::SceneSerializer::materialToKmat("Cegla", brick.get<scene::MaterialComponent>());
    std::string name;
    scene::MaterialComponent back;
    CHECK(scene::SceneSerializer::materialFromKmat(kmat, name, back) && name == "Cegla");
    CHECK(back.source == brick.get<scene::MaterialComponent>().source && back.textures.at("Tex") == "b.png");
    CHECK(!scene::SceneSerializer::materialFromKmat("{\"x\": 1}", name, back));
    CHECK(!scene::SceneSerializer::materialFromKmat("nie json", name, back));

    scripting::ScriptEngine engine(s);
    const bool ok = engine.run(R"lua(
        local sciana = scene.find("Sciana")
        local cegla = scene.find("Materialy/Cegla")
        assert(sciana:param("Scale") == 4)           -- wartosc tylko dla tego Partu
        assert(cegla:param("Scale") == 2)            -- material: domyslna z kodu
        sciana:setParam("Tint", color(1, 0, 0))
        assert(sciana:param("Tint") == color(1, 0, 0) and cegla:param("Tint") == color(1, 1, 1))
        sciana:setParam("Scale", nil)                -- nil = jak w materiale
        cegla:setParam("Scale", 3)
        assert(sciana:param("Scale") == 3)
        assert(cegla:param("Tex") == "b.png")
        cegla:setParam("Tex", "c.png")
        assert(not pcall(function() sciana:setParam("Tex", "d.png") end)) -- tekstury tylko na materiale
        cegla:setParam("Tex", nil)
        assert(cegla:param("Tex") == "a.png")
        local goly = scene.create("Part", { name = "Goly" })
        assert(not pcall(function() goly:setParam("Scale", 1) end)) -- Part bez materialu
    )lua", "materialData");
    if (!ok) std::printf("    %s\n", engine.lastError().c_str());
    CHECK(ok);
    CHECK(wall.get<scene::PartComponent>().materialParams.count("Scale") == 0);
    CHECK(wall.get<scene::PartComponent>().materialParams.at("Tint").y == 0.0f);

    // Obraz TGA 2x2 (bez kompresji, BGR, wiersze od dolu): wynik RGBA, wiersz 0 = dol obrazu.
    std::vector<std::uint8_t> tga(18, 0);
    tga[2] = 2;   // truecolor
    tga[12] = 2;  // szerokosc
    tga[14] = 2;  // wysokosc
    tga[16] = 24; // bitow na piksel
    const std::uint8_t pixels[] = {0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255}; // dol: czerwony, zielony; gora: niebieski, bialy
    tga.insert(tga.end(), std::begin(pixels), std::end(pixels));
    const auto image = decodeImage(tga);
    CHECK(image && image->width == 2 && image->height == 2 && image->rgba.size() == 16);
    if (image) {
        CHECK(image->rgba[0] == 255 && image->rgba[1] == 0 && image->rgba[3] == 255); // (0,0) czerwony
        CHECK(image->rgba[8] == 0 && image->rgba[10] == 255);                         // (0,1) niebieski
    }
    CHECK(!decodeImage(std::vector<std::uint8_t>{1, 2, 3}));
    CHECK(isImageFile("a/B.PNG") && isImageFile("x.jpeg") && !isImageFile("x.kmat"));

    // UV prymitywow w zakresie 0..1
    for (int i = 0; i < static_cast<int>(geometry::PrimitiveShape::Count); ++i) {
        const auto mesh = geometry::makePrimitive(static_cast<geometry::PrimitiveShape>(i));
        glm::vec2 lo(1.0f), hi(0.0f);
        for (const auto& v : mesh.vertices) {
            lo = glm::min(lo, v.uv);
            hi = glm::max(hi, v.uv);
        }
        CHECK(lo.x >= -1e-4f && lo.y >= -1e-4f && hi.x <= 1.0001f && hi.y <= 1.0001f && hi.x > 0.9f && hi.y > 0.9f);
    }
}

// Grafika: kaskady cieni (stabilne, obejmuja bryle kamery), ustawienia Lighting/Terrain, PBR w shaderach.
// 1.12: uklad stron wirtualnej mapy cieni - tozsamosc stron w swiecie, okna, wybor poziomu.
void shadowClipmap() {
    const glm::vec3 sun = glm::normalize(glm::vec3(0.4f, 0.6f, 0.3f));
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> unit(-1.0, 1.0);
    // Strona i miejsce w niej dla punktu swiata: te same mimo ruchu kamery i floating origin.
    struct Texel {
        glm::ivec2 page;
        glm::dvec2 inside;
        float depth;
    };
    const auto locate = [](const ShadowClipmap& m, std::uint32_t k, const glm::dvec3& world, const glm::dvec3& origin) {
        const glm::vec3 p(world - origin);
        const ShadowClipLevel& l = m.levels()[k];
        const glm::dvec2 t(glm::dot(glm::vec3(l.x), p) + l.x.w, glm::dot(glm::vec3(l.y), p) + l.y.w);
        const glm::dvec2 page = glm::floor(t / double(vsm::kPageContent));
        return Texel{glm::ivec2(page) + l.origin, t - page * double(vsm::kPageContent),
                     glm::dot(glm::vec3(m.depthRow()), p) + m.depthRow().w};
    };
    const glm::dvec3 camA(51234.5, 80.0, -78123.25), originA(51200.0, 0.0, -78080.0);
    const glm::dvec3 camB = camA + glm::dvec3(9.0, 1.5, -6.0), originB(51712.0, 0.0, -78592.0);
    ShadowClipmap a, b;
    CHECK(a.update(sun, camA, originA)); // pierwsza klatka: wszystko niewazne
    CHECK(!a.update(sun, camA + glm::dvec3(100.0, 0.0, 0.0), originB)); // ruch kamery i origin - strony zostaja
    CHECK(!a.update(sun, camA, originA));
    CHECK(b.update(sun, camB, originB));
    for (int i = 0; i < 4000; ++i) {
        const auto k = static_cast<std::uint32_t>(i) % vsm::kLevels;
        const double reach = 1300.0 * shadowClipTexel(k); // najdalszy odbiorca poziomu (1 / kat piksela)
        const glm::dvec3 world = camA + glm::normalize(glm::dvec3(unit(rng), unit(rng), unit(rng)) + 1e-6) * reach * std::abs(unit(rng));
        const Texel ta = locate(a, k, world, originA), tb = locate(b, k, world, originB);
        const glm::dvec2 d = glm::dvec2(ta.page - tb.page) * double(vsm::kPageContent) + ta.inside - tb.inside;
        CHECK(std::abs(d.x) < 0.1 && std::abs(d.y) < 0.1);
        CHECK(std::abs(ta.depth - tb.depth) < 3e-7f); // ~5 mm
        const glm::ivec2 window = ta.page - a.levels()[k].origin;
        CHECK(window.x >= 0 && window.y >= 0 && window.x < int(vsm::kWindow) && window.y < int(vsm::kWindow));
        // Kula wokol punktu obejmuje jego strone; blizej slonca = wieksza glebia.
        const glm::ivec4 rect = a.pageRect(k, glm::vec3(world - originA), 0.01f);
        CHECK(rect.x <= window.x && window.x <= rect.z && rect.y <= window.y && window.y <= rect.w);
        CHECK(locate(a, k, world + a.sun() * 2.0, originA).depth > ta.depth);
    }
    // Najdalszy odbiorca (1.12b) miesci sie w zakresie glebi i oknie najgrubszego poziomu przy kazdej wysokosci slonca, takze
    // gdy srodek zakresu jest jeszcze stary (histereza przesuniecia).
    for (int i = 0; i < 2000; ++i) {
        const double height = glm::radians(double(i % 91));
        const glm::vec3 low(std::cos(height), std::sin(height), 0.0);
        ShadowClipmap far;
        far.update(low, camA, originA);
        const glm::dvec3 moved = camA + far.sun() * (unit(rng) * 1.49 * vsm::kDepthSnap);
        far.update(low, moved, originA);
        const glm::dvec3 world = moved + glm::normalize(glm::dvec3(unit(rng), 0.1 * unit(rng), unit(rng)) + 1e-6) * vsm::kMaxDistance;
        const Texel t = locate(far, vsm::kLevels - 1, world, originA);
        CHECK(t.depth > 0.0f && t.depth < 1.0f);
        const glm::ivec2 window = t.page - far.levels()[vsm::kLevels - 1].origin;
        CHECK(window.x >= 0 && window.y >= 0 && window.x < int(vsm::kWindow) && window.y < int(vsm::kWindow));
    }
    CHECK(!a.update(glm::normalize(sun + glm::vec3(1e-5f, 0.0f, 0.0f)), camA, originA)); // drgniecie slonca
    CHECK(a.update(glm::normalize(sun + glm::vec3(0.01f, 0.0f, 0.0f)), camA, originA));
    CHECK(a.update(glm::vec3(0.0f, 1.0f, 0.0f), camA, originA)); // slonce w zenicie
    CHECK(std::abs(glm::length(glm::vec3(a.levels()[0].x)) - 128.0f) < 1e-2f);
    a.invalidate();
    CHECK(a.update(glm::vec3(0.0f, 1.0f, 0.0f), camA, originA));
    // Poziom: teksel nie wiekszy niz piksel, ale najwyzej 2 x drobniejszy (poza koncami zakresu).
    const float pixel = 2.0f / (1.428f * 900.0f);
    for (float d = 6.0f; d < 2500.0f; d *= 1.07f) {
        const std::uint32_t k = shadowClipLevel(d, pixel, 1.0f);
        CHECK(shadowClipTexel(k) <= d * pixel * 1.0001 && shadowClipTexel(k) * 2.0 > d * pixel * 0.9999);
    }
    CHECK(shadowClipLevel(0.0f, pixel, 1.0f) == 0 && shadowClipLevel(1e6f, pixel, 1.0f) == vsm::kLevels - 1);
    // Tablica toroidalna: 64 x 64 kolejnych stron (takze ujemnych) - kazda w innym miejscu.
    std::set<std::uint32_t> slots;
    for (int y = -70; y < -70 + int(vsm::kWindow); ++y)
        for (int x = -3; x < -3 + int(vsm::kWindow); ++x) slots.insert(shadowPageSlot(3, {x, y}));
    CHECK(slots.size() == vsm::kWindow * vsm::kWindow && *slots.rbegin() < vsm::kSlots);
}

void graphics() {
    ShadowCascadeDesc desc;
    desc.view = glm::lookAt(glm::vec3(3.0f, 2.0f, 5.0f), glm::vec3(10.0f, 0.0f, -20.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    desc.fovYRadians = glm::radians(70.0f);
    desc.aspect = 16.0f / 9.0f;
    desc.nearPlane = 0.5f;
    desc.distance = 300.0f;
    desc.sunDirection = glm::normalize(glm::vec3(0.4f, 0.8f, 0.3f));
    desc.mapSize = 2048;
    const ShadowCascades c = computeShadowCascades(desc);
    CHECK(c.splits[0] > desc.nearPlane && c.splits[0] < c.splits[1] && c.splits[1] < c.splits[2] &&
          c.splits[2] < c.splits[3]);
    CHECK(std::abs(c.splits[3] - desc.distance) < 0.01f);

    // Punkty bryly kamery z zakresu kaskady trafiaja w mape cieni (xy w [-1,1], glebia w [0,1]).
    const glm::mat4 invView = glm::inverse(desc.view);
    const float tanY = std::tan(desc.fovYRadians * 0.5f), tanX = tanY * desc.aspect;
    float previous = desc.nearPlane;
    for (int i = 0; i < ShadowCascades::kCount; ++i) {
        CHECK(c.texel[i] > 0.0f && (i == 0 || c.texel[i] > c.texel[i - 1]));
        for (float d : {previous, c.splits[i]})
            for (float sx : {-1.0f, 1.0f})
                for (float sy : {-1.0f, 1.0f}) {
                    const glm::vec3 p(invView * glm::vec4(sx * d * tanX, sy * d * tanY, -d, 1.0f));
                    const glm::vec4 q = c.viewProj[i] * glm::vec4(p, 1.0f);
                    CHECK(std::abs(q.x) <= 1.001f && std::abs(q.y) <= 1.001f && q.z >= -0.001f && q.z <= 1.001f);
                    CHECK(c.casterFrustum[i].intersectsAabb(p - glm::vec3(0.01f), p + glm::vec3(0.01f)));
                }
        previous = c.splits[i];
    }
    // Reverse-Z: punkt blizej slonca ma wieksza glebie.
    {
        const glm::vec3 center(invView * glm::vec4(0.0f, 0.0f, -c.splits[0] * 0.5f, 1.0f));
        const float d0 = (c.viewProj[0] * glm::vec4(center, 1.0f)).z;
        const float d1 = (c.viewProj[0] * glm::vec4(center + desc.sunDirection * 2.0f, 1.0f)).z;
        CHECK(d1 > d0);
    }
    // Stabilnosc: przesuniecie kamery o ulamek teksela zmienia macierz tylko o cale teksele (brak migotania).
    {
        ShadowCascadeDesc moved = desc;
        moved.view = glm::translate(desc.view, glm::vec3(-0.013f, 0.0f, 0.007f));
        const ShadowCascades m = computeShadowCascades(moved);
        const glm::vec4 a = c.viewProj[0] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        const glm::vec4 b = m.viewProj[0] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        const float texels = (b.x - a.x) * desc.mapSize * 0.5f;
        CHECK(std::abs(texels - std::round(texels)) < 0.01f);
        // obrot kamery nie zmienia rozmiaru kaskad
        ShadowCascadeDesc turned = desc;
        turned.view = glm::rotate(desc.view, 0.7f, glm::vec3(0.0f, 1.0f, 0.0f));
        const ShadowCascades t = computeShadowCascades(turned);
        for (int i = 0; i < ShadowCascades::kCount; ++i) CHECK(std::abs(t.texel[i] - c.texel[i]) < 1e-6f);
    }

    // Odrzucanie rzucajacych cien (shadowReceiverMask): punkt odbiorcy w kadrze -> kazda kula na drodze do slonca
    // (drzewa: do kFoliageShadowReach m w pionie) ma bit kaskady, ktora ten piksel probkuje. Poza tym regula cos odrzuca.
    {
        const glm::mat4 proj = glm::perspective(desc.fovYRadians, desc.aspect, 0.1f, 5000.0f);
        const glm::mat4 viewProj = proj * desc.view;
        const glm::vec3 eye(invView[3]);
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        int missed = 0, tested = 0;
        for (int i = 0; i < 20000; ++i) {
            const float depth = 0.6f + unit(rng) * 280.0f;
            const glm::vec3 p(invView * glm::vec4((unit(rng) * 2.0f - 1.0f) * depth * tanX, (unit(rng) * 2.0f - 1.0f) * depth * tanY,
                                                  -depth, 1.0f));
            const float d = glm::length(p - eye);
            if (d >= desc.distance) continue;
            int cascade = 3;
            for (int k = 0; k < 4; ++k)
                if (d < c.splits[k]) { cascade = k; break; }
            const bool foliage = (i & 1) != 0;
            const float height = unit(rng) * 200.0f;
            const float radius = 0.05f + unit(rng) * 6.0f;
            const glm::vec3 jitter = glm::normalize(glm::vec3(unit(rng), unit(rng), unit(rng)) - 0.5f + 1e-4f) * radius * 0.95f;
            const glm::vec3 caster = p + desc.sunDirection * (height / desc.sunDirection.y) + jitter;
            ++tested;
            const std::uint32_t mask = shadowReceiverMask(c, viewProj, eye, desc.sunDirection, caster, radius, foliage);
            // Drzewa powyzej 40 m nad odbiorca moga stracic dalsza kaskade, ale kadr i odleglosc ich nie odrzucaja.
            if (foliage && height > kFoliageShadowReach ? mask == 0 && glm::length(caster - eye) < desc.distance * 0.5f
                                                        : !(mask & (1u << cascade)))
                ++missed;
        }
        CHECK(tested > 10000 && missed == 0);
        const glm::vec3 behind = eye + glm::vec3(invView[2]) * 60.0f; // za kamera, cien w bok
        CHECK(shadowReceiverMask(c, viewProj, eye, desc.sunDirection, behind, 3.0f, true) == 0);
    }

    // Ustawienia sceny: cienie i woda.
    scene::Scene s;
    s.settings().lighting.shadows = false;
    s.settings().lighting.shadowDistance = 123.0f;
    s.settings().terrain.water = false;
    s.settings().terrain.waterColor = {0.1f, 0.2f, 0.3f};
    s.settings().terrain.waterOpacity = 0.5f;
    s.settings().terrain.waterWaves = 0.8f;
    s.settings().terrain.grass = false;
    s.settings().terrain.grassHeight = 0.9f;
    s.settings().terrain.wind = 0.7f;
    s.settings().terrain.trees = false;
    s.settings().terrain.forestDensity = 1.6f;
    scene::Scene loaded;
    CHECK(scene::SceneSerializer::fromJson(loaded, scene::SceneSerializer::toJson(s)));
    CHECK(!loaded.settings().lighting.shadows && loaded.settings().lighting.shadowDistance == 123.0f);
    CHECK(!loaded.settings().terrain.water && loaded.settings().terrain.waterOpacity == 0.5f);
    CHECK(loaded.settings().terrain.waterWaves == 0.8f);
    CHECK(!loaded.settings().terrain.grass && loaded.settings().terrain.grassHeight == 0.9f &&
          loaded.settings().terrain.wind == 0.7f);
    CHECK(loaded.settings().terrain.waterColor == glm::vec3(0.1f, 0.2f, 0.3f));
    CHECK(!loaded.settings().terrain.trees && loaded.settings().terrain.forestDensity == 1.6f);
    scene::Scene defaults; // stary plik bez nowych pol = wartosci domyslne
    CHECK(scene::SceneSerializer::fromJson(defaults, R"({"format":"kaputengin.scene","version":1,"lighting":{},"terrain":{}})"));
    CHECK(defaults.settings().lighting.shadows && defaults.settings().terrain.water && defaults.settings().terrain.grass &&
          defaults.settings().terrain.trees && defaults.settings().terrain.forestDensity == 1.0f);

    // PBR i funkcje oswietlenia w shaderach uzytkownika.
    const shader::CompiledSurface pbr = shader::compileSurfaceShader(
        "void surface(inout Surface s) {\n"
        "    s.metallic = 1.0;\n"
        "    s.roughness = 0.25 + 0.1 * shadowFactor(s.position, s.normal);\n"
        "    s.emissive = skyColor(reflect(-s.viewDir, s.normal)) * 0.01 * sunColor();\n"
        "}\n"
        "vec4 helper(Surface s) { return vec4(toGamma(toLinear(shade(s.albedo, s.normal, s.position, 0.5, 0.0))), 1.0); }\n");
    if (!pbr.ok())
        for (const auto& e : pbr.errors) std::printf("    %d: %s\n", e.line, e.message.c_str());
    CHECK(pbr.ok());
    const shader::CompiledSurface legacy =
        shader::compileSurfaceShader("vec4 fragment(Surface s) {\n"
                                     "    return vec4(applyFog(applyLighting(s.albedo, s.normal), s.position), 1.0);\n}\n");
    CHECK(legacy.ok());
}

void lights() {
    // Klastry: kazdy punkt w zasiegu swiatla trafia do klastra, ktory zna to swiatlo.
    const glm::vec3 eye(0.0f, 2.0f, 0.0f);
    const glm::vec3 fwd = glm::normalize(glm::vec3(0.2f, -0.1f, -1.0f));
    const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(70.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    const glm::mat4 viewProj = proj * glm::lookAt(eye, eye + fwd, glm::vec3(0.0f, 1.0f, 0.0f));
    std::vector<glm::vec4> spheres;
    for (int i = 0; i < 200; ++i) {
        const float a = static_cast<float>(i) * 0.37f;
        spheres.emplace_back(std::sin(a) * (5.0f + i), 1.0f + std::fmod(a, 3.0f), -3.0f - static_cast<float>(i) * 1.5f,
                             2.0f + std::fmod(a * 7.0f, 10.0f));
    }
    spheres.emplace_back(eye.x, eye.y, eye.z, 5.0f);            // kamera w srodku swiatla
    spheres.emplace_back(0.0f, 0.0f, 50.0f, 5.0f);              // za kamera - pominiete
    LightClusterDesc desc;
    desc.viewProj = viewProj;
    desc.cameraPos = eye;
    desc.forward = fwd;
    desc.nearPlane = 0.1f;
    desc.farPlane = 1000.0f;
    LightClusterGrid grid;
    buildLightClusters(desc, spheres, grid);
    CHECK(grid.cells.size() == 16u * 9u * 24u && grid.dropped == 0 && !grid.indices.empty());
    int tested = 0, missing = 0;
    for (std::size_t i = 0; i < spheres.size(); ++i) {
        const glm::vec3 c(spheres[i]);
        for (int k = 0; k < 40; ++k) {
            const glm::vec3 dir = glm::normalize(glm::vec3(std::sin(k * 1.7f), std::cos(k * 2.3f), std::sin(k * 0.9f + 1.0f)));
            const glm::vec3 p = c + dir * spheres[i].w * (0.1f + 0.85f * static_cast<float>(k % 10) / 10.0f);
            std::uint32_t cell = 0;
            if (!grid.cellOf(viewProj, eye, fwd, p, cell) || glm::dot(p - eye, fwd) < desc.nearPlane) continue;
            ++tested;
            const glm::uvec2 range = grid.cells[cell];
            bool found = false;
            for (std::uint32_t j = 0; j < range.y; ++j) found |= grid.indices[range.x + j] == i;
            if (!found) ++missing;
        }
    }
    CHECK(tested > 1000 && missing == 0);
    bool behindUsed = false;
    for (std::uint32_t idx : grid.indices) behindUsed |= idx == spheres.size() - 1;
    CHECK(!behindUsed);
    desc.maxIndices = 10; // limit: nadmiar liczony, bez wychodzenia poza bufor
    buildLightClusters(desc, spheres, grid);
    CHECK(grid.indices.size() == 10 && grid.dropped > 0);

    // Swiatla w scenie: zapis/odczyt, kopia, ustawienia efektow.
    scene::Scene s;
    scene::Entity lamp = s.createLight("Lampa", scene::LightType::Spot);
    lamp.get<scene::LightComponent>().brightness = 12.0f;
    lamp.get<scene::LightComponent>().angle = 30.0f;
    CHECK(lamp.objectClass() == scene::ObjectClass::Light);
    CHECK(glm::dot(glm::dvec3(-s.worldMatrix(lamp)[2]), glm::dvec3(0.0, -1.0, 0.0)) > 0.999); // reflektor w dol
    CHECK(s.duplicate(lamp).get<scene::LightComponent>().angle == 30.0f);
    s.settings().post.autoExposure = false;
    s.settings().post.exposure = 1.5f;
    s.settings().post.bloom = 2.0f;
    const std::string json = scene::SceneSerializer::toJson(s);
    scene::Scene loaded;
    CHECK(scene::SceneSerializer::fromJson(loaded, json));
    CHECK(scene::SceneSerializer::toJson(loaded) == json);
    const scene::Entity l2 = loaded.findById(lamp.id());
    CHECK(l2 && l2.has<scene::LightComponent>() && l2.get<scene::LightComponent>().type == scene::LightType::Spot &&
          l2.get<scene::LightComponent>().brightness == 12.0f);
    CHECK(!loaded.settings().post.autoExposure && loaded.settings().post.exposure == 1.5f && loaded.settings().post.bloom == 2.0f);

    // Lua: tworzenie i pola swiatel.
    scene::Scene ls;
    scripting::ScriptEngine engine(ls);
    CHECK(engine.run(R"lua(
        local l = scene.create("Light", { lightType = "spot", brightness = 3, range = 9, angle = 40, color = color(1, 0, 0) })
        assert(l:isA("Light") and l.class == "Light" and l.lightType == "spot")
        assert(l.brightness == 3 and l.range == 9 and math.abs(l.angle - 40) < 1e-6 and l.color.r == 1)
        assert(l.rotation.forward.y < -0.99)
        l.enabled = false
        assert(l.enabled == false)
        l.lightType = "point"
        assert(not pcall(function() l.lightType = "laser" end))
        local p = scene.create("Part")
        assert(not pcall(function() return p.brightness end))
        _G.lamp = l
    )lua"));
    CHECK(engine.stats().errors == 0);

    // Jakosc: presety rosna, granice pilnowane.
    const GraphicsSettings low = graphicsPreset(GraphicsQuality::Low), epic = graphicsPreset(GraphicsQuality::Epic);
    CHECK(low.msaa < epic.msaa && low.shadowMapSize < epic.shadowMapSize && low.maxLights < epic.maxLights && !low.bloom);
    GraphicsSettings wild;
    wild.renderScale = 9.0f;
    wild.msaa = 64;
    CHECK(sanitized(wild).renderScale == 2.0f && sanitized(wild).msaa == 8);

    // Shadery uzytkownika ze swiatlami (shade liczy lampy) i swiecenie.
    const shader::CompiledSurface lit = shader::compileSurfaceShader(
        "void surface(inout Surface s) { s.emissive = vec3(4.0, 1.0, 0.2); }\n"
        "vec3 extra(Surface s) { return kaputPointLights(s.position, s.normal, s.viewDir, s.albedo, 0.5, 0.0, vec3(0.04)); }\n");
    CHECK(lit.ok());
    // Oswietlenie z otoczenia (IBL) w shaderach uzytkownika.
    const shader::CompiledSurface env = shader::compileSurfaceShader(
        "void surface(inout Surface s) { s.emissive = environment(reflect(-s.viewDir, s.normal), 0.3) * 0.1"
        " + environmentDiffuse(s.normal) * (environmentAvailable() ? 0.0 : 0.1); }\n");
    CHECK(env.ok());
}

// Woda, szklo, mapy normalnych: kopia sceny i normalne bez tangentow w shaderach uzytkownika.
void surfaceEffects() {
    // Szklo: refrakcja przez kopie sceny, odbicie SSR, mapa normalnych z tekstury i bump z szumu.
    const shader::CompiledSurface glass = shader::compileSurfaceShader(
        "uniform sampler2D Normalna;\n"
        "uniform float Sila = 1.0;\n"
        "vec4 fragment(Surface s) {\n"
        "    vec3 n = normalMap(Normalna, s.uv * 4.0, s.normal, s.position, Sila);\n"
        "    n = bumpNormal(n, s.position, noise(s.worldPos * 3.0) * 0.02);\n"
        "    vec2 uv = screenUv(s.position) + n.xz * 0.02;\n"
        "    vec3 behind = sceneAvailable() ? sceneColor(uv, 0.2) : skyColor(-s.viewDir);\n"
        "    float d = sceneDepth(uv) - length(s.position - frame.cameraPos.xyz);\n"
        "    vec3 p = scenePosition(uv);\n"
        "    vec4 r = kaputScreenReflection(s.position, reflect(-s.viewDir, n), 0.5);\n"
        "    vec4 c = kaputClouds(s.position, reflect(-s.viewDir, n), 0, 0.0) * cloudShadow(s.position);\n"
        "    return vec4(behind * exp(-d * vec3(0.3, 0.1, 0.05)) + r.rgb * r.a + c.rgb * c.a + p * 0.0, 1.0);\n"
        "}\n");
    CHECK(glass.ok());
    if (!glass.ok())
        for (const auto& e : glass.errors) std::printf("  linia %d: %s\n", e.line, e.message.c_str());
    // Funkcje fragmentowe nie psuja etapu wierzcholka (vertex() nie widzi bumpNormal).
    const shader::CompiledSurface waves = shader::compileSurfaceShader(
        "void vertex(inout Vertex v) { v.position.y += sin(time + v.position.x) * 0.1; }\n"
        "void surface(inout Surface s) { s.normal = bumpNormal(s.normal, s.position, noise(s.worldPos) * 0.1); }\n");
    CHECK(waves.ok());

    // Odbicia SSR wylaczone na niskiej jakosci (koszt), wlaczone na wysokiej.
    CHECK(!graphicsPreset(GraphicsQuality::Low).screenReflections && graphicsPreset(GraphicsQuality::High).screenReflections);
    CHECK(graphicsPreset(GraphicsQuality::Low).cloudSteps == 0);
    CHECK(graphicsPreset(GraphicsQuality::Medium).cloudSteps < graphicsPreset(GraphicsQuality::Epic).cloudSteps);
    // TAA od sredniej jakosci, SSAO od wysokiej; liczba probek SSAO przycinana.
    CHECK(!graphicsPreset(GraphicsQuality::Low).taa && graphicsPreset(GraphicsQuality::Medium).taa);
    // Srednia: upscaling TAA (mniejsza rozdzielczosc renderowania + TAA); Wysoka - pelna rozdzielczosc.
    CHECK(graphicsPreset(GraphicsQuality::Medium).renderScale < 1.0f && graphicsPreset(GraphicsQuality::High).renderScale == 1.0f);
    CHECK(!graphicsPreset(GraphicsQuality::Medium).ssao && graphicsPreset(GraphicsQuality::High).ssao);
    CHECK(!graphicsPreset(GraphicsQuality::Medium).grassShadows && graphicsPreset(GraphicsQuality::High).grassShadows);
    // Odrzucanie malych obiektow: mocniejsze na nizszych presetach.
    CHECK(graphicsPreset(GraphicsQuality::Low).minObjectSize > graphicsPreset(GraphicsQuality::Epic).minObjectSize);
    // Drzewa: dalej na wyzszych presetach.
    CHECK(graphicsPreset(GraphicsQuality::Low).treeDistance < graphicsPreset(GraphicsQuality::Epic).treeDistance);
    GraphicsSettings farTrees;
    farTrees.treeDistance = 1e6f;
    CHECK(sanitized(farTrees).treeDistance == 5000.0f);
    // Odrzucanie zaslonietych (Hi-Z) tanie - wlaczone we wszystkich presetach i domyslnie.
    CHECK(GraphicsSettings{}.occlusionCulling);
    CHECK(graphicsPreset(GraphicsQuality::Low).clusterError > graphicsPreset(GraphicsQuality::Epic).clusterError);
    CHECK(graphicsPreset(GraphicsQuality::Epic).clusterError <= 1.0f);
    CHECK(graphicsPreset(GraphicsQuality::Low).visibilityBuffer && graphicsPreset(GraphicsQuality::Epic).visibilityBuffer);
    // Woksele dla daleka (1.10): od Sredniej (koszt jak trojkaty); Niska bez - las konczy sie przed progiem wokseli.
    CHECK(GraphicsSettings{}.farVoxels && !graphicsPreset(GraphicsQuality::Low).farVoxels &&
          graphicsPreset(GraphicsQuality::Medium).farVoxels && graphicsPreset(GraphicsQuality::Epic).farVoxels);
    CHECK(graphicsPreset(GraphicsQuality::Low).voxelPixels > graphicsPreset(GraphicsQuality::Epic).voxelPixels);
    // Blizsze woksele (1.10c): tylko przy progu 1 px - przy wiekszym (Srednia) kosztuja wiecej niz trojkaty.
    for (GraphicsQuality q : {GraphicsQuality::Low, GraphicsQuality::Medium, GraphicsQuality::High, GraphicsQuality::Epic})
        CHECK(graphicsPreset(q).nearVoxels == (graphicsPreset(q).voxelPixels <= 1.0f));
    // Daleki las bez instancji (1.11): prog w rozsadnych granicach.
    CHECK(GraphicsSettings{}.forestProxy && graphicsPreset(GraphicsQuality::Epic).forestProxy);
    CHECK(graphicsPreset(GraphicsQuality::Medium).forestProxyPixels > graphicsPreset(GraphicsQuality::Epic).forestProxyPixels);
    GraphicsSettings tinyProxy;
    tinyProxy.forestProxyPixels = 0.0f;
    CHECK(sanitized(tinyProxy).forestProxyPixels == 0.25f);
    GraphicsSettings tinyVoxels;
    tinyVoxels.voxelPixels = 0.0f;
    CHECK(sanitized(tinyVoxels).voxelPixels == 0.25f);
    CHECK(graphicsPreset(GraphicsQuality::Low).clusterShadowError > graphicsPreset(GraphicsQuality::Epic).clusterShadowError);
    CHECK(graphicsPreset(GraphicsQuality::Epic).clusterShadowError >= 1.0f);
    CHECK(graphicsPreset(GraphicsQuality::Low).softwareRaster && graphicsPreset(GraphicsQuality::Epic).softwareRaster);
    CHECK(graphicsPreset(GraphicsQuality::Low).partClusters && graphicsPreset(GraphicsQuality::Epic).partClusters);
    for (GraphicsQuality q : {GraphicsQuality::Low, GraphicsQuality::Medium, GraphicsQuality::High, GraphicsQuality::Epic})
        CHECK(graphicsPreset(q).occlusionCulling);
    GraphicsSettings hugeCull;
    hugeCull.minObjectSize = 5.0f;
    CHECK(sanitized(hugeCull).minObjectSize == 0.05f);
    GraphicsSettings manySamples;
    manySamples.ssaoSamples = 1000;
    CHECK(sanitized(manySamples).ssaoSamples == 16);
    // IBL: bez na niskiej, od sredniej.
    CHECK(!graphicsPreset(GraphicsQuality::Low).environmentLighting && graphicsPreset(GraphicsQuality::Medium).environmentLighting);
    // Trawa: brak na niskiej, dalej na epickiej.
    CHECK(graphicsPreset(GraphicsQuality::Low).grassDistance == 0.0f);
    CHECK(graphicsPreset(GraphicsQuality::High).grassDistance < graphicsPreset(GraphicsQuality::Epic).grassDistance);
}

int main() {
    log::setMinLevel(log::Level::Warn);

    const std::vector<TestCase> tests = {
        {"chunkCoords", chunkCoords},       {"floatingOrigin", floatingOrigin},
        {"terrainDeterminism", terrainDeterminism}, {"chunkMesh", chunkMesh},
        {"frustum", frustum},               {"distanceCulling", distanceCulling}, {"trees", trees},
        {"streaming", streaming},
        {"sceneHierarchy", sceneHierarchy}, {"sceneChanges", sceneChanges}, {"sceneSerialization", sceneSerialization},
        {"picking", picking},               {"primitives", primitives},     {"clusterMesh", clusterMesh}, {"voxels", voxels},
        {"forestProxy", forestProxy},
        {"surfaceEffects", surfaceEffects}, {"luaScripts", luaScripts},         {"physicsBodies", physicsBodies},
        {"physicsTerrainAndCharacter", physicsTerrainAndCharacter}, {"luaPhysics", luaPhysics},
        {"deleteDuringPlay", deleteDuringPlay},     {"sceneSettingsSerialization", sceneSettingsSerialization},
        {"luaLexer", luaLexer},             {"apiDocs", apiDocs},
        {"apiCompletion", apiCompletion},       {"asyncLog", asyncLog},
        {"surfaceShader", surfaceShader},     {"materials", materials},
        {"shaderCompletion", shaderCompletion}, {"shaderFeatures", shaderFeatures},
        {"materialData", materialData},     {"graphics", graphics},
        {"shadowClipmap", shadowClipmap},
        {"lights", lights},
    };

    for (const auto& t : tests) {
        const int before = g_failures;
        t.fn();
        std::printf("[%s] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }

    std::printf("\n%s (%d failure(s))\n", g_failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
