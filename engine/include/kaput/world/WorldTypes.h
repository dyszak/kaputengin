#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>

namespace kaput::world {

// Pozycje w swiecie trzymamy w double (glm::dvec3) - przy float precyzja
// konczy sie juz kilka kilometrow od srodka mapy. Na GPU wysylamy tylko pozycje
// wzgledem "floating origin" (patrz FloatingOrigin.h).
using WorldPos = glm::dvec3;

inline constexpr double kDefaultChunkSize = 256.0; // metry

// Wspolrzedne chunka na siatce XZ swiata.
struct ChunkCoord {
    std::int32_t x = 0;
    std::int32_t z = 0;

    friend bool operator==(const ChunkCoord&, const ChunkCoord&) = default;
};

struct ChunkCoordHash {
    std::size_t operator()(const ChunkCoord& c) const noexcept {
        const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x)) << 32) |
                                  static_cast<std::uint32_t>(c.z);
        return std::hash<std::uint64_t>{}(key);
    }
};

inline ChunkCoord chunkCoordFromWorld(const WorldPos& p, double chunkSize = kDefaultChunkSize) {
    return {static_cast<std::int32_t>(std::floor(p.x / chunkSize)),
            static_cast<std::int32_t>(std::floor(p.z / chunkSize))};
}

// Lewy-dolny (min X, min Z) naroznik chunka w przestrzeni swiata.
inline WorldPos chunkOrigin(ChunkCoord c, double chunkSize = kDefaultChunkSize) {
    return {static_cast<double>(c.x) * chunkSize, 0.0, static_cast<double>(c.z) * chunkSize};
}

} // namespace kaput::world
