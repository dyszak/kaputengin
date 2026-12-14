// Jolt.h musi byc dolaczony jako pierwszy naglowek Jolt.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include "kaput/physics/PhysicsWorld.h"

#include "kaput/core/Log.h"
#include "kaput/geometry/TreeGeometry.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/TerrainGenerator.h"
#include "kaput/world/Vegetation.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>

namespace kaput::physics {
namespace {

// --- warstwy kolizji ---
namespace Layers {
constexpr JPH::ObjectLayer kNonMoving = 0; // teren, zakotwiczone Party (kinematyczne)
constexpr JPH::ObjectLayer kMoving = 1;    // niezakotwiczone Party, gracz
constexpr JPH::ObjectLayer kNoCollide = 2; // CanCollide = false (spada, ale nie zderza sie)
constexpr JPH::ObjectLayer kCount = 3;
} // namespace Layers

namespace BPLayers {
constexpr JPH::BroadPhaseLayer kNonMoving(0);
constexpr JPH::BroadPhaseLayer kMoving(1);
constexpr unsigned kCount = 2;
} // namespace BPLayers

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    [[nodiscard]] unsigned GetNumBroadPhaseLayers() const override { return BPLayers::kCount; }
    [[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return layer == Layers::kNonMoving ? BPLayers::kNonMoving : BPLayers::kMoving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    [[nodiscard]] const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer == BPLayers::kNonMoving ? "NON_MOVING" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer bp) const override {
        switch (layer) {
        case Layers::kNonMoving: return bp == BPLayers::kMoving;
        case Layers::kMoving: return true;
        default: return false;
        }
    }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if (a == Layers::kNoCollide || b == Layers::kNoCollide) return false;
        if (a == Layers::kNonMoving) return b == Layers::kMoving;
        return true;
    }
};

// UserData ciala wewnetrznego gracza: jego kontakty raportuje CharacterVirtual (bez duplikatow).
constexpr JPH::uint64 kCharacterInnerBody = ~JPH::uint64(0);

// Poczatek/koniec kontaktu par cial (wywolywane z watkow Jolt). Jolt zglasza osobno kazda pare
// pod-ksztaltow (np. kazdy trojkat terenu), wiec liczymy je per para cial: "touch" przy pierwszym,
// "touchEnd" przy ostatnim.
class Contacts final : public JPH::ContactListener {
public:
    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold,
                        JPH::ContactSettings&) override {
        const JPH::uint64 ua = a.GetUserData();
        const JPH::uint64 ub = b.GetUserData();
        if (ua == ub || ua == kCharacterInnerBody || ub == kCharacterInnerBody) return;
        const JPH::RVec3 point = manifold.GetWorldSpaceContactPointOn1(0);
        const JPH::Vec3 normal = manifold.mWorldSpaceNormal; // od a do b
        const float speed = std::abs((b.GetPointVelocity(point) - a.GetPointVelocity(point)).Dot(normal));

        std::lock_guard lock(mutex);
        Pair& pair = active[key(a.GetID(), b.GetID())];
        if (pair.count++ > 0) return;
        pair.a = ua;
        pair.b = ub;
        pair.idA = a.GetID().GetIndexAndSequenceNumber();
        pair.idB = b.GetID().GetIndexAndSequenceNumber();
        emit(ua, ub, true, {point.GetX(), point.GetY(), point.GetZ()}, {normal.GetX(), normal.GetY(), normal.GetZ()},
             speed);
    }

    void OnContactRemoved(const JPH::SubShapeIDPair& ids) override {
        std::lock_guard lock(mutex);
        auto it = active.find(key(ids.GetBody1ID(), ids.GetBody2ID()));
        if (it == active.end() || --it->second.count > 0) return;
        emit(it->second.a, it->second.b, false, glm::dvec3(0.0), glm::dvec3(0.0), 0.0);
        active.erase(it);
    }

