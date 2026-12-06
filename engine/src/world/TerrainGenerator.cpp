#include "kaput/world/TerrainGenerator.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>

namespace kaput::world {
namespace {

double fade(double t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); }
double lerp(double a, double b, double t) { return a + (b - a) * t; }

double smoothstep(double edge0, double edge1, double x) {
    const double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double grad(std::uint8_t hash, double x, double y) {
    switch (hash & 7) {
    case 0: return x + y;
    case 1: return -x + y;
    case 2: return x - y;
    case 3: return -x - y;
    case 4: return x;
    case 5: return -x;
    case 6: return y;
    default: return -y;
    }
}

} // namespace

TerrainGenerator::TerrainGenerator(const TerrainSettings& settings) : m_settings(settings) {
    std::array<std::uint8_t, 256> p{};
    std::iota(p.begin(), p.end(), std::uint8_t{0});

    // Wlasny Fisher-Yates na mt19937 (std::shuffle nie jest deterministyczny
    // pomiedzy roznymi bibliotekami standardowymi - a swiat ma byc taki sam wszedzie).
    std::mt19937 rng(settings.seed);
    for (std::size_t i = p.size() - 1; i > 0; --i) {
        const std::size_t j = rng() % (i + 1);
        std::swap(p[i], p[j]);
    }
    for (std::size_t i = 0; i < 512; ++i) m_perm[i] = p[i & 255];
}

double TerrainGenerator::noise(double x, double y) const {
    const double xf0 = std::floor(x);
    const double yf0 = std::floor(y);
    const int xi = static_cast<int>(static_cast<std::int64_t>(xf0) & 255);
    const int yi = static_cast<int>(static_cast<std::int64_t>(yf0) & 255);
    const double xf = x - xf0;
    const double yf = y - yf0;
    const double u = fade(xf);
    const double v = fade(yf);

    const std::uint8_t aa = m_perm[m_perm[xi] + yi];
    const std::uint8_t ab = m_perm[m_perm[xi] + yi + 1];
    const std::uint8_t ba = m_perm[m_perm[xi + 1] + yi];
    const std::uint8_t bb = m_perm[m_perm[xi + 1] + yi + 1];

    return lerp(lerp(grad(aa, xf, yf), grad(ba, xf - 1.0, yf), u),
                lerp(grad(ab, xf, yf - 1.0), grad(bb, xf - 1.0, yf - 1.0), u), v);
}

double TerrainGenerator::fbm(double x, double y, int octaves) const {
    double sum = 0.0, amp = 1.0, norm = 0.0, f = 1.0;
    for (int i = 0; i < octaves; ++i) {
        sum += noise(x * f + i * 17.13, y * f - i * 9.71) * amp;
        norm += amp;
        f *= m_settings.lacunarity;
        amp *= m_settings.gain;
    }
    return norm > 0.0 ? sum / norm : 0.0;
}

double TerrainGenerator::ridged(double x, double y, int octaves) const {
    double sum = 0.0, amp = 1.0, norm = 0.0, f = 1.0;
    for (int i = 0; i < octaves; ++i) {
        double n = 1.0 - std::abs(noise(x * f + i * 31.7, y * f + i * 5.3));
        n *= n;
        sum += n * amp;
        norm += amp;
        f *= m_settings.lacunarity;
        amp *= m_settings.gain;
    }
    return norm > 0.0 ? sum / norm : 0.0;
}

double TerrainGenerator::heightAt(double x, double z) const {
    const auto& s = m_settings;
    const double fx = x * s.frequency;
    const double fz = z * s.frequency;

    // Kontynenty / morza: bardzo niska czestotliwosc.
    const double continent = noise(fx * 0.18 + 31.7, fz * 0.18 - 12.3);
    // Pagorki.
    const double hills = fbm(fx, fz, s.octaves);
    // Grzbiety gorskie tylko tam, gdzie jest lad.
    const double mountains = ridged(fx * 0.5 + 7.1, fz * 0.5 + 3.9, 5);
    const double mountainMask = smoothstep(0.0, 0.5, continent);

    return s.baseHeight +
           s.amplitude * (0.35 * continent + 0.25 * hills + s.ridgeWeight * mountains * mountainMask);
}

glm::vec3 TerrainGenerator::normalAt(double x, double z, double epsilon) const {
    const double hL = heightAt(x - epsilon, z);
    const double hR = heightAt(x + epsilon, z);
    const double hD = heightAt(x, z - epsilon);
    const double hU = heightAt(x, z + epsilon);
    return glm::vec3(glm::normalize(glm::dvec3(hL - hR, 2.0 * epsilon, hD - hU)));
}

} // namespace kaput::world
