#pragma once

#include "kaput/math/Frustum.h"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace kaput {

// Cienie kaskadowe (CSM) slonca. Wszystko w przestrzeni renderowania (wzgledem floating origin).
// Kaskady sa kulami opisanymi na kawalkach bryly kamery (staly rozmiar przy obrocie kamery), a ich
// srodki przesuwane o cale teksele mapy cieni - cienie nie "migocza", gdy kamera sie rusza.
struct ShadowCascadeDesc {
    glm::mat4 view{1.0f};        // macierz widoku kamery
    float fovYRadians = 1.2f;
    float aspect = 16.0f / 9.0f;
    float nearPlane = 0.5f;      // poczatek pierwszej kaskady
    float distance = 300.0f;     // zasieg cieni (koniec ostatniej kaskady)
    glm::vec3 sunDirection{0.4f, 0.8f, 0.3f}; // kierunek DO slonca
    std::uint32_t mapSize = 2048;
    float lambda = 0.75f;        // 0 = podzial rowny, 1 = logarytmiczny
    float casterMargin = 300.0f; // ile metrow "za" kaskada (w strone slonca) lapiemy obiekty rzucajace cien
};

struct ShadowCascades {
    static constexpr int kCount = 4;
    std::array<glm::mat4, kCount> viewProj{};  // reverse-Z: blisko slonca = 1
    std::array<Frustum, kCount> casterFrustum{}; // do odrzucania obiektow (bez plaszczyzny od strony slonca)
    glm::vec4 splits{0.0f}; // dalekie granice kaskad (odleglosc od kamery)
    glm::vec4 texel{0.0f};  // rozmiar teksela w metrach
};

ShadowCascades computeShadowCascades(const ShadowCascadeDesc& desc);

// Kaskady (bity), w ktorych cien kuli moze byc widoczny w kadrze - referencja CPU dla shaders/common/shadow_cull.glsl
// (zmieniaj oba). Zachowawczo: cien to odcinek od kuli wzdluz -slonce; dla drzew (foliage) kaskady dalsze niz caly cien do
// kFoliageShadowReach m w pionie sa pomijane (blizsze go maja). viewProj, camera - kamera, przestrzen renderowania.
inline constexpr float kFoliageShadowReach = 40.0f;
[[nodiscard]] std::uint32_t shadowReceiverMask(const ShadowCascades& cascades, const glm::mat4& viewProj, const glm::vec3& camera,
                                               const glm::vec3& sunDirection, const glm::vec3& center, float radius, bool foliage);

} // namespace kaput