    // Cialo usuwane: jego kontakty koncza sie (touchEnd), a numer ciala moze zostac uzyty ponownie.
    void forgetBody(JPH::BodyID id) {
        const JPH::uint32 raw = id.GetIndexAndSequenceNumber();
        std::lock_guard lock(mutex);
        for (auto it = active.begin(); it != active.end();) {
            if (it->second.idA == raw || it->second.idB == raw) {
                emit(it->second.a, it->second.b, false, glm::dvec3(0.0), glm::dvec3(0.0), 0.0);
                it = active.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::mutex mutex;
    std::vector<Contact> pending;

private:
    struct Pair {
        int count = 0;
        JPH::uint64 a = 0, b = 0;
        JPH::uint32 idA = 0, idB = 0;
    };

    static std::uint64_t key(JPH::BodyID a, JPH::BodyID b) {
        std::uint64_t x = a.GetIndexAndSequenceNumber(), y = b.GetIndexAndSequenceNumber();
        if (x > y) std::swap(x, y);
        return (x << 32) | y;
    }

    void emit(JPH::uint64 a, JPH::uint64 b, bool began, const glm::dvec3& p, const glm::dvec3& n, double speed) {
        if (a != 0) pending.push_back({UUID(a), UUID(b), began, p, n, speed});
        if (b != 0) pending.push_back({UUID(b), UUID(a), began, p, -n, speed});
    }

    std::unordered_map<std::uint64_t, Pair> active;
};

class IgnoreBodies final : public JPH::BodyFilter {
public:
    explicit IgnoreBodies(std::vector<JPH::BodyID> ids) : m_ids(std::move(ids)) {}
    [[nodiscard]] bool ShouldCollide(const JPH::BodyID& id) const override {
        return std::find(m_ids.begin(), m_ids.end(), id) == m_ids.end();
    }

private:
    std::vector<JPH::BodyID> m_ids;
};

void joltTrace(const char* fmt, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    log::info("[Jolt] {}", buffer);
}

void initJoltOnce() {
    static std::once_flag once;
    std::call_once(once, [] {
        JPH::RegisterDefaultAllocator();
        JPH::Trace = joltTrace;
        JPH::Factory::sInstance = new JPH::Factory(); // zyje do konca programu
        JPH::RegisterTypes();
    });
}

JPH::RVec3 toJolt(const glm::dvec3& v) { return {v.x, v.y, v.z}; }
JPH::Vec3 toJoltF(const glm::dvec3& v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
JPH::Quat toJolt(const glm::dquat& q) {
    return JPH::Quat(static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z), static_cast<float>(q.w))
        .Normalized();
}
glm::dvec3 fromJolt(JPH::RVec3Arg v) {
    return {static_cast<double>(v.GetX()), static_cast<double>(v.GetY()), static_cast<double>(v.GetZ())};
}
glm::dvec3 fromJoltF(JPH::Vec3Arg v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
glm::dquat fromJolt(JPH::QuatArg q) { return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()}; }

struct Pose {
    glm::dvec3 position{0.0};
    glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
    glm::dvec3 scale{1.0};
};

Pose decomposeWorld(const glm::dmat4& m) {
    Pose p;
    glm::dvec3 skew;
    glm::dvec4 perspective;
    if (!glm::decompose(m, p.scale, p.rotation, p.position, skew, perspective)) {
        p.position = glm::dvec3(m[3]);
        p.rotation = glm::dquat(1.0, 0.0, 0.0, 0.0);
        p.scale = glm::dvec3(1.0);
    }
    p.rotation = glm::normalize(p.rotation);
    p.scale = glm::abs(p.scale);
    return p;
}

bool nearlyEqual(const glm::dmat4& a, const glm::dmat4& b) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (std::abs(a[c][r] - b[c][r]) > 1e-7 * std::max(1.0, std::abs(a[c][r]))) return false;
    return true;
}

// Klucz ksztaltu: zmiana ktoregokolwiek pola = nowe cialo.
struct ShapeKey {
    geometry::PrimitiveShape shape = geometry::PrimitiveShape::Block;
    glm::dvec3 scale{1.0};
    bool anchored = true;
    bool canCollide = true;

    [[nodiscard]] bool same(const ShapeKey& o) const {
        const glm::dvec3 d = glm::abs(scale - o.scale);
        return shape == o.shape && anchored == o.anchored && canCollide == o.canCollide &&
               std::max({d.x, d.y, d.z}) <= 1e-6 * std::max(1.0, std::max({scale.x, scale.y, scale.z}));
    }
};

JPH::ShapeRefC makePartShape(geometry::PrimitiveShape shape, const glm::dvec3& scale, float density) {
    const auto half = glm::max(glm::vec3(scale) * 0.5f, glm::vec3(0.01f));
    const float radius = std::min(0.05f, std::min({half.x, half.y, half.z}) * 0.9f);

    JPH::ShapeSettings::ShapeResult result;
    switch (shape) {
    case geometry::PrimitiveShape::Sphere: {
        JPH::SphereShapeSettings s(std::max({half.x, half.y, half.z}));
        s.SetDensity(density);
        result = s.Create();
        break;
    }
    case geometry::PrimitiveShape::Cylinder: {
        const float r = std::max(half.x, half.z);
        JPH::CylinderShapeSettings s(half.y, r, std::min(radius, std::min(half.y, r) * 0.9f));
        s.SetDensity(density);
        result = s.Create();
        break;
    }
    case geometry::PrimitiveShape::Wedge: {
        // Jak geometry::makeWedge: podstawa, tylna sciana (+Z) i skos.
        JPH::Array<JPH::Vec3> points;
        for (const glm::vec3& p : {glm::vec3(-1, -1, -1), glm::vec3(1, -1, -1), glm::vec3(-1, -1, 1),
                                   glm::vec3(1, -1, 1), glm::vec3(-1, 1, 1), glm::vec3(1, 1, 1)})
            points.push_back(JPH::Vec3(p.x * half.x, p.y * half.y, p.z * half.z));
        JPH::ConvexHullShapeSettings s(points, radius);
        s.SetDensity(density);
        result = s.Create();
        break;
    }
    case geometry::PrimitiveShape::Plane: {
        JPH::BoxShapeSettings s(JPH::Vec3(half.x, 0.05f, half.z), 0.0f);
        s.SetDensity(density);
        result = s.Create();
        break;
    }
    default: {
        JPH::BoxShapeSettings s(JPH::Vec3(half.x, half.y, half.z), radius);
        s.SetDensity(density);
        result = s.Create();
        break;
    }
    }
    if (result.HasError()) {
        log::warn("Fizyka: nie mozna utworzyc ksztaltu: {}", result.GetError().c_str());
        return nullptr;
    }
    return result.Get();
}

constexpr double kTerrainChunkSize = world::kDefaultChunkSize;
constexpr int kTerrainResolution = 64; // jak LOD 0 w SceneRenderer -> kolizja = to, co widac
constexpr double kTerrainKeepSeconds = 5.0;
constexpr double kTerrainEdgeMargin = 16.0; // m - sasiedni chunk, gdy obiekt jest blisko krawedzi

// Pnie drzew (kolizje): drzewa geometryczne (1.9b) - promien i wysokosc do pierwszych galezi gatunku
// (krzewy - bez kolizji).
const std::array<geometry::TreeTrunk, geometry::kTreeGeometryKinds>& trunkSizes() {
    static const std::array<geometry::TreeTrunk, geometry::kTreeGeometryKinds> sizes = [] {
        std::array<geometry::TreeTrunk, geometry::kTreeGeometryKinds> out{};
        for (int k = 0; k < geometry::kTreeGeometryKinds; ++k)
            out[static_cast<std::size_t>(k)] = geometry::treeTrunk(geometry::treeTypeOf(k), k % geometry::kTreeTypeVariants);
        return out;
    }();
    return sizes;
}

} // namespace

struct PhysicsWorld::Impl {
    struct BodyRecord {
        JPH::BodyID body;
        ShapeKey key;
        glm::dmat4 lastWorld{1.0};
        bool dynamic = false;
        bool movedKinematic = false;
        std::uint32_t generation = 0;
    };

