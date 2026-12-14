#pragma once

#include "kaput/geometry/MeshData.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <string>
#include <vector>

// Wirtualna geometria (ROADMAP 1.7): siatka podzielona na klastry (<= 128 trojkatow) z hierarchia uproszczen
// (DAG: grupy sasiednich klastrow upraszczane razem, granice grup zablokowane -> brak dziur miedzy poziomami).
// Uklad struktur = uklad buforow GPU (std430), bez wskaznikow; zapis binarny = cache na dysku.
//
// Wybor ciecia hierarchii (CPU: selectClusters, GPU: ten sam test): klaster jest rysowany, gdy
//   blad rzutowany jego rodzica (parentSphere/parentError) > prog  i  jego wlasny (lodSphere/lodError) <= prog.
// Blad rzutowany (projectedError) rosnie od klastra do rodzica, wiec ciecie jest spojne: kazdy fragment
// powierzchni dokladnie raz, bez dziur i podwojnych klastrow.
namespace kaput::geometry {

inline constexpr std::uint32_t kClusterMaxTriangles = 128;
inline constexpr std::uint32_t kClusterMaxVertices = 128;
inline constexpr float kClusterTerminalError = 3.0e38f; // rodzic grupy koncowej (nie da sie juz uproscic)

struct MeshCluster {
    glm::vec4 bounds;       // sfera do odrzucania (xyz = srodek, w = promien), uklad siatki
    glm::vec4 lodSphere;    // sfera bledu klastra (grupa, z ktorej powstal; oryginal: jego sfera, blad 0)
    glm::vec4 parentSphere; // sfera bledu rodzica (uproszczenie grupy klastra)
    float lodError = 0.0f;  // blad geometryczny klastra (m w ukladzie siatki)
    float parentError = 0.0f; // blad rodzica (kClusterTerminalError: brak rodzica)
    std::uint32_t vertexOffset = 0;   // pierwszy wpis w ClusterMesh::clusterVertices
    std::uint32_t triangleOffset = 0; // pierwszy bajt w ClusterMesh::clusterTriangles (3 na trojkat)
    std::uint32_t vertexCount = 0;
    std::uint32_t triangleCount = 0;
    std::uint32_t group = 0;          // grupa, do ktorej nalezy (jej uproszczenie = rodzic)
    std::int32_t refined = -1;        // grupa bardziej szczegolowa, z ktorej powstal (-1: geometria oryginalna)
    glm::vec4 cone{0.0f, 0.0f, 1.0f, 2.0f}; // stozek normalnych: xyz = os, w = cos odciecia (>= 1: bez odrzucania)
};
static_assert(sizeof(MeshCluster) == 96);

struct ClusterGroup {
    glm::vec4 sphere;               // sfera bledu uproszczenia grupy (= rodzic jej klastrow)
    float error = 0.0f;             // kClusterTerminalError dla grup koncowych
    std::uint32_t clusterOffset = 0; // klastry grupy: clusters[clusterOffset, +clusterCount)
    std::uint32_t clusterCount = 0;
    std::int32_t depth = 0;         // poziom DAG (0 = geometria oryginalna)
};
static_assert(sizeof(ClusterGroup) == 32);

// Wezel BVH grup (jedno drzewo na poziom DAG; korzenie = wezly 0..levelCount-1). Sfera i blad obejmuja
// najgorszy przypadek poddrzewa: gdy jego blad rzutowany <= prog, zadna grupa ponizej nie jest rysowana.
struct ClusterNode {
    glm::vec4 sphere;
    float error = 0.0f;
    std::int32_t group = -1;        // lisc: indeks grupy; wezel wewnetrzny: -1
    std::uint32_t childOffset = 0;  // wezel wewnetrzny: dzieci nodes[childOffset, +childCount)
    std::uint32_t childCount = 0;
};
static_assert(sizeof(ClusterNode) == 32);

struct ClusterMesh {
    std::vector<Vertex> vertices;                 // wierzcholki (wspolne dla wszystkich poziomow)
    std::vector<glm::vec4> extra;                 // opcjonalne dane wierzcholka (pusty albo jak vertices; drzewa: wiatr)
    std::vector<std::uint32_t> clusterVertices;   // per klaster: indeksy do vertices
    std::vector<std::uint8_t> clusterTriangles;   // per klaster: trojkaty (indeksy lokalne, 3 bajty)
    std::vector<MeshCluster> clusters;
    std::vector<ClusterGroup> groups;
    std::vector<ClusterNode> nodes;
    std::uint32_t levelCount = 0;
    glm::vec4 bounds{0.0f};                       // sfera calej siatki
    std::uint32_t sourceTriangles = 0;            // trojkaty siatki wejsciowej (= poziom 0)
};

struct ClusterBuildOptions {
    std::uint32_t maxTriangles = kClusterMaxTriangles; // 4..128
    std::uint32_t nodeWidth = 8;                        // dzieci wezla BVH grup
    // Dane dodatkowe wierzcholkow (ClusterMesh::extra; pusty = bez) - kopiowane takze do kopii elementow lisci.
    std::span<const glm::vec4> extra;
    // Elementy rozlaczne - liscie, igly (1.9): flaga na wierzcholek (pusty = brak). Trojkat z trzema oflagowanymi
    // wierzcholkami nalezy do elementu (spojna skladowa bez wspolnych wierzcholkow ze zwykla geometria). Zamiast
    // zwijania krawedzi kazdy poziom hierarchii zostawia co drugi element (losowo, deterministycznie) powiekszony
    // sqrt(2) razy wokol srodka - ta sama powierzchnia, korona nie rzednie z odlegloscia. Kopie elementow na kolejne
    // poziomy sa dopisywane na koncu vertices (srednio drugie tyle wierzcholkow lisci).
    std::span<const std::uint8_t> foliage;
    float foliageErrorScale = 0.3f; // blad poziomu = rozmiar powiekszonego elementu x skala
};

// Dzieli siatke na klastry i buduje hierarchie uproszczen (meshoptimizer clusterlod). Czyste obliczenia
// (bez GPU), mozna wolac w watkach JobSystem.
[[nodiscard]] ClusterMesh buildClusterMesh(const MeshData& mesh, const ClusterBuildOptions& options = {});

// Blad rzutowany sfery bledu jako ulamek wysokosci ekranu (x wysokosc w px = piksele). proj = projection[1][1],
// znear > 0. Ignoruje znieksztalcenie perspektywy (niezmienniczy wzgledem obrotu - monotoniczny w DAG).
[[nodiscard]] inline float clusterProjectedError(const glm::vec4& sphere, float error, const glm::vec3& camera, float proj,
                                                 float znear) {
    if (error >= kClusterTerminalError) return kClusterTerminalError;
    const float d = glm::length(glm::vec3(sphere) - camera) - sphere.w;
    return error / (d > znear ? d : znear) * (proj * 0.5f);
}

struct ClusterView {
    glm::vec3 camera{0.0f}; // pozycja kamery w ukladzie siatki
    float proj = 1.0f;      // projection[1][1]
    float znear = 0.1f;
    float threshold = 1.0f / 1080.0f; // prog bledu: ulamek wysokosci ekranu (1 px przy 1080p)
};

// Ciecie hierarchii dla widoku (referencja dla GPU): indeksy klastrow do narysowania, przejscie BVH grup.
[[nodiscard]] std::vector<std::uint32_t> selectClusters(const ClusterMesh& mesh, const ClusterView& view);
[[nodiscard]] std::uint32_t clusterTriangleCount(const ClusterMesh& mesh, std::span<const std::uint32_t> clusters);

// Zapis / odczyt binarny (cache zasobow; naglowek z wersja formatu - inna wersja = nieudany odczyt).
[[nodiscard]] std::vector<std::uint8_t> serializeClusterMesh(const ClusterMesh& mesh);
[[nodiscard]] bool deserializeClusterMesh(std::span<const std::uint8_t> data, ClusterMesh& out);
bool saveClusterMesh(const ClusterMesh& mesh, const std::string& path);
[[nodiscard]] bool loadClusterMesh(const std::string& path, ClusterMesh& out);

} // namespace kaput::geometry
