#include "kaput/world/FloatingOrigin.h"

namespace kaput::world {

FloatingOrigin::FloatingOrigin(double rebaseDistance, double snap)
    : m_rebaseDistance(rebaseDistance), m_snap(snap > 0.0 ? snap : 1.0) {}

bool FloatingOrigin::update(const WorldPos& focus) {
    // Wysokosc (Y) ma ograniczony zakres, wiec przesuwamy tylko w plaszczyznie XZ.
    const double dx = focus.x - m_origin.x;
    const double dz = focus.z - m_origin.z;
    if (dx * dx + dz * dz <= m_rebaseDistance * m_rebaseDistance) return false;

    m_origin = {std::floor(focus.x / m_snap) * m_snap, 0.0, std::floor(focus.z / m_snap) * m_snap};
    ++m_rebaseCount;
    return true;
}

} // namespace kaput::world