    struct TerrainChunk {
        JPH::BodyID body;
        double lastUsed = 0.0;
        JPH::BodyID trees; // pnie drzew (StaticCompoundShape), moze nie byc
    };

    struct Character {
        JPH::Ref<JPH::CharacterVirtual> body;
        CharacterSettings settings;
        UUID visual{0};
        glm::dvec3 move{0.0};
        bool jump = false;
        std::unordered_map<std::uint64_t, Contact> touching; // kontakty z poprzedniego kroku (UUID -> styk)
    };

    Impl(scene::Scene& s, const PhysicsSettings& ps) : scene(s), settings(ps) {
        initJoltOnce();
        tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(16 * 1024 * 1024);
        const int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 2, 1, 3);
        jobs = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
        system.Init(16384, 0, 16384, 8192, bpLayers, objVsBp, objPairs);
        system.SetGravity(toJoltF(settings.gravity));
        system.SetContactListener(&contacts);

        if (scene.settings().terrain.enabled) {
            world::TerrainSettings ts;
            ts.seed = scene.settings().terrain.seed;
            terrain = std::make_unique<world::TerrainGenerator>(ts);
        }
    }

    ~Impl() {
        character.reset();
        JPH::BodyInterface& bi = system.GetBodyInterface();
        for (auto& [id, rec] : bodies) destroyBody(rec.body);
        for (auto& [coord, chunk] : terrainChunks) {
            destroyBody(chunk.body);
            destroyBody(chunk.trees);
        }
        (void)bi;
    }

    void destroyBody(JPH::BodyID id) {
        if (id.IsInvalid()) return;
        contacts.forgetBody(id);
        JPH::BodyInterface& bi = system.GetBodyInterface();
        bi.RemoveBody(id);
        bi.DestroyBody(id);
    }

