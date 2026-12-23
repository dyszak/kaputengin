#pragma once

// Daleki las bez instancji (ROADMAP 1.11): regula wyboru reprezentacji i format danych - bez Vulkan, testowane w
// tests/. Te same wzory sa w shaderach: common/forest_proxy.glsl (wybor, wypiekanie) i common/cluster.glsl (format,
// marsz promienia); zmieniaj oba.
//
// Chunk 256 m ma trzy poziomy kolumn korony: 2 / 4 / 8 m, po 16 x 16 kolumn na wezel (32 / 64 / 128 m), razem 84 wezly.
// Kolumna to jeden odcinek [dol, gora] korony. Wezel jest rysowany, gdy jego kolumna jest na ekranie nie wieksza niz
// prog, a wezel nadrzedny jeszcze nie moze go zastapic - dokladnie jedna postac pokrywa kazde miejsce.

#include <glm/glm.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace kaput::world {

inline constexpr float kForestProxyColumn = 2.0f; // m, kolumna poziomu 0 (poziom l: 2^l razy szersza)
inline constexpr int kForestProxyLevels = 3;
inline constexpr int kForestProxyColumns = 16; // kolumn na bok wezla
inline constexpr int kForestProxyNodes = 64 + 16 + 4;
inline constexpr int kForestProxyNone = kForestProxyLevels; // chunk bez proxy: rysuja drzewa

inline constexpr int forestProxyFirstNode(int level) { return level == 0 ? 0 : level == 1 ? 64 : 80; }
inline constexpr int forestProxyNodesPerSide(int level) { return 8 >> level; }
inline constexpr float forestProxyNodeSize(int level) { return kForestProxyColumn * kForestProxyColumns * float(1 << level); }

// Kiedy proxy zastepuje drzewa (m).
struct ForestProxyRule {
    float switchDistance = 1285.0f; // od tej odleglosci kolumna 2 m miesci sie w progu (2^l razy dalej - poziom l)
    float minDistance = 350.0f;     // blizej (zasieg cieni) proxy nie zastepuje drzew z wyboru
    float treeDistance = 1500.0f;   // drzewa koncza sie tutaj - dalej zawsze proxy
};
// proj = projection[1][1], height = wysokosc obrazu sceny (px). Prog w pikselach obrazu 1080p; przy wiekszej
// rozdzielczosci ten sam kat (inaczej 4K trzymaloby drzewa dwa razy dalej), przy mniejszej - ten sam rozmiar w px.
[[nodiscard]] inline float forestProxySwitchDistance(float proj, float height, float pixels) {
    const float threshold = std::max(pixels, 0.05f) * std::max(1.0f, height / 1080.0f);
    return kForestProxyColumn * proj * height * 0.5f / threshold;
}

// Odleglosc kamery (wzgledem naroznika chunka) od pudelka wezla: x - najblizszy, y - najdalszy punkt. Pudelko: obrys
// wezla + margines korony, wysokosc calego chunka (heights) - pudelka poziomow sa zagniezdzone, wiec regula jest
// monotoniczna.
[[nodiscard]] inline glm::vec2 forestProxyDistances(const glm::vec3& camera, int level, int x, int z, float margin,
                                                    const glm::vec2& heights) {
    const float size = forestProxyNodeSize(level);
    const glm::vec3 lo(static_cast<float>(x) * size - margin, heights.x, static_cast<float>(z) * size - margin);
    const glm::vec3 hi(static_cast<float>(x + 1) * size + margin, heights.y, static_cast<float>(z + 1) * size + margin);
    return {glm::length(glm::clamp(camera, lo, hi) - camera),
            glm::length(glm::max(glm::abs(lo - camera), glm::abs(hi - camera)))};
}
// Czy poziom level wystarcza w tym wezle. finest = najdrobniejszy poziom w buforze chunka (drzewa zastepuje on, takze
// gdy jest grubszy niz poziom 0 - np. tuz po zmianie rozdzielczosci).
[[nodiscard]] inline bool forestProxyAllowed(const ForestProxyRule& r, int level, int finest, const glm::vec2& distances) {
    if (level >= kForestProxyLevels) return false;
    const float required = level <= finest ? r.switchDistance : r.switchDistance * static_cast<float>(1 << level);
    if (distances.x > std::min(r.minDistance, r.treeDistance) && distances.x >= required) return true;
    return level <= finest && distances.y > r.treeDistance;
}
// Wezel poziomu level >= finest rysowany: sam wystarcza, a rodzic jeszcze nie.
[[nodiscard]] inline bool forestProxyDrawn(const ForestProxyRule& r, const glm::vec3& camera, int level, int x, int z,
                                           int finest, float margin, const glm::vec2& heights) {
    return forestProxyAllowed(r, level, finest, forestProxyDistances(camera, level, x, z, margin, heights)) &&
           !forestProxyAllowed(r, level + 1, finest, forestProxyDistances(camera, level + 1, x / 2, z / 2, margin, heights));
}
// Komorka 32 m bez drzew: zastepuje je proxy takze w sasiednich komorkach (obrys powiekszony o komorke - korona drzewa
// z tej komorki siega sasiedniej, ktora jeszcze rysuje drzewa). Zasieg drzew sprawdza sie osobno.
[[nodiscard]] inline bool forestProxyHidesTrees(const ForestProxyRule& r, const glm::vec3& camera, int cx, int cz, int finest,
                                                float margin, const glm::vec2& heights) {
    if (finest >= kForestProxyLevels) return false;
    const float d = forestProxyDistances(camera, finest, cx >> finest, cz >> finest, margin + 32.0f, heights).x;
    return d > std::min(r.minDistance, r.treeDistance) && d >= r.switchDistance;
}

