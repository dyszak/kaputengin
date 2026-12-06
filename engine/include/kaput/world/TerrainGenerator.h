#pragma once

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace kaput::world {

struct TerrainSettings {
    std::uint32_t seed = 1337;
    double baseHeight = 0.0;      // poziom morza = 0
    double amplitude = 300.0;     // metry
    double frequency = 1.0 / 1800.0;
    int octaves = 6;
    double lacunarity = 2.0;
    double gain = 0.5;
    double ridgeWeight = 0.6;     // udzial grzbietow gorskich
};

// Proceduralny, deterministyczny generator wysokosci terenu (Perlin fBm + grzbiety).
// Bezstanowy po konstrukcji -> bezpieczny do wywolywania z wielu watkow naraz.
class TerrainGenerator {
public:
    explicit TerrainGenerator(const TerrainSettings& settings = {});

    [[nodiscard]] double heightAt(double x, double z) const;
    [[nodiscard]] glm::vec3 normalAt(double x, double z, double epsilon) const;

    [[nodiscard]] const TerrainSettings& settings() const { return m_settings; }

    // Szum gradientowy 2D w zakresie ok. [-1, 1].
    [[nodiscard]] double noise(double x, double y) const;

private:
    [[nodiscard]] double fbm(double x, double y, int octaves) const;
    [[nodiscard]] double ridged(double x, double y, int octaves) const;

    TerrainSettings m_settings;
    std::array<std::uint8_t, 512> m_perm{};
};

} // namespace kaput::world