    // --- synchronizacja scena -> fizyka ---
    void syncFromScene(int steps) {
        ++generation;
        JPH::BodyInterface& bi = system.GetBodyInterface();
        auto& registry = scene.registry();
        bool added = false;

        for (auto [handle, part] : registry.view<scene::PartComponent>().each()) {
            const scene::Entity e = scene.wrap(handle);
            const UUID id = e.id();
            if (character && id == character->visual) continue;
            const bool wantBody = !(part.anchored && !part.canCollide);
            auto it = bodies.find(id.value());
            if (!wantBody) {
                if (it != bodies.end()) {
                    destroyBody(it->second.body);
                    bodies.erase(it);
                }
                continue;
            }

            const glm::dmat4 world = scene.worldMatrix(e);
            const Pose pose = decomposeWorld(world);
            const ShapeKey key{part.shape, pose.scale, part.anchored, part.canCollide};

            if (it != bodies.end() && !it->second.key.same(key)) {
                destroyBody(it->second.body);
                bodies.erase(it);
                it = bodies.end();
            }

            if (it == bodies.end()) {
                JPH::ShapeRefC shape = makePartShape(part.shape, pose.scale, settings.density);
                if (!shape) continue;
                const bool dynamic = !part.anchored;
                const JPH::ObjectLayer layer =
                    dynamic ? (part.canCollide ? Layers::kMoving : Layers::kNoCollide) : Layers::kNonMoving;
                JPH::BodyCreationSettings bcs(shape, toJolt(pose.position), toJolt(pose.rotation),
                                              dynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Kinematic,
                                              layer);
                bcs.mUserData = id.value();
                bcs.mFriction = settings.friction;
                if (dynamic) bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;
                const JPH::BodyID body = bi.CreateAndAddBody(bcs, JPH::EActivation::Activate);
                if (body.IsInvalid()) {
                    log::warn("Fizyka: za duzo cial");
                    continue;
                }
                BodyRecord rec;
                rec.body = body;
                rec.key = key;
                rec.lastWorld = world;
                rec.dynamic = dynamic;
                rec.generation = generation;
                if (dynamic) {
                    if (auto v = pendingVelocity.find(id.value()); v != pendingVelocity.end())
                        bi.SetLinearVelocity(body, toJoltF(v->second));
                    if (auto j = pendingImpulse.find(id.value()); j != pendingImpulse.end())
                        bi.AddImpulse(body, toJoltF(j->second));
                }
                bodies.emplace(id.value(), rec);
                added = true;
                continue;
            }

            BodyRecord& rec = it->second;
            rec.generation = generation;
            if (nearlyEqual(world, rec.lastWorld)) continue;

            // Obiekt przesuniety spoza fizyki (skrypt, gizmo).
            if (rec.dynamic) {
                bi.SetPositionAndRotation(rec.body, toJolt(pose.position), toJolt(pose.rotation),
                                          JPH::EActivation::Activate);
                rec.lastWorld = world;
            } else if (steps > 0) {
                // Zakotwiczony: ruch kinematyczny - popycha obiekty po drodze.
                bi.MoveKinematic(rec.body, toJolt(pose.position), toJolt(pose.rotation),
                                 static_cast<float>(steps * settings.fixedTimeStep));
                rec.movedKinematic = true;
                rec.lastWorld = world;
            }
        }
        pendingVelocity.clear();
        pendingImpulse.clear();

        for (auto it = bodies.begin(); it != bodies.end();) {
            if (it->second.generation != generation) {
                destroyBody(it->second.body);
                it = bodies.erase(it);
            } else {
                ++it;
            }
        }
        if (added && !optimized) {
            system.OptimizeBroadPhase();
            optimized = true;
        }
    }

    // --- teren: kolizja tylko w poblizu ruchomych obiektow ---
    void requireTerrainAround(const glm::dvec3& p) {
        const world::ChunkCoord c = world::chunkCoordFromWorld(p, kTerrainChunkSize);
        const world::WorldPos origin = world::chunkOrigin(c, kTerrainChunkSize);
        const double lx = p.x - origin.x;
        const double lz = p.z - origin.z;
        const int dx0 = lx < kTerrainEdgeMargin ? -1 : 0;
        const int dx1 = lx > kTerrainChunkSize - kTerrainEdgeMargin ? 1 : 0;
        const int dz0 = lz < kTerrainEdgeMargin ? -1 : 0;
        const int dz1 = lz > kTerrainChunkSize - kTerrainEdgeMargin ? 1 : 0;
        for (int dz = dz0; dz <= dz1; ++dz)
            for (int dx = dx0; dx <= dx1; ++dx) requireTerrainChunk({c.x + dx, c.z + dz});
    }

    void requireTerrainChunk(world::ChunkCoord coord) {
        auto it = terrainChunks.find(coord);
        if (it != terrainChunks.end()) {
            it->second.lastUsed = time;
            return;
        }
        const world::ChunkMeshData mesh =
            world::buildChunkMesh(*terrain, coord, 0, kTerrainChunkSize, kTerrainResolution);
        const auto vpr = static_cast<std::size_t>(mesh.resolution + 1);
        const std::size_t gridVertices = vpr * vpr;
        const std::size_t gridIndices = static_cast<std::size_t>(mesh.resolution) * mesh.resolution * 6;
        if (mesh.vertices.size() < gridVertices || mesh.indices.size() < gridIndices) return;

        JPH::VertexList vertices;
        vertices.reserve(gridVertices);
        for (std::size_t i = 0; i < gridVertices; ++i) {
            const glm::vec3& p = mesh.vertices[i].position;
            vertices.push_back(JPH::Float3(p.x, p.y, p.z));
        }
        // Jolt: przod trojkata = przeciwnie do ruchu wskazowek zegara. Sprawdz pierwszy trojkat
        // (normalna terenu ma wskazywac w gore) i w razie potrzeby odwroc kolejnosc.
        const glm::vec3 a = mesh.vertices[mesh.indices[0]].position;
        const glm::vec3 b = mesh.vertices[mesh.indices[1]].position;
        const glm::vec3 c = mesh.vertices[mesh.indices[2]].position;
        const bool flip = glm::cross(b - a, c - a).y < 0.0f;
        JPH::IndexedTriangleList triangles;
        triangles.reserve(gridIndices / 3);
        for (std::size_t i = 0; i < gridIndices; i += 3) {
            const auto i0 = mesh.indices[i], i1 = mesh.indices[i + 1], i2 = mesh.indices[i + 2];
            triangles.push_back(flip ? JPH::IndexedTriangle(i0, i2, i1) : JPH::IndexedTriangle(i0, i1, i2));
        }
        JPH::MeshShapeSettings meshSettings(std::move(vertices), std::move(triangles));
        const JPH::ShapeSettings::ShapeResult result = meshSettings.Create();
        if (result.HasError()) {
            log::warn("Fizyka: siatka terenu: {}", result.GetError().c_str());
            return;
        }
        JPH::BodyCreationSettings bcs(result.Get(), toJolt(world::chunkOrigin(coord, kTerrainChunkSize)),
                                      JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::kNonMoving);
        bcs.mFriction = settings.friction;
        bcs.mUserData = 0;
        const JPH::BodyID body = system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
        if (body.IsInvalid()) return;
        terrainChunks.emplace(coord, TerrainChunk{body, time, createTreeColliders(mesh)});
    }