// Czy wezel ma strone (jakas komorka z drzewami pod nim; mask = world::forestProxyCells).
[[nodiscard]] inline bool forestProxyOccupied(std::uint64_t mask, int level, int x, int z) {
    const int n = 1 << level;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i)
            if ((mask >> ((z * n + j) * 8 + x * n + i)) & 1u) return true;
    return false;
}
// Liczba stron (256 kolumn) poziomow >= finest.
[[nodiscard]] inline int forestProxyPages(std::uint64_t mask, int finest) {
    int pages = 0;
    for (int l = finest; l < kForestProxyLevels; ++l)
        for (int z = 0; z < forestProxyNodesPerSide(l); ++z)
            for (int x = 0; x < forestProxyNodesPerSide(l); ++x) pages += forestProxyOccupied(mask, l, x, z) ? 1 : 0;
    return pages;
}

// Kolumna (32 bity): gora 8 b (ulamek zakresu wysokosci wezla), grubosc 6 b (tez ulamek, w gore; 0 = pusta), normalna
// korony z gory xz 5 + 5 b (y >= 0 z dlugosci), gatunek 3 b (geometry::TreeType), odcien 4 b, pien 1 b (kolumna siega
// ziemi, nizej kora).
struct ForestColumn {
    float bottom = 0.0f, top = 0.0f; // m od podstawy wezla
    glm::vec2 normal{0.0f};          // xz
    std::uint32_t type = 0;
    float tint = 0.0f;
    bool trunk = false;
};
[[nodiscard]] inline std::uint32_t encodeForestColumn(const ForestColumn& c, float range) {
    const float r = std::max(range, 1e-3f);
    const auto top = static_cast<std::uint32_t>(std::clamp(std::ceil(c.top / r * 255.0f - 1e-3f), 0.0f, 255.0f));
    const float quantized = static_cast<float>(top) / 255.0f * r;
    const auto thickness = static_cast<std::uint32_t>(std::clamp(std::ceil((quantized - c.bottom) / r * 63.0f - 1e-3f), 1.0f, 63.0f));
    const auto axis = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 15.0f) + 15); };
    const auto tint = static_cast<std::uint32_t>(std::lround(std::clamp(c.tint, 0.0f, 1.0f) * 15.0f));
    return top | (thickness << 8) | (axis(c.normal.x) << 14) | (axis(c.normal.y) << 19) | ((c.type & 7u) << 24) | (tint << 27) |
           (c.trunk ? 0x80000000u : 0u);
}
[[nodiscard]] inline ForestColumn decodeForestColumn(std::uint32_t bits, float range) {
    ForestColumn c;
    c.top = static_cast<float>(bits & 255u) / 255.0f * range;
    c.bottom = std::max(c.top - static_cast<float>((bits >> 8) & 63u) / 63.0f * range, 0.0f);
    c.normal = glm::vec2(static_cast<float>((bits >> 14) & 31u), static_cast<float>((bits >> 19) & 31u)) / 15.0f - 1.0f;
    c.type = (bits >> 24) & 7u;
    c.tint = static_cast<float>((bits >> 27) & 15u) / 15.0f;
    c.trunk = (bits >> 31) != 0;
    return c;
}

} // namespace kaput::world
