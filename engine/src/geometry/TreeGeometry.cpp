#include "kaput/geometry/TreeGeometry.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <limits>
#include <vector>

namespace kaput::geometry {
namespace {

constexpr float kPi = glm::pi<float>();
constexpr int kMaxLevels = 4; // pien + 3 poziomy galezi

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

glm::vec3 anyPerpendicular(const glm::vec3& d) {
    const glm::vec3 a = std::abs(d.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    return glm::normalize(glm::cross(d, a));
}

// Obrot wektora v wokol osi (jednostkowej) o kat a.
glm::vec3 rotateAround(const glm::vec3& v, const glm::vec3& axis, float a) {
    const float c = std::cos(a), s = std::sin(a);
    return v * c + glm::cross(axis, v) * s + axis * glm::dot(axis, v) * (1.0f - c);
}

enum class Foliage : std::uint8_t { None, Broad, Needles, Tufts };
enum class CrownShape : std::uint8_t { Ellipsoid, Cone, Umbrella, Vase };

// Poziom galezi (0 = pien): dzieci tego poziomu wyrastaja z poziomu nizszego.
struct Level {
    float count = 0.0f;       // dzieci na metr rodzica (poziom 0: nieuzywane, zob. Species::mainBranches)
    float start = 0.2f;       // od jakiego miejsca rodzica (0..1) wyrastaja
    float lengthRatio = 0.5f; // dlugosc wzgledem rodzica
    float angle = 0.8f;       // odchylenie od kierunku rodzica (rad)
    float upBend = 0.0f;      // wygiecie ku gorze (+) / w dol (-) na calej dlugosci
    float noise = 0.1f;       // krzywizna losowa
    float taper = 0.15f;      // promien na koncu / na poczatku
    float radiusRatio = 0.6f; // promien dziecka wzgledem rodzica w miejscu wyrastania
    int sides = 3;            // boki rurki
    float segment = 0.5f;     // dlugosc odcinka (m)
};

struct Species {
    float height = 15.0f;
    float radius = 0.3f;        // pnia przy ziemi
    float crownBase = 0.35f;    // od jakiej wysokosci (ulamek) wyrastaja galezie glowne
    float trunkTop = 0.85f;     // pien (przewodnik) siega do tej wysokosci (ulamek)
    int levels = 3;             // poziomy galezi pod pniem (1..3)
    int mainBranches = 8;       // galezie glowne (poziom 1)
    int stems = 1;              // pnie od ziemi (krzew > 1)
    bool whorls = false;        // galezie glowne w okolkach (iglaste)
    float whorlSpacing = 0.6f;
    CrownShape shape = CrownShape::Ellipsoid;
    Level level[kMaxLevels];
    float lean = 0.2f;          // przechylenie pnia
    float droop = 0.0f;         // zwisanie galazek ostatniego poziomu (brzoza)
    bool brokenTop = false;     // martwy pien: zlamany czubek, kikuty galezi
    Foliage foliage = Foliage::Broad;
    float leafSize = 0.2f;      // dlugosc liscia/igly (m)
    float leafWidth = 0.55f;    // szerokosc / dlugosc
    float leafDensity = 30.0f;  // lisci (igiel, kepek) na metr galazki
    float leafStart = 0.2f;     // liscie od tego miejsca galazki
    bool leavesOnParent = true; // liscie takze na przedostatnim poziomie (koniec galezi)
    float normalBlend = 0.6f;   // normalna lisci -> normalna bryly korony
};

Species describe(TreeType type, int variant, Rng& rng) {
    Species s;
    Level* L = s.level;
    switch (type) {
    case TreeType::Oak:
        s.height = rng.range(13.0f, 17.0f);
        s.radius = rng.range(0.38f, 0.48f);
        s.crownBase = rng.range(0.25f, 0.33f);
        s.trunkTop = 0.62f;
        s.mainBranches = 7 + variant % 3;
        s.lean = 0.35f;
        L[0] = {0, 0, 1, 0, 0.0f, 0.12f, 0.25f, 1, 10, 1.2f};
        L[1] = {0, 0, 0.55f, 1.0f, 0.15f, 0.32f, 0.2f, 0.7f, 6, 0.8f};
        L[2] = {2.2f, 0.2f, 0.42f, 0.85f, 0.1f, 0.3f, 0.2f, 0.6f, 4, 0.5f};
        L[3] = {3.2f, 0.25f, 0.42f, 0.8f, 0.15f, 0.25f, 0.2f, 0.65f, 3, 0.3f};
        s.leafSize = 0.3f;
        s.leafWidth = 0.6f;
        s.leafDensity = 12.0f;
        break;
    case TreeType::Beech:
        s.height = rng.range(16.0f, 21.0f);
        s.radius = rng.range(0.34f, 0.42f);
        s.crownBase = rng.range(0.3f, 0.38f);
        s.trunkTop = 0.8f;
        s.mainBranches = 9 + variant % 3;
        s.lean = 0.15f;
        L[0] = {0, 0, 1, 0, 0.0f, 0.05f, 0.18f, 1, 10, 1.2f};
        L[1] = {0, 0, 0.42f, 0.7f, 0.35f, 0.15f, 0.2f, 0.6f, 6, 0.8f};
        L[2] = {2.4f, 0.25f, 0.45f, 0.9f, 0.05f, 0.15f, 0.2f, 0.6f, 4, 0.5f};
        L[3] = {2.4f, 0.3f, 0.4f, 0.8f, -0.05f, 0.15f, 0.2f, 0.65f, 3, 0.3f};
        s.leafSize = 0.28f;
        s.leafWidth = 0.6f;
        s.leafDensity = 14.0f;
        break;
    case TreeType::Birch:
        s.height = rng.range(14.0f, 18.0f);
        s.radius = rng.range(0.17f, 0.22f);
        s.crownBase = rng.range(0.32f, 0.42f);
        s.trunkTop = 0.92f;
        s.mainBranches = 12 + variant % 4;
        s.lean = 0.3f;
        s.shape = CrownShape::Ellipsoid;
        L[0] = {0, 0, 1, 0, 0.0f, 0.06f, 0.08f, 1, 8, 1.2f};
        L[1] = {0, 0, 0.32f, 0.85f, 0.25f, 0.12f, 0.2f, 0.55f, 5, 0.7f};
        L[2] = {2.6f, 0.2f, 0.5f, 0.7f, -0.2f, 0.12f, 0.2f, 0.6f, 3, 0.45f};
        L[3] = {3.0f, 0.2f, 0.55f, 0.5f, -0.45f, 0.1f, 0.25f, 0.6f, 3, 0.3f};
        s.droop = 0.6f;
        s.leafSize = 0.21f;
        s.leafWidth = 0.65f;
        s.leafDensity = 16.0f;
        break;
    case TreeType::Pine:
        s.height = rng.range(17.0f, 23.0f);
        s.radius = rng.range(0.26f, 0.33f);
        s.crownBase = rng.range(0.55f, 0.66f);
        s.trunkTop = 0.94f;
        s.mainBranches = 9 + variant % 3;
        s.shape = CrownShape::Umbrella;
        s.lean = 0.3f;
        L[0] = {0, 0, 1, 0, 0.0f, 0.06f, 0.12f, 1, 9, 1.3f};
        L[1] = {0, 0, 0.32f, 1.05f, 0.35f, 0.22f, 0.2f, 0.55f, 5, 0.7f};
        L[2] = {2.2f, 0.25f, 0.45f, 0.75f, 0.2f, 0.2f, 0.25f, 0.6f, 3, 0.45f};
        s.levels = 2;
        s.foliage = Foliage::Tufts;
        s.leafSize = 0.2f;
        s.leafWidth = 0.08f;
        s.leafDensity = 5.0f; // kepek na metr
        s.leafStart = 0.4f;
        s.normalBlend = 0.65f;
        break;
    case TreeType::Spruce:
        s.height = rng.range(15.0f, 21.0f);
        s.radius = rng.range(0.24f, 0.3f);
        s.crownBase = rng.range(0.1f, 0.16f);
        s.trunkTop = 0.98f;
        s.whorls = true;
        s.whorlSpacing = rng.range(0.55f, 0.7f);
        s.shape = CrownShape::Cone;
        s.lean = 0.05f;
        L[0] = {0, 0, 1, 0, 0.0f, 0.02f, 0.04f, 1, 8, 1.2f};
        L[1] = {5, 0, 0.42f, 1.75f, 0.12f, 0.06f, 0.15f, 0.12f, 3, 0.5f};
        L[2] = {1.4f, 0.15f, 0.45f, 0.95f, 0.0f, 0.1f, 0.3f, 0.6f, 3, 0.5f};
        s.levels = 2;
        s.foliage = Foliage::Needles;
        s.leafSize = 0.14f;
        s.leafWidth = 0.14f;
        s.leafDensity = 7.0f; // pierscieni igiel na metr
        s.leafStart = 0.05f;
        s.normalBlend = 0.6f;
        break;
    case TreeType::Bush:
        s.height = rng.range(1.6f, 2.4f);
        s.radius = rng.range(0.035f, 0.05f);
        s.crownBase = 0.25f;
        s.trunkTop = 0.9f;
        s.stems = 5 + variant % 3;
        s.mainBranches = 3;
        s.levels = 2;
        s.lean = 0.0f;
        L[0] = {0, 0, 1, 0, 0.1f, 0.15f, 0.25f, 1, 4, 0.4f};
        L[1] = {0, 0, 0.5f, 0.8f, 0.2f, 0.2f, 0.25f, 0.7f, 3, 0.3f};
        L[2] = {4.0f, 0.2f, 0.5f, 0.8f, 0.1f, 0.2f, 0.3f, 0.7f, 3, 0.2f};
        s.leafSize = 0.13f;
        s.leafWidth = 0.6f;
        s.leafDensity = 26.0f;
        s.leafStart = 0.1f;
        break;
    case TreeType::Sapling:
        s.height = rng.range(2.5f, 4.5f);
        s.radius = rng.range(0.035f, 0.055f);
        s.crownBase = rng.range(0.3f, 0.4f);
        s.trunkTop = 0.95f;
        s.mainBranches = 7 + variant % 3;
        s.levels = 2;
        s.lean = 0.15f;
        L[0] = {0, 0, 1, 0, 0.0f, 0.08f, 0.1f, 1, 5, 0.5f};
        L[1] = {0, 0, 0.35f, 0.75f, 0.2f, 0.15f, 0.2f, 0.6f, 3, 0.35f};
        L[2] = {3.0f, 0.2f, 0.5f, 0.75f, 0.1f, 0.15f, 0.3f, 0.7f, 3, 0.25f};
        s.leafSize = 0.16f;
        s.leafWidth = 0.6f;
        s.leafDensity = 22.0f;
        break;
    case TreeType::Dead:
        s.height = rng.range(9.0f, 14.0f);
        s.radius = rng.range(0.28f, 0.38f);
        s.crownBase = rng.range(0.3f, 0.45f);
        s.trunkTop = rng.range(0.6f, 0.8f);
        s.mainBranches = 5 + variant % 3;
        s.levels = 2;
        s.lean = 0.4f;
        s.brokenTop = true;
        s.foliage = Foliage::None;
        L[0] = {0, 0, 1, 0, 0.0f, 0.12f, 0.45f, 1, 9, 1.0f};
        L[1] = {0, 0, 0.35f, 1.0f, 0.15f, 0.35f, 0.3f, 0.55f, 5, 0.6f};
        L[2] = {1.2f, 0.25f, 0.4f, 0.8f, 0.05f, 0.3f, 0.35f, 0.6f, 3, 0.4f};
        break;
    }
    return s;
}

struct Ring {
    glm::vec3 position;
    float radius;
};

class Grower {
public:
    Grower(const Species& species, Rng& rng) : s(species), m_rng(rng) {}

    TreeMesh mesh;

    void grow() {
        const float h = s.height;
        if (s.stems > 1) {
            // Krzew: kilka pni od ziemi, rozchylonych na boki.
            const float az0 = m_rng.range(0.0f, 2.0f * kPi);
            for (int i = 0; i < s.stems; ++i) {
                const float az = az0 + 2.0f * kPi * static_cast<float>(i) / static_cast<float>(s.stems) +
                                 m_rng.range(-0.3f, 0.3f);
                const float tilt = m_rng.range(0.25f, 0.6f);
                const glm::vec3 dir(std::cos(az) * std::sin(tilt), std::cos(tilt), std::sin(az) * std::sin(tilt));
                const glm::vec3 base(std::cos(az) * 0.08f, 0.0f, std::sin(az) * 0.08f);
                branch(base, dir, h * m_rng.range(0.75f, 1.0f), s.radius * m_rng.range(0.7f, 1.0f), 0, m_rng.uniform(),
                       0.15f);
            }
        } else {
            const glm::vec3 dir = glm::normalize(glm::vec3(m_rng.range(-1.0f, 1.0f) * s.lean * 0.15f, 1.0f,
                                                           m_rng.range(-1.0f, 1.0f) * s.lean * 0.15f));
            branch(glm::vec3(0.0f), dir, h * s.trunkTop, s.radius, 0, 0.0f, 0.0f);
        }
        mesh.trunkRadius = s.stems > 1 ? 0.0f : s.radius;
        mesh.trunkHeight = s.stems > 1 ? 0.0f : h * s.crownBase;
        finish();
    }

private:
    const Species& s;
    Rng& m_rng;

    // Zasieg galezi glownej w miejscu u (0 = dol korony, 1 = szczyt) - ksztalt korony.
    float crownProfile(float u) const {
        u = std::clamp(u, 0.0f, 1.0f);
        switch (s.shape) {
        case CrownShape::Cone: return 1.0f - u * 0.92f;
        case CrownShape::Umbrella: return 0.55f + 0.45f * std::sin(kPi * std::min(1.0f, u * 0.8f + 0.2f));
        case CrownShape::Vase: return 0.5f + 0.5f * u;
        default: return 0.35f + 0.65f * std::sin(kPi * (0.12f + 0.8f * u));
        }
    }

    void tube(const std::vector<Ring>& points, int sides, float windFrom, float windTo, float phase) {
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
            const glm::vec3 newDir =
                glm::normalize(i > 0 ? (next + (points[i].position - points[i - 1].position)) : next);
            side = glm::normalize(side - newDir * glm::dot(side, newDir)); // przeniesienie ramy (bez skretow)
            dir = newDir;
            const glm::vec3 up = glm::cross(dir, side);
            const float t = static_cast<float>(i) / static_cast<float>(points.size() - 1);
            for (int k = 0; k <= sides; ++k) {
                const float a = 2.0f * kPi * static_cast<float>(k) / static_cast<float>(sides);
                const glm::vec3 n = side * std::cos(a) + up * std::sin(a);
                TreeVertex v{};
                v.position = points[i].position + n * points[i].radius;
                v.normal = n;
                v.uv = {static_cast<float>(k) / static_cast<float>(sides), length / circumference};
                v.wind = {0.0f, windFrom + (windTo - windFrom) * t, phase, static_cast<float>(TreeSurface::Bark)};
                mesh.vertices.push_back(v);
            }
        }
        // Zamkniecie konca (galazki: koniec widoczny z bliska jako dziura).
        const auto ring = static_cast<std::uint32_t>(sides + 1);
        for (std::uint32_t i = 0; i + 1 < points.size(); ++i)
            for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(sides); ++k) {
                const std::uint32_t a = base + i * ring + k, b = a + 1, c = a + ring, d = c + 1;
                mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
            }
        if (points.back().radius > 0.02f) {
            const std::uint32_t last = base + static_cast<std::uint32_t>(points.size() - 1) * ring;
            for (std::uint32_t k = 1; k + 1 < static_cast<std::uint32_t>(sides); ++k)
                mesh.indices.insert(mesh.indices.end(), {last, last + k + 1, last + k});
        }
    }