    // Pnie drzew w chunku: te same drzewa co w rendererze (world::placeTrees, gestosc lasu ze sceny).
    JPH::BodyID createTreeColliders(const world::ChunkMeshData& mesh) {
        const auto& t = scene.settings().terrain;
        if (!t.trees || t.forestDensity <= 0.0f) return {};
        const std::vector<world::TreeInstance> trees = world::placeTrees(*terrain, mesh, kTerrainChunkSize);
        JPH::StaticCompoundShapeSettings compound;
        int count = 0;
        for (const world::TreeInstance& tree : trees) {
            if (!world::treePresent(tree, t.forestDensity) ||
                tree.geoKind >= static_cast<std::uint32_t>(geometry::kTreeGeometryKinds))
                continue;
            const geometry::TreeTrunk trunk = trunkSizes()[tree.geoKind];
            if (trunk.height <= 0.0f || trunk.radius <= 0.0f) continue;
            const float half = trunk.height * tree.scale * 0.5f;
            const float radius = trunk.radius * tree.scale; // mlode drzewa - cienkie pnie: mniejsze zaokraglenie Jolt
            compound.AddShape(JPH::Vec3(tree.position.x, tree.position.y + half, tree.position.z), JPH::Quat::sIdentity(),
                              new JPH::CylinderShapeSettings(half, radius, std::min(0.05f, 0.5f * std::min(half, radius))));
            ++count;
        }
        if (count == 0) return {};
        const JPH::ShapeSettings::ShapeResult result = compound.Create();
        if (result.HasError()) {
            log::warn("Fizyka: pnie drzew: {}", result.GetError().c_str());
            return {};
        }
        JPH::BodyCreationSettings bcs(result.Get(), toJolt(world::chunkOrigin(mesh.coord, kTerrainChunkSize)),
                                      JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::kNonMoving);
        bcs.mFriction = settings.friction;
        bcs.mUserData = 0;
        return system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    }

    void updateTerrain() {
        if (!terrain) return;
        JPH::BodyInterface& bi = system.GetBodyInterface();
        for (const auto& [id, rec] : bodies)
            if (rec.dynamic) requireTerrainAround(fromJolt(bi.GetPosition(rec.body)));
        if (character) requireTerrainAround(fromJolt(character->body->GetPosition()));

        for (auto it = terrainChunks.begin(); it != terrainChunks.end();) {
            if (time - it->second.lastUsed > kTerrainKeepSeconds) {
                destroyBody(it->second.body);
                destroyBody(it->second.trees);
                it = terrainChunks.erase(it);
            } else {
                ++it;
            }
        }
    }

    // --- postac gracza ---
    void stepCharacter(float dt) {
        if (!character) return;
        JPH::CharacterVirtual& ch = *character->body;
        const CharacterSettings& cs = character->settings;
        const JPH::Vec3 gravity = toJoltF(settings.gravity);

        ch.UpdateGroundVelocity();
        const JPH::Vec3 current = ch.GetLinearVelocity();
        const JPH::Vec3 groundVelocity = ch.GetGroundVelocity();
        const bool onGround = ch.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;

        JPH::Vec3 velocity;
        if (onGround) {
            velocity = groundVelocity;
            const bool movingTowardsGround = (current.GetY() - groundVelocity.GetY()) < 0.1f;
            if (character->jump && movingTowardsGround)
                velocity += JPH::Vec3(0.0f, static_cast<float>(cs.jumpSpeed), 0.0f);
        } else {
            velocity = JPH::Vec3(0.0f, current.GetY(), 0.0f);
        }
        velocity += gravity * dt;
        // Sterowanie takze w powietrzu (jak w Roblox).
        velocity += toJoltF(character->move * cs.walkSpeed);
        ch.SetLinearVelocity(velocity);

        JPH::CharacterVirtual::ExtendedUpdateSettings update;
        const JPH::BodyID inner = ch.GetInnerBodyID();
        JPH::IgnoreSingleBodyFilter bodyFilter(inner);
        ch.ExtendedUpdate(dt, gravity, update, system.GetDefaultBroadPhaseLayerFilter(Layers::kMoving),
                          system.GetDefaultLayerFilter(Layers::kMoving), bodyFilter, {}, *tempAllocator);

        // Kontakty gracza: nowe = "touch", zniknione = "touchEnd" (teren = UUID 0).
        std::unordered_map<std::uint64_t, Contact> now;
        for (const JPH::CharacterVirtual::Contact& c : ch.GetActiveContacts()) {
            if (!c.mHadCollision || c.mIsSensorB) continue;
            Contact contact;
            contact.part = character->visual;
            contact.other = UUID(c.mUserData);
            contact.position = fromJolt(c.mPosition);
            contact.normal = -fromJoltF(c.mContactNormal); // Jolt: od obiektu do gracza
            contact.speed = std::abs(glm::dot(fromJoltF(ch.GetLinearVelocity() - c.mLinearVelocity), contact.normal));
            now.emplace(c.mUserData, contact);
        }
        if (character->visual.valid()) {
            for (const auto& [other, contact] : now) {
                if (character->touching.contains(other)) continue;
                characterContacts.push_back(contact);
                if (other != 0) {
                    Contact back = contact;
                    std::swap(back.part, back.other);
                    back.normal = -back.normal;
                    characterContacts.push_back(back);
                }
            }
            for (const auto& [other, contact] : character->touching) {
                if (now.contains(other)) continue;
                characterContacts.push_back({character->visual, UUID(other), false});
                if (other != 0) characterContacts.push_back({UUID(other), character->visual, false});
            }
        }
        character->touching = std::move(now);
    }

