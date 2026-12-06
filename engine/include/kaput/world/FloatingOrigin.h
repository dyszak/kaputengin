#pragma once

#include "kaput/world/WorldTypes.h"

namespace kaput::world {

// Floating origin: wszystko co trafia na GPU jest liczone wzgledem punktu "origin",
// ktory podaza za kamera. Dzieki temu wspolrzedne float pozostaja male nawet
// setki kilometrow od srodka swiata (brak drgan geometrii i kamery).
class FloatingOrigin {
public:
    // rebaseDistance - jak daleko kamera moze odjechac od origin zanim go przesuniemy.
    // snap - origin jest wyrownywany do tej siatki (np. rozmiar chunka).
    explicit FloatingOrigin(double rebaseDistance = 2048.0, double snap = kDefaultChunkSize);

    // Zwraca true, jesli origin zostal przesuniety w tej klatce.
    bool update(const WorldPos& focus);

    [[nodiscard]] const WorldPos& origin() const { return m_origin; }

    [[nodiscard]] glm::vec3 toLocal(const WorldPos& world) const { return glm::vec3(world - m_origin); }
    [[nodiscard]] WorldPos toWorld(const glm::vec3& local) const { return m_origin + WorldPos(local); }

    [[nodiscard]] std::uint64_t rebaseCount() const { return m_rebaseCount; }

private:
    WorldPos m_origin{0.0};
    double m_rebaseDistance;
    double m_snap;
    std::uint64_t m_rebaseCount = 0;
};

} // namespace kaput::world