    // Lisc: romb z nerwem srodkowym (brzegi lekko w dol), 4 wierzcholki, 2 trojkaty.
    void leaf(const glm::vec3& base, const glm::vec3& dir, const glm::vec3& normal, float size, float wind, float phase) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        const glm::vec3 side = glm::normalize(glm::cross(normal, dir));
        const float halfWidth = size * s.leafWidth * 0.5f;
        const float value = m_rng.uniform();
        const glm::vec3 fold = normal * (size * 0.07f);
        const glm::vec3 positions[4] = {base, base + dir * (size * 0.42f) + side * halfWidth - fold, base + dir * size,
                                        base + dir * (size * 0.42f) - side * halfWidth - fold};
        const float along[4] = {0.0f, 0.42f, 1.0f, 0.42f};
        for (int i = 0; i < 4; ++i) {
            TreeVertex v{};
            v.position = positions[i];
            v.normal = normal;
            v.uv = {value, along[i]};
            v.wind = {0.0f, std::min(1.0f, wind + 0.12f * along[i]), phase,
                      static_cast<float>(TreeSurface::LeafGeometry)};
            mesh.vertices.push_back(v);
        }
        mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }

    // Igla: waski trojkat od nasady do czubka.
    void needle(const glm::vec3& base, const glm::vec3& dir, const glm::vec3& normal, float length, float wind,
                float phase) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        const glm::vec3 side = glm::normalize(glm::cross(normal, dir)) * (length * s.leafWidth * 0.5f);
        const float value = m_rng.uniform();
        const glm::vec3 positions[3] = {base - side, base + side, base + dir * length};
        const float along[3] = {0.0f, 0.0f, 1.0f};
        for (int i = 0; i < 3; ++i) {
            TreeVertex v{};
            v.position = positions[i];
            v.normal = normal;
            v.uv = {value, along[i]};
            v.wind = {0.0f, std::min(1.0f, wind + 0.1f * along[i]), phase,
                      static_cast<float>(TreeSurface::NeedleGeometry)};
            mesh.vertices.push_back(v);
        }
        mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2});
    }

    static glm::vec3 pointAt(const std::vector<Ring>& pts, float t, float* radius, glm::vec3* tangent) {
        const float f = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(pts.size() - 1);
        const auto k = std::min(static_cast<std::size_t>(f), pts.size() - 2);
        const float w = f - static_cast<float>(k);
        if (radius) *radius = pts[k].radius + (pts[k + 1].radius - pts[k].radius) * w;
        if (tangent) *tangent = glm::normalize(pts[k + 1].position - pts[k].position);
        return glm::mix(pts[k].position, pts[k + 1].position, w);
    }

    void foliage(const std::vector<Ring>& pts, float length, float windTo, float phase) {
        if (s.foliage == Foliage::None) return;
        const glm::vec3 up(0.0f, 1.0f, 0.0f);
        const int count = std::max(1, static_cast<int>(std::lround(length * s.leafDensity * m_rng.range(0.85f, 1.15f))));
        for (int i = 0; i < count; ++i) {
            float t = s.leafStart + (1.0f - s.leafStart) * (static_cast<float>(i) + m_rng.uniform()) /
                                        static_cast<float>(count);
            if (s.foliage == Foliage::Tufts) t = std::max(t, 0.55f) + m_rng.range(0.0f, 0.45f) * (1.0f - t);
            glm::vec3 tangent;
            float radius = 0.0f;
            const glm::vec3 p = pointAt(pts, t, &radius, &tangent);
            const float wind = std::min(1.0f, windTo * (0.75f + 0.25f * t));
            if (s.foliage == Foliage::Broad) {
                // Lisc na ogonku w bok od galazki, blaszka zwrocona ku gorze (do swiatla).
                const glm::vec3 out = glm::normalize(anyPerpendicular(tangent) * std::cos(m_rng.range(0.0f, 2.0f * kPi)) +
                                                     glm::cross(tangent, anyPerpendicular(tangent)) *
                                                         std::sin(m_rng.range(0.0f, 2.0f * kPi)) +
                                                     tangent * 0.01f);
                glm::vec3 dir = glm::normalize(tangent * 0.55f + out * 0.8f + up * (0.15f - s.droop * 0.5f));
                glm::vec3 normal = glm::normalize(up * 0.8f + m_rng.unitVector() * 0.55f);
                normal = normal - dir * glm::dot(normal, dir);
                if (glm::dot(normal, normal) < 1e-4f) normal = anyPerpendicular(dir);
                normal = glm::normalize(normal);
                const float size = s.leafSize * m_rng.range(0.75f, 1.15f) * (0.8f + 0.2f * t);
                leaf(p + out * (radius + size * 0.12f), dir, normal, size, wind, phase);
            } else if (s.foliage == Foliage::Needles) {
                // Swierk: igly dookola galazki, skierowane do przodu i na boki, gesciej z gory.
                const int ring = 4;
                const float az0 = m_rng.range(0.0f, 2.0f * kPi);
                const glm::vec3 side = anyPerpendicular(tangent);
                for (int k = 0; k < ring; ++k) {
                    const float az = az0 + 2.0f * kPi * static_cast<float>(k) / static_cast<float>(ring);
                    const glm::vec3 out = rotateAround(side, tangent, az);
                    const glm::vec3 dir = glm::normalize(tangent * 0.75f + out + up * 0.25f);
                    glm::vec3 normal = glm::normalize(glm::cross(dir, glm::cross(up, dir)) + up * 0.1f);
                    const float len = s.leafSize * m_rng.range(0.8f, 1.15f) * (1.0f - 0.35f * t);
                    needle(p + out * radius, dir, normal, len, wind, phase);
                }
            } else {
                // Sosna: kepka dlugich igiel promieniscie do przodu.
                const int tuft = 14;
                for (int k = 0; k < tuft; ++k) {
                    const glm::vec3 dir = glm::normalize(tangent * 1.1f + m_rng.unitVector() * 0.75f + up * 0.25f);
                    glm::vec3 normal = glm::cross(dir, anyPerpendicular(dir));
                    if (normal.y < 0.0f) normal = -normal;
                    const float len = s.leafSize * m_rng.range(0.8f, 1.2f);
                    needle(p, dir, glm::normalize(normal), len, wind, phase);
                }
            }
        }
    }

    // Galaz poziomu level od start w kierunku dir; windFrom/windTo: ugiecie galezi (TreeVertex::wind.y).
    void branch(const glm::vec3& start, glm::vec3 dir, float length, float radius, int level, float phase,
                float windFrom) {
        const Level& L = s.level[level];
        const int segments = std::clamp(static_cast<int>(length / L.segment) + 1, 2, 14);
        const float step = length / static_cast<float>(segments);
        std::vector<Ring> pts;
        pts.reserve(static_cast<std::size_t>(segments) + 1);
        glm::vec3 p = start;
        for (int i = 0; i <= segments; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(segments);
            float r = radius * (1.0f + (L.taper - 1.0f) * t);
            if (level == 0 && i == 0 && s.stems == 1) r *= 1.35f; // rozszerzenie u nasady
            pts.push_back({p, std::max(r, 0.004f)});
            glm::vec3 bend(0.0f, L.upBend / static_cast<float>(segments), 0.0f);
            if (level == s.levels && s.droop > 0.0f) bend.y -= s.droop * t / static_cast<float>(segments) * 2.0f;
            dir = glm::normalize(dir + bend + m_rng.unitVector() * L.noise / std::sqrt(static_cast<float>(segments)));
            if (p.y + dir.y * step < 0.25f) { // galezie nie wchodza pod ziemie
                dir.y = std::max(dir.y, (0.25f - p.y) / step);
                dir = glm::normalize(dir);
            }
            p += dir * step;
        }
        const float windTo = level == 0 ? (s.stems > 1 ? 0.4f : 0.0f)
                                        : std::min(1.0f, windFrom + (level == 1 ? 0.45f : level == 2 ? 0.3f : 0.25f));
        tube(pts, L.sides, windFrom, windTo, phase);

        if (level < s.levels) children(pts, length, radius, level, phase, windFrom, windTo);
        if (level == s.levels || (s.leavesOnParent && level == s.levels - 1 && level > 0))
            foliage(pts, length, windTo, phase);
    }

    void children(const std::vector<Ring>& pts, float length, float radius, int level, float phase, float windFrom,
                  float windTo) {
        const Level& C = s.level[level + 1];
        const float crownBase = level == 0 ? (s.crownBase / s.trunkTop) : C.start;
        float azimuth = m_rng.range(0.0f, 2.0f * kPi);
        struct Spot {
            float t, azimuth;
        };
        std::vector<Spot> spots;
        if (level == 0 && s.whorls) {
            const float firstY = s.height * s.crownBase;
            for (float y = firstY; y < length * 0.97f; y += s.whorlSpacing * m_rng.range(0.85f, 1.15f)) {
                const int n = static_cast<int>(C.count) + static_cast<int>(m_rng.uniform() * 2.0f);
                const float offset = m_rng.range(0.0f, 2.0f * kPi);
                for (int i = 0; i < n; ++i)
                    spots.push_back({y / length, offset + 2.0f * kPi * static_cast<float>(i) / static_cast<float>(n) +
                                                     m_rng.range(-0.25f, 0.25f)});
            }
        } else {
            const int n = level == 0 ? s.mainBranches
                                     : std::max(1, static_cast<int>(std::lround(C.count * length *
                                                                                m_rng.range(0.8f, 1.2f))));
            for (int i = 0; i < n; ++i) {
                const float t = crownBase + (0.97f - crownBase) * (static_cast<float>(i) + m_rng.range(0.1f, 0.9f)) /
                                                static_cast<float>(n);
                azimuth += 2.39996f + m_rng.range(-0.35f, 0.35f); // kat zloty
                spots.push_back({t, azimuth});
            }
        }
        for (const Spot& spot : spots) {
            glm::vec3 tangent;
            float r = 0.0f;
            const glm::vec3 p = pointAt(pts, spot.t, &r, &tangent);
            const glm::vec3 side = rotateAround(anyPerpendicular(tangent), tangent, spot.azimuth);
            const float angle = C.angle * m_rng.range(0.85f, 1.15f);
            const glm::vec3 dir = glm::normalize(tangent * std::cos(angle) + side * std::sin(angle));
            float childLength = length * C.lengthRatio * m_rng.range(0.8f, 1.15f);
            if (level == 0) {
                // Galezie glowne: dlugosc z ksztaltu korony (od wysokosci nad poczatkiem korony).
                const float y = spot.t * length;
                const float u = (y - s.height * s.crownBase) / std::max(s.height * (1.0f - s.crownBase), 0.1f);
                childLength = s.height * C.lengthRatio * crownProfile(u) * m_rng.range(0.85f, 1.15f);
                if (s.whorls) childLength = (s.height - y) * C.lengthRatio + 0.3f;
            } else {
                childLength *= 1.0f - 0.45f * spot.t; // krotsze ku koncowi rodzica
            }
            const float childRadius = std::min(r * 0.85f, radius * C.radiusRatio * (1.0f - 0.5f * spot.t));
            const float childPhase = level == 0 ? m_rng.uniform() : std::fmod(phase + m_rng.range(0.05f, 0.25f), 1.0f);
            const float childWind = windFrom + (windTo - windFrom) * spot.t;
            if (s.brokenTop && level + 1 == s.levels && m_rng.uniform() < 0.35f) continue; // ulamane galazki
            branch(p, dir, std::max(childLength, 0.05f), std::max(childRadius, 0.004f), level + 1, childPhase,
                   childWind);
        }
    }

    // Granice, ugiecie pnia wg wysokosci, normalne lisci od srodka korony, przeslanianie.
    void finish() {
        mesh.boundsMin = glm::vec3(std::numeric_limits<float>::max());
        mesh.boundsMax = glm::vec3(std::numeric_limits<float>::lowest());
        glm::vec3 crownMin(std::numeric_limits<float>::max()), crownMax(std::numeric_limits<float>::lowest());
        for (const TreeVertex& v : mesh.vertices) {
            mesh.boundsMin = glm::min(mesh.boundsMin, v.position);
            mesh.boundsMax = glm::max(mesh.boundsMax, v.position);
            if (static_cast<int>(v.wind.w) != static_cast<int>(TreeSurface::Bark)) {
                crownMin = glm::min(crownMin, v.position);
                crownMax = glm::max(crownMax, v.position);
            }
        }
        if (crownMin.x > crownMax.x) { // bez lisci: korona = galezie powyzej poczatku korony
            crownMin = glm::vec3(mesh.boundsMin.x, s.height * s.crownBase, mesh.boundsMin.z);
            crownMax = mesh.boundsMax;
        }
        const glm::vec3 crownCenter = (crownMin + crownMax) * 0.5f;
        const glm::vec3 crownRadius = glm::max((crownMax - crownMin) * 0.5f, glm::vec3(0.3f));
        const float height = std::max(mesh.boundsMax.y, 0.1f);
        for (TreeVertex& v : mesh.vertices) {
            const float h = std::clamp(v.position.y / height, 0.0f, 1.0f);
            v.wind.x = h * h;
            const auto surface = static_cast<TreeSurface>(static_cast<int>(v.wind.w));
            const glm::vec3 local = (v.position - crownCenter) / crownRadius;
            const float inside = std::clamp(glm::length(local), 0.0f, 1.0f);
            float ao = 1.0f;
            if (surface != TreeSurface::Bark) {
                // Korona jak bryla: normalna miedzy normalna liscia a kierunkiem od srodka (elipsoida).
                const glm::vec3 sphere = glm::normalize(local / crownRadius + glm::vec3(0.0f, 1e-4f, 0.0f));
                glm::vec3 n = v.normal;
                if (glm::dot(n, sphere) < 0.0f) n = -n;
                v.normal = glm::normalize(glm::mix(n, sphere, s.normalBlend));
                ao = 0.3f + 0.7f * inside * inside;
            } else {
                ao = 0.55f + 0.45f * std::clamp(h * 3.0f, 0.0f, 1.0f); // nasada w cieniu korony
                if (inside < 1.0f) ao *= 0.6f + 0.4f * inside;
            }
            v.wind.w = static_cast<float>(surface) + std::clamp(ao, 0.0f, 1.0f) * 0.9f;
        }
        // Kolejnosc wierzcholkow zgodna z normalnymi (jak Party, Primitives fixWinding): shadery klastrow odwracaja
        // normalna trojkata widzianego od tylu (gl_FrontFacing, cluster_pixel.glsl) - odwrotna kolejnosc dawala
        // normalne odwrocone od kamery (pnie i korony stale w cieniu).
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const TreeVertex& a = mesh.vertices[mesh.indices[i]];
            const TreeVertex& b = mesh.vertices[mesh.indices[i + 1]];
            const TreeVertex& c = mesh.vertices[mesh.indices[i + 2]];
            const glm::vec3 geometric = glm::cross(b.position - a.position, c.position - a.position);
            if (glm::dot(geometric, a.normal + b.normal + c.normal) < 0.0f)
                std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
        }
    }
};

} // namespace