    // --- zapis fizyka -> scena ---
    void writeBack() {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        struct Update {
            int depth;
            scene::Entity entity;
            glm::dmat4 world;
            BodyRecord* rec;
        };
        std::vector<Update> updates;
        for (auto& [id, rec] : bodies) {
            if (rec.movedKinematic) {
                bi.SetLinearAndAngularVelocity(rec.body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                rec.movedKinematic = false;
            }
            if (!rec.dynamic || !bi.IsActive(rec.body)) continue;
            const scene::Entity e = scene.findById(UUID(id));
            if (!e) continue;
            JPH::RVec3 position;
            JPH::Quat rotation;
            bi.GetPositionAndRotation(rec.body, position, rotation);
            const glm::dmat4 world = glm::translate(glm::dmat4(1.0), fromJolt(position)) *
                                     glm::mat4_cast(fromJolt(rotation)) * glm::scale(glm::dmat4(1.0), rec.key.scale);
            int depth = 0;
            for (scene::Entity p = e.parent(); p; p = p.parent()) ++depth;
            updates.push_back({depth, e, world, &rec});
        }
        // Rodzice przed dziecmi - inaczej ruch rodzica przesunalby juz zapisane dziecko.
        std::sort(updates.begin(), updates.end(), [](const Update& a, const Update& b) { return a.depth < b.depth; });
        for (const Update& u : updates) scene.setWorldMatrix(u.entity, u.world);
        for (const Update& u : updates) u.rec->lastWorld = scene.worldMatrix(u.entity);
    }

    void destroyFallen() {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        std::vector<UUID> fallen;
        for (const auto& [id, rec] : bodies)
            if (rec.dynamic && bi.GetPosition(rec.body).GetY() < settings.fallenPartsDestroyHeight)
                fallen.push_back(UUID(id));
        for (UUID id : fallen) {
            if (auto it = bodies.find(id.value()); it != bodies.end()) {
                destroyBody(it->second.body);
                bodies.erase(it);
            }
            if (scene::Entity e = scene.findById(id)) scene.destroyEntity(e);
        }
    }

    void updateStats(double ms) {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        stats.bodies = bodies.size();
        stats.dynamicBodies = 0;
        stats.activeBodies = 0;
        for (const auto& [id, rec] : bodies) {
            if (!rec.dynamic) continue;
            ++stats.dynamicBodies;
            if (bi.IsActive(rec.body)) ++stats.activeBodies;
        }
        stats.terrainChunks = terrainChunks.size();
        stats.stepMs = ms;
    }

    scene::Scene& scene;
    PhysicsSettings settings;

    BroadPhaseLayers bpLayers;
    ObjectVsBroadPhase objVsBp;
    ObjectPairs objPairs;
    Contacts contacts;
    std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
    std::unique_ptr<JPH::JobSystemThreadPool> jobs;
    JPH::PhysicsSystem system;

    std::unordered_map<std::uint64_t, BodyRecord> bodies; // UUID Partu -> cialo
    std::unordered_map<world::ChunkCoord, TerrainChunk, world::ChunkCoordHash> terrainChunks;
    std::unique_ptr<world::TerrainGenerator> terrain;
    std::optional<Character> character;
    CharacterSettings characterDefaults;
    std::vector<Contact> characterContacts;
    std::unordered_map<std::uint64_t, glm::dvec3> pendingVelocity; // dla Partow bez ciala (jeszcze)
    std::unordered_map<std::uint64_t, glm::dvec3> pendingImpulse;

    PhysicsStats stats;
    double accumulator = 0.0;
    double time = 0.0;
    std::uint32_t generation = 0;
    bool optimized = false;
};

PhysicsWorld::PhysicsWorld(scene::Scene& scene, const PhysicsSettings& settings)
    : m_impl(std::make_unique<Impl>(scene, settings)) {}

PhysicsWorld::~PhysicsWorld() = default;

void PhysicsWorld::update(double dt) {
    Impl& s = *m_impl;
    const auto start = std::chrono::steady_clock::now();

    const double step = s.settings.fixedTimeStep;
    s.accumulator += std::max(dt, 0.0);
    int steps = static_cast<int>(s.accumulator / step);
    if (steps > s.settings.maxStepsPerUpdate) {
        steps = s.settings.maxStepsPerUpdate;
        s.accumulator = 0.0; // za wolno - fizyka zwalnia zamiast nadrabiac w nieskonczonosc
    } else {
        s.accumulator -= steps * step;
    }

    s.syncFromScene(steps);
    s.updateTerrain();
    for (int i = 0; i < steps; ++i) {
        s.stepCharacter(static_cast<float>(step));
        s.system.Update(static_cast<float>(step), 1, s.tempAllocator.get(), s.jobs.get());
        s.time += step;
    }
    if (steps > 0) {
        s.writeBack();
        s.destroyFallen();
    }

    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    s.updateStats(ms);
}

std::vector<Contact> PhysicsWorld::takeContacts() {
    Impl& s = *m_impl;
    std::vector<Contact> all;
    {
        std::lock_guard lock(s.contacts.mutex);
        all.swap(s.contacts.pending);
    }
    all.insert(all.end(), s.characterContacts.begin(), s.characterContacts.end());
    s.characterContacts.clear();

    // Bez powtorzen w obrebie jednego wywolania.
    std::vector<Contact> unique;
    std::unordered_set<std::uint64_t> seen;
    for (const Contact& c : all) {
        const std::uint64_t key = (c.part.value() * 0x9E3779B97F4A7C15ull ^ c.other.value()) + (c.began ? 1u : 0u);
        if (seen.insert(key).second) unique.push_back(c);
    }
    return unique;
}

glm::dvec3 PhysicsWorld::linearVelocity(UUID part) const {
    const auto it = m_impl->bodies.find(part.value());
    if (it == m_impl->bodies.end()) return glm::dvec3(0.0);
    return fromJoltF(m_impl->system.GetBodyInterface().GetLinearVelocity(it->second.body));
}

void PhysicsWorld::setLinearVelocity(UUID part, const glm::dvec3& velocity) {
    const auto it = m_impl->bodies.find(part.value());
    if (it == m_impl->bodies.end()) {
        m_impl->pendingVelocity[part.value()] = velocity;
        return;
    }
    if (!it->second.dynamic) return;
    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    bi.SetLinearVelocity(it->second.body, toJoltF(velocity));
    bi.ActivateBody(it->second.body);
}

glm::dvec3 PhysicsWorld::angularVelocity(UUID part) const {
    const auto it = m_impl->bodies.find(part.value());
    if (it == m_impl->bodies.end()) return glm::dvec3(0.0);
    return fromJoltF(m_impl->system.GetBodyInterface().GetAngularVelocity(it->second.body));
}

void PhysicsWorld::setAngularVelocity(UUID part, const glm::dvec3& velocity) {
    const auto it = m_impl->bodies.find(part.value());
    if (it == m_impl->bodies.end() || !it->second.dynamic) return;
    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    bi.SetAngularVelocity(it->second.body, toJoltF(velocity));
    bi.ActivateBody(it->second.body);
}

void PhysicsWorld::applyAngularImpulse(UUID part, const glm::dvec3& impulse) {
    const auto it = m_impl->bodies.find(part.value());
    if (it == m_impl->bodies.end() || !it->second.dynamic) return;
    m_impl->system.GetBodyInterface().AddAngularImpulse(it->second.body, toJoltF(impulse));
}

double PhysicsWorld::mass(UUID part) const {
    const auto it = m_impl->bodies.find(part.value());
    if (it == m_impl->bodies.end() || !it->second.dynamic) return 0.0;
    const JPH::BodyLockRead lock(m_impl->system.GetBodyLockInterface(), it->second.body);
    if (!lock.Succeeded()) return 0.0;
    const float inverse = lock.GetBody().GetMotionProperties()->GetInverseMass();
    return inverse > 0.0f ? 1.0 / inverse : 0.0;
}

void PhysicsWorld::setGravity(const glm::dvec3& gravity) {
    m_impl->settings.gravity = gravity;
    m_impl->system.SetGravity(toJoltF(gravity));
    // Uspione ciala nie zauwazylyby zmiany grawitacji.
    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    for (const auto& [id, rec] : m_impl->bodies)
        if (rec.dynamic) bi.ActivateBody(rec.body);
}

glm::dvec3 PhysicsWorld::gravity() const { return m_impl->settings.gravity; }

std::optional<RayHit> PhysicsWorld::raycast(const world::WorldPos& origin, const glm::dvec3& direction,
                                            double maxDistance, const std::vector<UUID>& ignore) {
    Impl& s = *m_impl;
    const double len = glm::length(direction);
    if (len < 1e-12 || maxDistance <= 0.0) return std::nullopt;
    const glm::dvec3 dir = direction / len;
    // Kolizja terenu istnieje tylko na zadanie - dobuduj chunki wzdluz promienia (do 2 km).
    if (s.terrain) {
        const double reach = std::min(maxDistance, 2048.0);
        for (double t = 0.0; t <= reach; t += 64.0) s.requireTerrainAround(origin + dir * t);
        s.requireTerrainAround(origin + dir * reach);
    }

    std::vector<JPH::BodyID> skip;
    for (UUID id : ignore)
        if (auto it = s.bodies.find(id.value()); it != s.bodies.end()) skip.push_back(it->second.body);
    if (s.character) skip.push_back(s.character->body->GetInnerBodyID());
    const IgnoreBodies filter(std::move(skip));

    const JPH::RRayCast ray{toJolt(origin), toJoltF(dir * maxDistance)};
    JPH::RayCastResult result;
    if (!s.system.GetNarrowPhaseQuery().CastRay(ray, result, s.system.GetDefaultBroadPhaseLayerFilter(Layers::kMoving),
                                                 s.system.GetDefaultLayerFilter(Layers::kMoving), filter))
        return std::nullopt;

    RayHit hit;
    const JPH::RVec3 point = ray.GetPointOnRay(result.mFraction);
    hit.position = fromJolt(point);
    hit.distance = static_cast<double>(result.mFraction) * maxDistance;
    const JPH::BodyLockRead lock(s.system.GetBodyLockInterface(), result.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Body& body = lock.GetBody();
        hit.part = UUID(body.GetUserData());
        hit.normal = fromJoltF(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point));
    }
    return hit;
}

