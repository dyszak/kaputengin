#include "kaput/geometry/TreeGenerator.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <limits>

namespace kaput::geometry {
namespace {

constexpr float kPi = glm::pi<float>();

// Losowosc z ziarna (xorshift) - te same liczby na kazdej platformie.
class Rng {
public:
    explicit Rng(std::uint32_t seed) : m_state(seed * 747796405u + 2891336453u) { next(); }
    std::uint32_t next() {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 17;
        m_state ^= m_state << 5;
        return m_state;
    }
    float uniform() { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }
    float range(float a, float b) { return a + (b - a) * uniform(); }
    glm::vec3 unitVector() {
        const float z = range(-1.0f, 1.0f);
        const float a = range(0.0f, 2.0f * kPi);
        const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
        return {r * std::cos(a), z, r * std::sin(a)};
    }

private:
    std::uint32_t m_state;
};

struct RingPoint {
    glm::vec3 position;
    float radius;
};

// Prostopadly wektor (dowolny) do kierunku d.
glm::vec3 anyPerpendicular(const glm::vec3& d) {
    const glm::vec3 a = std::abs(d.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    return glm::normalize(glm::cross(d, a));
}

class Builder {
public:
    TreeMesh mesh;

    // Rurka przez punkty (pierscienie o "sides" bokach, rama przenoszona rownolegle - bez skretow).
    // branchFrom/branchTo: ugiecie galezi na poczatku i koncu, phase: faza galezi.
    void tube(const std::vector<RingPoint>& points, int sides, float branchFrom, float branchTo, float phase) {
        if (points.size() < 2 || sides < 3) return;
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        glm::vec3 dir = glm::normalize(points[1].position - points[0].position);
        glm::vec3 side = anyPerpendicular(dir);
        float length = 0.0f;
        const float circumference = 2.0f * kPi * std::max(points[0].radius, 0.05f);
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (i > 0) length += glm::length(points[i].position - points[i - 1].position);
            const glm::vec3 next = i + 1 < points.size() ? points[i + 1].position - points[i].position
                                                        : points[i].position - points[i - 1].position;
            const glm::vec3 newDir = glm::normalize(i > 0 ? (next + (points[i].position - points[i - 1].position))
                                                          : next);
            side = glm::normalize(side - newDir * glm::dot(side, newDir)); // przeniesienie ramy
            dir = newDir;
            const glm::vec3 up = glm::cross(dir, side);
            const float t = static_cast<float>(i) / static_cast<float>(points.size() - 1);
            for (int s = 0; s <= sides; ++s) {
                const float a = 2.0f * kPi * static_cast<float>(s) / static_cast<float>(sides);
                const glm::vec3 n = side * std::cos(a) + up * std::sin(a);
                TreeVertex v{};
                v.position = points[i].position + n * points[i].radius;
                v.normal = n;
                v.uv = {static_cast<float>(s) / static_cast<float>(sides), length / circumference};
                v.wind = {0.0f, branchFrom + (branchTo - branchFrom) * t, phase, 0.0f};
                mesh.vertices.push_back(v);
            }
        }
        const auto ring = static_cast<std::uint32_t>(sides + 1);
        for (std::uint32_t i = 0; i + 1 < points.size(); ++i)
            for (std::uint32_t s = 0; s < static_cast<std::uint32_t>(sides); ++s) {
                const std::uint32_t a = base + i * ring + s, b = a + 1, c = a + ring, d = c + 1;
                mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
            }
    }

    // Karta lisci/igiel: srodek, polowy bokow (right, up), rodzaj powierzchni, dane wiatru.
    void card(const glm::vec3& center, const glm::vec3& right, const glm::vec3& up, TreeSurface surface, float branch,
              float phase) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        const glm::vec3 n = glm::normalize(glm::cross(right, up));
        const glm::vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const glm::vec3 offsets[4] = {-right - up, right - up, right + up, -right + up};
        for (int i = 0; i < 4; ++i) {
            TreeVertex v{};
            v.position = center + offsets[i];
            v.normal = n;
            v.uv = uvs[i];
            v.wind = {0.0f, std::min(1.0f, branch + 0.25f * uvs[i].y), phase, static_cast<float>(surface)};
            mesh.vertices.push_back(v);
        }
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    // Po zbudowaniu: granice, ugiecie pnia wg wysokosci, normalne lisci od srodka korony, przeslanianie.
    void finish(const glm::vec3& crownCenter, const glm::vec3& crownRadius, float normalBlend) {
        mesh.boundsMin = glm::vec3(std::numeric_limits<float>::max());
        mesh.boundsMax = glm::vec3(std::numeric_limits<float>::lowest());
        for (const TreeVertex& v : mesh.vertices) {
            mesh.boundsMin = glm::min(mesh.boundsMin, v.position);
            mesh.boundsMax = glm::max(mesh.boundsMax, v.position);
        }
        const float height = std::max(mesh.boundsMax.y, 0.1f);
        for (TreeVertex& v : mesh.vertices) {
            const float h = std::clamp(v.position.y / height, 0.0f, 1.0f);
            v.wind.x = h * h;
            const auto surface = static_cast<TreeSurface>(static_cast<int>(v.wind.w));
            float ao = 1.0f;
            const glm::vec3 local = (v.position - crownCenter) / crownRadius;
            const float inside = std::clamp(glm::length(local), 0.0f, 1.0f);
            if (surface != TreeSurface::Bark) {
                // Korona jak bryla: normalna miedzy normalna karty a kierunkiem od srodka (elipsoida).
                glm::vec3 sphere = glm::normalize(local / crownRadius + glm::vec3(0.0f, 1e-4f, 0.0f));
                glm::vec3 n = v.normal;
                if (glm::dot(n, sphere) < 0.0f) n = -n;
                v.normal = glm::normalize(glm::mix(n, sphere, normalBlend));
                ao = 0.35f + 0.65f * inside;
            } else {
                ao = 0.55f + 0.45f * std::clamp(h * 3.0f, 0.0f, 1.0f); // nasada w cieniu korony
                if (inside < 1.0f) ao *= 0.75f + 0.25f * inside;
            }
            v.wind.w = static_cast<float>(surface) + std::clamp(ao, 0.0f, 1.0f) * 0.9f;
        }
    }
};

// Galaz jako krzywa: od start w kierunku dir, wygieta ku gorze (bend > 0) lub w dol (bend < 0).
std::vector<RingPoint> branchCurve(const glm::vec3& start, glm::vec3 dir, float length, float r0, float r1, int segments,
                                   float bend, Rng& rng) {
    std::vector<RingPoint> points;
    glm::vec3 p = start;
    const float step = length / static_cast<float>(segments);
    for (int i = 0; i <= segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        points.push_back({p, r0 + (r1 - r0) * t});
        dir = glm::normalize(dir + glm::vec3(0.0f, bend, 0.0f) + rng.unitVector() * 0.12f);
        p += dir * step;
    }
    return points;
}

TreeMesh broadleaf(int variant, int lod) {
    Rng rng(static_cast<std::uint32_t>(1009 + variant * 7919));
    Builder b;
    const float height = rng.range(9.0f, 12.0f);
    const float r0 = rng.range(0.22f, 0.3f);
    const float split = height * rng.range(0.36f, 0.46f);
    const int trunkSides = lod == 0 ? 8 : 5;
    const int branchSides = lod == 0 ? 5 : 3;

    // Pien: z lekkim falowaniem, dalej jako przewodnik do ~3/4 wysokosci.
    std::vector<RingPoint> trunk;
    const float leaderTop = height * 0.78f;
    const int trunkRings = lod == 0 ? 7 : 4;
    glm::vec3 lean(rng.range(-0.25f, 0.25f), 0.0f, rng.range(-0.25f, 0.25f));
    for (int i = 0; i <= trunkRings; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(trunkRings);
        const float y = leaderTop * t;
        const float flare = i == 0 ? 1.35f : 1.0f; // rozszerzenie u nasady
        trunk.push_back({glm::vec3(lean.x * t * t, y, lean.z * t * t), r0 * flare * (1.0f - 0.8f * t)});
    }
    b.tube(trunk, trunkSides, 0.0f, 0.0f, 0.0f);
    b.mesh.trunkRadius = r0;
    b.mesh.trunkHeight = split;

    const int mains = 5 + variant % 3;
    const float leafSize = (lod == 0 ? 1.0f : 1.55f) * rng.range(0.75f, 0.95f);
    const float leafKeep = lod == 0 ? 1.0f : 0.42f;
    auto leaves = [&](const std::vector<RingPoint>& pts, int count, float branchWeight, float phase) {
        for (int i = 0; i < count; ++i) {
            if (rng.uniform() > leafKeep && i > 0) continue;
            const float t = rng.range(0.35f, 1.0f) * static_cast<float>(pts.size() - 1);
            const auto k = std::min(static_cast<std::size_t>(t), pts.size() - 2);
            const glm::vec3 p = glm::mix(pts[k].position, pts[k + 1].position, t - static_cast<float>(k)) +
                                rng.unitVector() * 0.45f;
            const glm::vec3 n = rng.unitVector();
            const glm::vec3 right = anyPerpendicular(n) * leafSize * rng.range(0.8f, 1.1f);
            const glm::vec3 up = glm::normalize(glm::cross(n, right)) * leafSize * rng.range(0.8f, 1.1f);
            b.card(p, right, up, TreeSurface::Leaves, branchWeight, phase);
        }
    };

    for (int m = 0; m < mains; ++m) {
        const float t = static_cast<float>(m) / static_cast<float>(mains);
        const float y = split + (leaderTop - split) * t * 0.9f;
        const float azimuth = static_cast<float>(m) * 2.39996f + rng.range(-0.3f, 0.3f); // kat zloty
        const float elevation = rng.range(0.55f, 0.95f) - 0.3f * t;
        const glm::vec3 dir = glm::normalize(glm::vec3(std::cos(azimuth) * std::cos(elevation), std::sin(elevation),
                                                       std::sin(azimuth) * std::cos(elevation)));
        const float length = height * rng.range(0.32f, 0.42f) * (1.0f - 0.35f * t);
        const float radius = r0 * (1.0f - 0.8f * y / leaderTop) * 0.75f;
        const glm::vec3 start(lean.x * (y / leaderTop) * (y / leaderTop), y, lean.z * (y / leaderTop) * (y / leaderTop));
        const float phase = rng.uniform();
        const auto main = branchCurve(start, dir, length, radius, radius * 0.25f, lod == 0 ? 4 : 2, 0.12f, rng);
        b.tube(main, branchSides, 0.0f, 0.6f, phase);
        leaves(main, 6, 0.6f, phase);
        const int children = 2 + static_cast<int>(rng.uniform() * 2.0f);
        for (int c = 0; c < children; ++c) {
            const float ct = rng.range(0.35f, 0.8f);
            const auto k = static_cast<std::size_t>(ct * static_cast<float>(main.size() - 1));
            const glm::vec3 cdir = glm::normalize(dir + rng.unitVector() * 0.9f + glm::vec3(0.0f, 0.3f, 0.0f));
            const auto child = branchCurve(main[k].position, cdir, length * rng.range(0.4f, 0.6f), main[k].radius * 0.7f,
                                           0.02f, lod == 0 ? 3 : 1, 0.1f, rng);
            const float childPhase = std::fmod(phase + rng.range(0.1f, 0.3f), 1.0f);
            if (lod == 0) b.tube(child, 4, 0.6f, 1.0f, childPhase);
            leaves(child, 5, 0.9f, childPhase);
        }
    }
    // Czubek: kilka kart na koncu przewodnika.
    for (int i = 0; i < (lod == 0 ? 5 : 2); ++i) {
        const glm::vec3 n = rng.unitVector();
        const glm::vec3 right = anyPerpendicular(n) * leafSize;
        b.card(glm::vec3(lean.x, leaderTop + rng.range(0.0f, 1.0f), lean.z) + rng.unitVector() * 0.6f, right,
               glm::normalize(glm::cross(n, right)) * leafSize, TreeSurface::Leaves, 0.7f, rng.uniform());
    }
    const glm::vec3 crownCenter(lean.x, (split + height) * 0.5f + 0.5f, lean.z);
    const float crownHalf = (height - split) * 0.55f;
    b.finish(crownCenter, glm::vec3(height * 0.36f, crownHalf, height * 0.36f), 0.7f);
    return b.mesh;
}

TreeMesh conifer(int variant, int lod) {
    Rng rng(static_cast<std::uint32_t>(2003 + variant * 6151));
    Builder b;
    const float height = rng.range(12.0f, 17.0f);
    const float r0 = rng.range(0.2f, 0.27f);
    const float firstWhorl = height * rng.range(0.2f, 0.27f);

    std::vector<RingPoint> trunk;
    const int rings = lod == 0 ? 8 : 4;
    for (int i = 0; i <= rings; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(rings);
        trunk.push_back({glm::vec3(0.0f, height * 0.97f * t, 0.0f), r0 * (i == 0 ? 1.3f : 1.0f) * (1.0f - 0.92f * t)});
    }
    b.tube(trunk, lod == 0 ? 7 : 5, 0.0f, 0.0f, 0.0f);
    b.mesh.trunkRadius = r0;
    b.mesh.trunkHeight = firstWhorl;

    const float spacing = rng.range(0.55f, 0.75f) * (lod == 0 ? 1.0f : 1.6f);
    int whorl = 0;
    for (float y = firstWhorl; y < height * 0.94f; y += spacing, ++whorl) {
        const float rel = (y - firstWhorl) / (height - firstWhorl); // 0 dol .. 1 czubek
        const int count = lod == 0 ? 5 + static_cast<int>(rng.uniform() * 2.0f) : 5;
        const float offset = rng.range(0.0f, 2.0f * kPi);
        for (int i = 0; i < count; ++i) {
            const float azimuth = offset + 2.0f * kPi * static_cast<float>(i) / static_cast<float>(count) +
                                  rng.range(-0.25f, 0.25f);
            const float length = (height - y) * rng.range(0.36f, 0.44f) + 0.35f;
            // Dolne galezie bardziej opadaja, ale koniec zostaje nad ziemia (z karta igiel).
            const float droop = std::max(-0.45f * (1.0f - rel) - 0.05f, (1.2f - y) / length);
            const glm::vec3 dir = glm::normalize(glm::vec3(std::cos(azimuth), droop + rng.range(-0.05f, 0.05f),
                                                           std::sin(azimuth)));
            const float phase = rng.uniform();
            const auto branch = branchCurve(glm::vec3(0.0f, y, 0.0f), dir, length, 0.045f * (1.0f - rel) + 0.015f, 0.01f,
                                            2, -0.05f, rng);
            if (lod == 0) b.tube(branch, 3, 0.0f, 1.0f, phase);
            // Karta igiel wzdluz galezi: plaska, lekko pochylona; w pelnym LOD druga skrecona (objetosc).
            const glm::vec3 along = branch.back().position - branch.front().position;
            const glm::vec3 mid = branch.front().position + along * 0.55f;
            const glm::vec3 across = glm::normalize(glm::cross(glm::vec3(0, 1, 0), along));
            const float width = std::max(0.35f, glm::length(along) * 0.42f) * (lod == 0 ? 1.0f : 1.45f);
            const glm::vec3 upHalf = along * 0.55f;
            b.card(mid, across * width, upHalf, TreeSurface::Needles, 0.5f, phase);
            if (lod == 0) {
                const glm::vec3 tilted = glm::normalize(across * 0.6f + glm::vec3(0.0f, 0.8f, 0.0f));
                b.card(mid + glm::vec3(0.0f, 0.1f, 0.0f), tilted * width * 0.8f, upHalf * 0.9f, TreeSurface::Needles, 0.5f,
                       phase);
            }
        }
    }
    // Czubek: krzyz z dwoch kart.
    const float tip = height * 0.12f;
    for (int i = 0; i < 2; ++i) {
        const glm::vec3 across = i == 0 ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1);
        b.card(glm::vec3(0.0f, height * 0.93f, 0.0f), across * tip * 0.45f, glm::vec3(0.0f, tip, 0.0f),
               TreeSurface::Needles, 0.4f, 0.5f);
    }
    const float crownBottom = firstWhorl;
    b.finish(glm::vec3(0.0f, crownBottom + (height - crownBottom) * 0.35f, 0.0f),
             glm::vec3(height * 0.3f, (height - crownBottom) * 0.6f, height * 0.3f), 0.45f);
    return b.mesh;
}

TreeMesh bush(int variant, int lod) {
    Rng rng(static_cast<std::uint32_t>(3001 + variant * 4099));
    Builder b;
    const float radius = rng.range(0.8f, 1.3f);
    const float height = radius * rng.range(1.0f, 1.35f);
    if (lod == 0) {
        for (int i = 0; i < 4; ++i) {
            const glm::vec3 dir = glm::normalize(glm::vec3(rng.range(-0.5f, 0.5f), 1.0f, rng.range(-0.5f, 0.5f)));
            b.tube(branchCurve(glm::vec3(0.0f), dir, height * 0.6f, 0.035f, 0.01f, 2, 0.05f, rng), 3, 0.2f, 0.7f,
                   rng.uniform());
        }
    }
    const int cards = lod == 0 ? 30 : 12;
    const float size = radius * (lod == 0 ? 0.55f : 0.75f);
    for (int i = 0; i < cards; ++i) {
        glm::vec3 p = rng.unitVector();
        p.y = std::abs(p.y) * 0.9f + 0.1f; // gorna polowa
        // Karty nie wchodza pod ziemie (dolna krawedz najwyzej lekko ponizej gruntu).
        const glm::vec3 center = glm::vec3(p.x * radius * 0.75f, std::max(p.y * height * 0.7f + 0.15f, size * 0.85f),
                                           p.z * radius * 0.75f);
        const glm::vec3 n = rng.unitVector();
        const glm::vec3 right = anyPerpendicular(n) * size * rng.range(0.8f, 1.1f);
        b.card(center, right, glm::normalize(glm::cross(n, right)) * size * rng.range(0.8f, 1.1f), TreeSurface::Leaves,
               0.6f, rng.uniform());
    }
    b.mesh.trunkRadius = 0.0f;
    b.mesh.trunkHeight = 0.0f;
    b.finish(glm::vec3(0.0f, height * 0.45f, 0.0f), glm::vec3(radius, height * 0.6f, radius), 0.75f);
    return b.mesh;
}

} // namespace

TreeMesh generateTree(int kind, int lod) {
    kind = std::clamp(kind, 0, kTreeKinds - 1);
    lod = std::clamp(lod, 0, kTreeLods - 1);
    const int variant = kind % kTreeVariants;
    switch (treeSpecies(kind)) {
    case TreeSpecies::Broadleaf: return broadleaf(variant, lod);
    case TreeSpecies::Conifer: return conifer(variant, lod);
    default: return bush(variant, lod);
    }
}

} // namespace kaput::geometry
