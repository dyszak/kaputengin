#include "kaput/geometry/Primitives.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace kaput::geometry {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// Dodaje plaska sciane wielokatna (wypukla). Kolejnosc wierzcholkow jest poprawiana tak,
// zeby normalna wskazywala w strone `outward` (trojkaty CCW patrzac z zewnatrz).
void addFace(MeshData& mesh, std::vector<glm::vec3> points, const glm::vec3& outward) {
    glm::vec3 n = glm::normalize(glm::cross(points[1] - points[0], points[2] - points[0]));
    if (glm::dot(n, outward) < 0.0f) {
        std::reverse(points.begin(), points.end());
        n = -n;
    }
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    // UV: rzut na dwie osie sciany (prawoskretnie wzgledem normalnej - tekstura nie jest odbita), 0..1.
    const glm::vec3 t1 = glm::normalize(points[1] - points[0]);
    const glm::vec3 t2 = glm::cross(n, t1);
    glm::vec2 lo(1e30f), hi(-1e30f);
    for (const auto& p : points) {
        const glm::vec2 q(glm::dot(p, t1), glm::dot(p, t2));
        lo = glm::min(lo, q);
        hi = glm::max(hi, q);
    }
    const glm::vec2 extent = glm::max(hi - lo, glm::vec2(1e-6f));
    for (const auto& p : points)
        mesh.vertices.push_back({p, n, (glm::vec2(glm::dot(p, t1), glm::dot(p, t2)) - lo) / extent});
    for (std::uint32_t i = 1; i + 1 < points.size(); ++i) {
        mesh.indices.insert(mesh.indices.end(), {base, base + i, base + i + 1});
    }
}

glm::vec3 centroid(const std::vector<glm::vec3>& points) {
    glm::vec3 c(0.0f);
    for (const auto& p : points) c += p;
    return c / static_cast<float>(points.size());
}

// Dla siatek z gladkimi normalnymi: ustawia kolejnosc trojkatow zgodnie z normalnymi wierzcholkow.
void fixWinding(MeshData& mesh) {
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto& a = mesh.vertices[mesh.indices[i]];
        const auto& b = mesh.vertices[mesh.indices[i + 1]];
        const auto& c = mesh.vertices[mesh.indices[i + 2]];
        const glm::vec3 geometric = glm::cross(b.position - a.position, c.position - a.position);
        const glm::vec3 shading = a.normal + b.normal + c.normal;
        if (glm::dot(geometric, shading) < 0.0f) std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
    }
}

} // namespace

std::string_view primitiveName(PrimitiveShape shape) {
    const auto i = static_cast<std::size_t>(shape);
    return i < kPrimitiveNames.size() ? kPrimitiveNames[i] : "Block";
}

bool primitiveFromName(std::string_view name, PrimitiveShape& out) {
    for (std::size_t i = 0; i < kPrimitiveNames.size(); ++i) {
        if (kPrimitiveNames[i] == name) {
            out = static_cast<PrimitiveShape>(i);
            return true;
        }
    }
    return false;
}

MeshData makePrimitive(PrimitiveShape shape) {
    switch (shape) {
    case PrimitiveShape::Sphere: return makeSphere();
    case PrimitiveShape::Cylinder: return makeCylinder();
    case PrimitiveShape::Wedge: return makeWedge();
    case PrimitiveShape::Plane: return makePlane();
    default: return makeBlock();
    }
}

MeshData makeBlock() {
    MeshData mesh;
    const float h = 0.5f;
    const glm::vec3 normals[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const glm::vec3& n : normals) {
        // Dwie osie prostopadle do normalnej.
        const glm::vec3 u = std::abs(n.y) > 0.5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        const glm::vec3 v = glm::cross(n, u);
        const glm::vec3 c = n * h;
        addFace(mesh, {c - u * h - v * h, c + u * h - v * h, c + u * h + v * h, c - u * h + v * h}, n);
    }
    return mesh;
}