void PhysicsWorld::applyImpulse(UUID part, const glm::dvec3& impulse) {
    const auto it = m_impl->bodies.find(part.value());
    if (it == m_impl->bodies.end()) {
        m_impl->pendingImpulse[part.value()] += impulse;
        return;
    }
    if (!it->second.dynamic) return;
    m_impl->system.GetBodyInterface().AddImpulse(it->second.body, toJoltF(impulse));
}

void PhysicsWorld::spawnCharacter(const world::WorldPos& feet, UUID visual, const CharacterSettings& settings) {
    Impl& s = *m_impl;
    s.character.reset();

    const float radius = static_cast<float>(settings.radius);
    const float halfHeight = std::max(0.05f, static_cast<float>(settings.height * 0.5 - settings.radius));
    // Kapsula przesunieta w gore: pozycja postaci = stopy.
    const JPH::RefConst<JPH::Shape> shape =
        JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0.0f, halfHeight + radius, 0.0f), JPH::Quat::sIdentity(),
                                            new JPH::CapsuleShape(halfHeight, radius))
            .Create()
            .Get();

    JPH::Ref<JPH::CharacterVirtualSettings> cs = new JPH::CharacterVirtualSettings();
    cs->mShape = shape;
    cs->mInnerBodyShape = shape; // cialo wewnetrzne: spadajace Party zderzaja sie z graczem
    cs->mInnerBodyLayer = Layers::kMoving;
    cs->mMaxSlopeAngle = static_cast<float>(glm::radians(settings.maxSlopeDeg));
    cs->mMass = 70.0f;
    cs->mMaxStrength = 600.0f;
    cs->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);

    Impl::Character c;
    c.settings = settings;
    c.visual = visual;
    c.body = new JPH::CharacterVirtual(cs, toJolt(feet), JPH::Quat::sIdentity(), kCharacterInnerBody, &s.system);
    s.characterDefaults = settings;
    s.character = std::move(c);
    if (s.terrain) s.requireTerrainAround(feet);
}

