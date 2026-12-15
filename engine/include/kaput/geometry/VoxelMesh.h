#pragma once

#include "kaput/geometry/ClusterMesh.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

// Woksele dla daleka (ROADMAP 1.10): zasob klastrowy wypiekany do rzadkich wokseli w kilku rozdzielczosciach.
// Instancja daleko od kamery (woksel poziomu <= prog w px) jest rysowana promieniami przez siatke wokseli zamiast
// trojkatami (cluster_voxel.comp, ten sam bufor widocznosci). Korona ma wtedy objetosc: normalna woksela miesza
// powierzchnie lisci z elipsoida korony i gradientem gestosci, kolor z rodzaju powierzchni (kora / liscie / igly).
// Woksel o kryciu a zostaje z prawdopodobienstwem a (deterministyczny skrot) jako pelna komorka: oczekiwane
// pokrycie jak w zrodle, marsz promienia czyta tylko maski (koszt), TAA usrednia wzor (woksele <= ~1 px).
//
// Uklad = bufory GPU (ClusterRenderer: pula wokseli, common/cluster.glsl: VoxelLevel), bez wskaznikow:
//   poziom: siatka cegielek dims (gesta, indeks cegielki albo kVoxelEmpty) + tablica cegielek;
//   cegielka 4 x 4 x 4: maska 64 bitow (bit = x + 4y + 16z), woksele obecne kolejno od dataOffset.
namespace kaput::geometry {

inline constexpr std::uint32_t kVoxelBrick = 4;           // woksele na krawedz cegielki
inline constexpr std::uint32_t kVoxelEmpty = 0xFFFFFFFFu; // pusta komorka siatki cegielek
inline constexpr std::uint32_t kVoxelMaxLevels = 8;

struct VoxelLevel {
    glm::vec4 origin{0.0f};    // xyz: naroznik siatki (uklad siatki), w: rozmiar woksela
    glm::uvec4 dims{0u};       // xyz: cegielki w osiach, w: ciasne pudelko obecnych wokseli - poczatek (x | y << 10 | z << 20)
    std::uint32_t gridOffset = 0;  // pierwsza komorka w VoxelMesh::grid
    std::uint32_t brickOffset = 0; // pierwsza cegielka w VoxelMesh::bricks
    std::uint32_t brickCount = 0;
    std::uint32_t occupiedEnd = 0; // koniec ciasnego pudelka (woksel za ostatnim obecnym, jak dims.w)
};
static_assert(sizeof(VoxelLevel) == 48);

struct VoxelBrick {
    std::uint32_t maskLo = 0, maskHi = 0; // obecne woksele
    std::uint32_t dataOffset = 0;         // pierwszy woksel w VoxelMesh::voxels
    std::uint32_t position = 0;           // cegielka w siatce poziomu: x | y << 10 | z << 20
};
static_assert(sizeof(VoxelBrick) == 16);

// Woksel (32 bity): normalna (oktaedr 2 x 8 bitow), krycie 8 bitow, AO 4 bity, powierzchnia 4 bity
// (TreeSurface: 0 kora, 3 liscie, 4 igly; kVoxelSurfaceNone = siatka bez danych drzew - kolor instancji).
inline constexpr std::uint32_t kVoxelSurfaceNone = 15;
struct VoxelSample {
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float opacity = 0.0f; // krycie na drodze dlugosci woksela (0..1)
    float ao = 1.0f;
    std::uint32_t surface = kVoxelSurfaceNone;
};
[[nodiscard]] std::uint32_t encodeVoxel(const VoxelSample& v);
[[nodiscard]] VoxelSample decodeVoxel(std::uint32_t bits);

struct VoxelMesh {
    std::vector<VoxelLevel> levels; // 0 = najdrobniejszy, kolejne 2x wieksze woksele
    std::vector<std::uint32_t> grid;
    std::vector<VoxelBrick> bricks;
    std::vector<std::uint32_t> voxels;
    [[nodiscard]] bool empty() const { return levels.empty(); }
    [[nodiscard]] std::size_t bytes() const {
        return levels.size() * sizeof(VoxelLevel) + grid.size() * 4 + bricks.size() * sizeof(VoxelBrick) + voxels.size() * 4;
    }
};

struct VoxelBuildOptions {
    std::uint32_t resolution = 64; // woksele wzdluz najdluzszej osi na poziomie 0 (wielokrotnosc 4)
    std::uint32_t levels = 5;      // poziomy (kazdy 2x wiekszy woksel), najwyzej do 1 cegielki
    float samplesPerVoxel = 32.0f;  // probki powierzchni na pole sciany woksela (wypiekanie)
    float minOpacity = 0.02f;      // ponizej - woksel pusty
};

// Wypieka woksele z geometrii oryginalnej (poziom 0 hierarchii klastrow; drzewa - dane z ClusterMesh::extra).
// Czyste obliczenia CPU (JobSystem), deterministyczne.
[[nodiscard]] VoxelMesh buildVoxelMesh(const ClusterMesh& mesh, const VoxelBuildOptions& options = {});

// Woksel poziomu (wspolrzedne w wokselach poziomu) albo brak - jak odczyt w shaderach.
[[nodiscard]] std::optional<std::uint32_t> voxelAt(const VoxelMesh& mesh, std::uint32_t level, glm::ivec3 voxel);

// Promien przez poziom (uklad siatki): pierwszy obecny woksel (pelna komorka) w ciasnym pudelku poziomu - parametr t
// wejscia w komorke (pozycja = origin + dir * t) i dane woksela. Referencja dla voxelMarch (common/cluster.glsl).
struct VoxelHit {
    float t = 0.0f;
    glm::ivec3 voxel{0};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float ao = 1.0f;
    std::uint32_t surface = kVoxelSurfaceNone;
};
[[nodiscard]] std::optional<VoxelHit> voxelRaycast(const VoxelMesh& mesh, std::uint32_t level, const glm::vec3& origin,
                                                   const glm::vec3& dir);

} // namespace kaput::geometry
