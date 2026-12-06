#include "kaput/math/Frustum.h"

namespace kaput {

Frustum Frustum::fromMatrix(const glm::mat4& m) {
    // Metoda Gribba/Hartmanna. glm przechowuje macierze kolumnowo: m[kolumna][wiersz].
    auto row = [&](int r) { return glm::vec4(m[0][r], m[1][r], m[2][r], m[3][r]); };
    const glm::vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);

    Frustum f;
    f.planes[0] = r3 + r0; // lewa
    f.planes[1] = r3 - r0; // prawa
    f.planes[2] = r3 + r1; // dolna
    f.planes[3] = r3 - r1; // gorna
    // Glebia clip-space w zakresie [0, w] (Vulkan, GLM_FORCE_DEPTH_ZERO_TO_ONE).
    // Przy reverse-Z te dwie plaszczyzny zamieniaja sie rolami (bliska/daleka), ale test jest ten sam.
    f.planes[4] = r2;      // z >= 0
    f.planes[5] = r3 - r2; // z <= w

    for (auto& p : f.planes) {
        const float len = glm::length(glm::vec3(p));
        if (len > 0.0f) p /= len;
    }
    return f;
}

bool Frustum::intersectsAabb(const glm::vec3& min, const glm::vec3& max) const {
    for (const auto& p : planes) {
        // "p-vertex": naroznik AABB najdalej w kierunku normalnej plaszczyzny.
        const glm::vec3 positive(p.x >= 0.0f ? max.x : min.x,
                                 p.y >= 0.0f ? max.y : min.y,
                                 p.z >= 0.0f ? max.z : min.z);
        if (glm::dot(glm::vec3(p), positive) + p.w < 0.0f) return false;
    }
    return true;
}

} // namespace kaput