const char* treeTypeName(TreeType type) {
    switch (type) {
    case TreeType::Oak: return "Dab";
    case TreeType::Beech: return "Buk";
    case TreeType::Birch: return "Brzoza";
    case TreeType::Pine: return "Sosna";
    case TreeType::Spruce: return "Swierk";
    case TreeType::Bush: return "Krzew";
    case TreeType::Sapling: return "Mlode drzewo";
    case TreeType::Dead: return "Martwy pien";
    }
    return "?";
}

namespace {
Rng speciesRng(TreeType type, int variant) {
    return Rng(static_cast<std::uint32_t>(4099 + static_cast<int>(type) * 7919 + variant * 104729));
}
} // namespace

TreeTrunk treeTrunk(TreeType type, int variant) {
    variant = std::clamp(variant, 0, kTreeTypeVariants - 1);
    Rng rng = speciesRng(type, variant);
    const Species s = describe(type, variant, rng); // te same losowania, co generateTreeGeometry
    if (s.stems > 1) return {};
    return {s.radius, s.height * s.crownBase};
}

ClusterMesh buildTreeClusterMesh(TreeType type, int variant) {
    const TreeMesh tree = generateTreeGeometry(type, variant);
    MeshData mesh;
    std::vector<glm::vec4> wind;
    std::vector<std::uint8_t> foliage;
    mesh.vertices.reserve(tree.vertices.size());
    wind.reserve(tree.vertices.size());
    foliage.reserve(tree.vertices.size());
    // Wiatr w klastrach (common/cluster_wind.glsl): wind.x = ugiecie pnia w metrach (wysokosc drzewa x h^2).
    const float height = std::max(tree.boundsMax.y, 0.1f);
    for (const TreeVertex& v : tree.vertices) {
        mesh.vertices.push_back({v.position, v.normal, v.uv});
        wind.push_back(glm::vec4(v.wind.x * height, v.wind.y, v.wind.z, v.wind.w));
        foliage.push_back(v.wind.w >= static_cast<float>(TreeSurface::LeafGeometry) ? 1 : 0);
    }
    mesh.indices = tree.indices;
    ClusterBuildOptions options;
    options.extra = wind;
    options.foliage = foliage;
    return buildClusterMesh(mesh, options);
}

TreeMesh generateTreeGeometry(TreeType type, int variant) {
    variant = std::clamp(variant, 0, kTreeTypeVariants - 1);
    Rng rng = speciesRng(type, variant);
    const Species species = describe(type, variant, rng);
    Grower grower(species, rng);
    grower.grow();
    return std::move(grower.mesh);
}

} // namespace kaput::geometry