void PhysicsWorld::removeCharacter() { m_impl->character.reset(); }

void PhysicsWorld::setCharacterSettings(const CharacterSettings& settings) {
    Impl& s = *m_impl;
    s.characterDefaults = settings;
    if (!s.character) return;
    const CharacterSettings old = s.character->settings;
    if (old.height != settings.height || old.radius != settings.radius) {
        const glm::dvec3 move = s.character->move;
        const bool jump = s.character->jump;
        spawnCharacter(fromJolt(s.character->body->GetPosition()), s.character->visual, settings);
        setCharacterInput(move, jump);
        return;
    }
    s.character->settings = settings;
    s.character->body->SetMaxSlopeAngle(static_cast<float>(glm::radians(settings.maxSlopeDeg)));
}

CharacterSettings PhysicsWorld::characterSettings() const {
    return m_impl->character ? m_impl->character->settings : m_impl->characterDefaults;
}

void PhysicsWorld::teleportCharacter(const world::WorldPos& feet) {
    Impl& s = *m_impl;
    if (!s.character) return;
    s.character->body->SetPosition(toJolt(feet));
    s.character->body->SetLinearVelocity(JPH::Vec3::sZero());
    if (s.terrain) s.requireTerrainAround(feet);
}

void PhysicsWorld::setCharacterInput(const glm::dvec3& moveDirection, bool jump) {
    if (!m_impl->character) return;
    glm::dvec3 move(moveDirection.x, 0.0, moveDirection.z);
    const double len = glm::length(move);
    if (len > 1.0) move /= len;
    m_impl->character->move = move;
    m_impl->character->jump = jump;
}

std::optional<CharacterState> PhysicsWorld::character() const {
    if (!m_impl->character) return std::nullopt;
    const JPH::CharacterVirtual& ch = *m_impl->character->body;
    CharacterState state;
    state.position = fromJolt(ch.GetPosition());
    state.velocity = fromJoltF(ch.GetLinearVelocity());
    state.onGround = ch.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
    return state;
}

const PhysicsStats& PhysicsWorld::stats() const { return m_impl->stats; }
const PhysicsSettings& PhysicsWorld::settings() const { return m_impl->settings; }

} // namespace kaput::physics
