#pragma once

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace kaput {

// Wirtualna mapa cieni slonca (VSM, ROADMAP 1.12): poziomy (clipmapa) wokol kamery, kazdy podzielony na strony. Strona ma
// stala tozsamosc w swiecie (numer bezwzgledny w ukladzie swiatla), wiec ruch kamery ani floating origin nie zmieniaja jej
// tresci. Uklad i liczby jak w shaders/common/shadow_pages.glsl (zmieniaj oba).
namespace vsm {
inline constexpr std::uint32_t kLevels = 10;
inline constexpr std::uint32_t kWindow = 64;     // strony na bok okna poziomu
inline constexpr std::uint32_t kPageSize = 128;  // teksele strony w puli
inline constexpr std::uint32_t kPageBorder = 4;  // obwodka z kazdej strony (PCF nie wychodzi ze strony)
inline constexpr std::uint32_t kPageContent = kPageSize - 2 * kPageBorder;
inline constexpr std::uint32_t kSlots = kLevels * kWindow * kWindow;
inline constexpr double kFinestTexel = 1.0 / 128.0; // m; poziom k: kFinestTexel * 2^k
inline constexpr double kDepthRange = 32768.0;      // m wzdluz promienia slonca (wspolny zakres glebi)
inline constexpr double kDepthSnap = 2048.0;
inline constexpr std::uint32_t kForestLevel = 7;     // od tego poziomu (teksel 1 m) cien lasu rzucaja kolumny koron (1.12b)
                                                     // (drobniejszego, gdy ten zaczyna sie dopiero za zasiegiem drzew)
inline constexpr double kMaxDistance = 8000.0;       // m, najdalszy zasieg cieni (zakres glebi i okna poziomow)
} // namespace vsm

[[nodiscard]] inline double shadowClipTexel(std::uint32_t level) { return vsm::kFinestTexel * static_cast<double>(1u << level); }
[[nodiscard]] inline double shadowClipPage(std::uint32_t level) { return shadowClipTexel(level) * vsm::kPageContent; }

// Uklad jednego poziomu dla GPU: pozycja renderowania p -> teksele od poczatku okna: (dot(x.xyz, p) + x.w, dot(y.xyz, p) + y.w).
struct ShadowClipLevel {
    glm::vec4 x{0.0f}, y{0.0f};
    glm::ivec2 origin{0}; // numer bezwzgledny pierwszej strony okna
};

// Uklad swiatla (staly, dopoki slonce sie nie ruszy) i okna poziomow wokol kamery. update co klatke.
class ShadowClipmap {
public:
    // sun: kierunek DO slonca. true = tresc wszystkich stron niewazna (slonce, zakres glebi, pierwsza klatka).
    bool update(const glm::vec3& sun, const glm::dvec3& camera, const glm::dvec3& floatingOrigin);
    void invalidate() { m_valid = false; }

    [[nodiscard]] const std::array<ShadowClipLevel, vsm::kLevels>& levels() const { return m_levels; }
    [[nodiscard]] const glm::vec4& depthRow() const { return m_depth; } // p -> glebia (reverse-Z, blizej slonca = 1)
    [[nodiscard]] const glm::dvec3& sun() const { return m_sun; }       // kierunek uzywany przez strony
    // Zakres stron (wzgledem okna, moze wystawac poza [0, kWindow)) kuli w przestrzeni renderowania, z zapasem obwodki.
    [[nodiscard]] glm::ivec4 pageRect(std::uint32_t level, const glm::vec3& center, float radius) const;

private:
    bool m_valid = false;
    glm::dvec3 m_sun{0.0, 1.0, 0.0}, m_right{1.0, 0.0, 0.0}, m_up{0.0, 0.0, 1.0};
    double m_depthCenter = 0.0;
    std::array<ShadowClipLevel, vsm::kLevels> m_levels{};
    glm::vec4 m_depth{0.0f};
};

// Poziom dla odbiorcy w odleglosci d (m) od kamery: teksel mapy <= piksel / quality. pixelAngle = 2 / (projekcja[1][1] * wysokosc).
[[nodiscard]] std::uint32_t shadowClipLevel(float distance, float pixelAngle, float quality);
// Miejsce strony w tablicy (toroidalnie wg numeru bezwzglednego) - strony zostaja na miejscu, gdy okno sie przesuwa.
[[nodiscard]] std::uint32_t shadowPageSlot(std::uint32_t level, glm::ivec2 absolutePage);

} // namespace kaput