MeshData makeWedge() {
    // Klin jak w Roblox: pelna podstawa i tylna sciana (+Z), skos od przodu-dolu do tylu-gory.
    MeshData mesh;
    const float h = 0.5f;
    const glm::vec3 bfl(-h, -h, -h), bfr(h, -h, -h), bbl(-h, -h, h), bbr(h, -h, h);
    const glm::vec3 tbl(-h, h, h), tbr(h, h, h);
    const std::vector<std::vector<glm::vec3>> faces = {
        {bfl, bfr, bbr, bbl}, // spod
        {bbl, bbr, tbr, tbl}, // tyl
        {bfl, bfr, tbr, tbl}, // skos
        {bfl, bbl, tbl},      // lewy bok
        {bfr, bbr, tbr},      // prawy bok
    };
    const glm::vec3 center(0.0f, -h / 3.0f, h / 3.0f); // wnetrze bryly
    for (const auto& f : faces) addFace(mesh, f, centroid(f) - center);
    return mesh;
}

MeshData makePlane() {
    MeshData mesh;
    const float h = 0.5f;
    addFace(mesh, {{-h, 0, -h}, {h, 0, -h}, {h, 0, h}, {-h, 0, h}}, {0, 1, 0});
    return mesh;
}

MeshData makeSphere(int slices, int stacks) {
    MeshData mesh;
    for (int st = 0; st <= stacks; ++st) {
        const float theta = kPi * static_cast<float>(st) / static_cast<float>(stacks);
        for (int sl = 0; sl <= slices; ++sl) {
            const float phi = 2.0f * kPi * static_cast<float>(sl) / static_cast<float>(slices);
            const glm::vec3 n(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi));
            mesh.vertices.push_back({n * 0.5f, n,
                                     {static_cast<float>(sl) / static_cast<float>(slices),
                                      1.0f - static_cast<float>(st) / static_cast<float>(stacks)}});
        }
    }
    const auto row = static_cast<std::uint32_t>(slices + 1);
    for (std::uint32_t st = 0; st < static_cast<std::uint32_t>(stacks); ++st) {
        for (std::uint32_t sl = 0; sl < static_cast<std::uint32_t>(slices); ++sl) {
            const std::uint32_t a = st * row + sl, b = a + 1, c = a + row, d = c + 1;
            if (st != 0) mesh.indices.insert(mesh.indices.end(), {a, c, b});
            if (st + 1 != static_cast<std::uint32_t>(stacks)) mesh.indices.insert(mesh.indices.end(), {b, c, d});
        }
    }
    fixWinding(mesh);
    return mesh;
}

MeshData makeCylinder(int slices) {
    // Os wzdluz Y, wysokosc 1, promien 0.5.
    MeshData mesh;
    const float h = 0.5f;
    for (int i = 0; i <= slices; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(slices);
        const glm::vec3 n(std::cos(a), 0.0f, std::sin(a));
        const float u = static_cast<float>(i) / static_cast<float>(slices);
        mesh.vertices.push_back({glm::vec3(n.x * h, -h, n.z * h), n, {u, 0.0f}});
        mesh.vertices.push_back({glm::vec3(n.x * h, h, n.z * h), n, {u, 1.0f}});
    }
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(slices); ++i) {
        const std::uint32_t b0 = i * 2, t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
        mesh.indices.insert(mesh.indices.end(), {b0, t0, t1, b0, t1, b1});
    }
    fixWinding(mesh);

    // Denka: plaskie sciany.
    std::vector<glm::vec3> top, bottom;
    for (int i = 0; i < slices; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(slices);
        top.emplace_back(std::cos(a) * h, h, std::sin(a) * h);
        bottom.emplace_back(std::cos(a) * h, -h, std::sin(a) * h);
    }
    addFace(mesh, top, {0, 1, 0});
    addFace(mesh, bottom, {0, -1, 0});
    return mesh;
}

} // namespace kaput::geometry
