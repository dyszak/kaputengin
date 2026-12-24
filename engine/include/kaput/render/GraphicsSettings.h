#pragma once

// Ustawienia jakosci grafiki (skalowalnosc, jak "Scalability" w UE): zaleza od sprzetu i gracza, nie od sceny.
// Scena opisuje wyglad (LightingSettings, PostProcessSettings), te ustawienia - ile pracy wolno wydac na GPU.
// Bez Vulkan - uzywane takze w testach.

#include <algorithm>
#include <cstdint>

namespace kaput {

enum class GraphicsQuality { Low, Medium, High, Epic, Custom };

struct GraphicsSettings {
    GraphicsQuality quality = GraphicsQuality::High;
    int msaa = 1;                       // probki MSAA sceny (1 = wylaczone; przy TAA zwykle niepotrzebne)
    float renderScale = 1.0f;           // rozdzielczosc sceny wzgledem okna (0.5 - 2.0); UI zawsze w pelnej.
                                        // < 1 z TAA = upscaling TAA (wynik w rozdzielczosci okna), bez TAA - zwykle skalowanie
    std::uint32_t shadowMapSize = 2048; // rozdzielczosc jednej kaskady cieni
    float shadowDistanceScale = 1.0f;   // mnoznik zasiegu cieni ze sceny
    bool bloom = true;                  // poswiata jasnych miejsc
    int maxLights = 512;                // swiatla punktowe/reflektory w klatce (najblizsze kamerze)
    bool screenReflections = true;      // odbicia w przestrzeni ekranu (SSR) na wodzie i w przezroczystych
    int cloudSteps = 32;                // kroki raymarchingu chmur (0 = plaska warstwa, tania)
    bool taa = true;                    // wygladzanie czasowe (TAA): krawedzie, migotanie, szum chmur i AO
    bool ssao = true;                   // przyslanianie otoczenia (SSAO): cienie w zakamarkach i przy styku obiektow
    int ssaoSamples = 12;               // probki SSAO na piksel
    float grassDistance = 70.0f;        // zasieg trawy (m), 0 = bez trawy
    float grassDensity = 45.0f;         // zdzbel na m^2 blisko kamery
    bool environmentLighting = true;    // oswietlenie z otoczenia (IBL): swiatlo i odbicia nieba z chmurami
    bool grassShadows = true;           // zdzbla rzucaja cienie (bliskie kaskady, do ~40 m)
    float minObjectSize = 0.0025f;      // odrzucanie z odleglosci: Party mniejsze na ekranie (srednica / wysokosc
                                        // ekranu) nie sa rysowane ani nie rzucaja cienia; 0 = wylaczone
    float treeDistance = 1500.0f;       // zasieg drzew (m; las w wirtualnej geometrii), 0 = bez drzew
    bool occlusionCulling = true;       // odrzucanie zaslonietych (piramida Hi-Z, dwa przebiegi): drzewa za
                                        // wzgorzami i innymi obiektami nie sa rysowane
    float clusterError = 1.0f;          // wirtualna geometria: dopuszczalny blad uproszczenia (px); wiecej = mniej trojkatow
    bool visibilityBuffer = true;       // wirtualna geometria: bufor widocznosci + cieniowanie raz na piksel (wymaga
                                        // atomikow 64-bit; bez nich klastry rysowane bezposrednio)
    float clusterShadowError = 2.0f;    // wirtualna geometria w cieniach: dopuszczalny blad (teksele mapy cieni
                                        // kaskady); wiecej = mniej trojkatow w cieniach
    bool softwareRaster = true;         // wirtualna geometria: male klastry rasteryzowane compute'em (szybciej dla
                                        // drobnych trojkatow; tylko z buforem widocznosci)
    bool partClusters = true;           // Party z domyslnym wygladem rysowane wirtualna geometria (odrzucanie na
                                        // GPU, koszt nie rosnie z liczba Partow); false = kazdy Part osobno

    friend bool operator==(const GraphicsSettings&, const GraphicsSettings&) = default;
    float foliageShadowError = 3.0f;    // wirtualna geometria: mnoznik progu cieni dla zasobow z liscmi (drzewa
                                        // geometryczne, 1.9) - liscie w mapie cieni to i tak szum; wiecej = taniej
    bool farVoxels = true;              // 1.10: dalekie drzewa jako woksele (marsz promieni przez cegielki do bufora
                                        // widocznosci) zamiast trojkatow mniejszych od piksela: pelne korony z bryla,
                                        // koszt jak trojkaty (oddaja raster i wybor klastrow); Niska bez (krotki las)
    float voxelPixels = 1.0f;           // prog wokseli: najdrobniejszy woksel drzewa na ekranie <= tyle px; wiecej =
                                        // woksele blizej (taniej, mniej szczegolow)
    bool nearVoxels = true;             // 1.10c: woksele juz dla drzew do ~32 px (zamiast ~16), jesli nie sa w wiekszosci
                                        // zasloniete; przy voxelPixels > 1 (Srednia) drozsze niz trojkaty
    bool forestProxy = true;            // 1.11: najdalszy las jako kolumny koron chunka (bez instancji drzew) do konca terenu;
                                        // wymaga bufora widocznosci, bez niego las konczy sie na treeDistance
    float forestProxyPixels = 1.0f;     // prog: kolumna 2 m na ekranie <= tyle px (obrazu 1080p; wieksza rozdzielczosc -
                                        // ten sam kat); wiecej = proxy blizej (taniej)
    bool virtualShadows = true;         // 1.12: wirtualna mapa cieni slonca - strony tylko tam, gdzie widac ich piksele,
                                        // zapamietane miedzy klatkami; false = cztery kaskady (shadowMapSize)
    std::uint32_t shadowPages = 2048;   // pula stron 128 x 128 (64 KB kazda; do 2048), za mala = grubsze cienie
    float shadowTexels = 1.0f;          // teksel cienia na ekranie <= tyle px (poziomy co 2x); wiecej = taniej
    bool farShadows = true;             // 1.12b: cienie do konca terenu (albo mgly) zamiast zasiegu ze sceny; daleki las rzuca je
                                        // z kolumn koron; tylko z virtualShadows
};

inline const char* qualityName(GraphicsQuality q) {
    switch (q) {
    case GraphicsQuality::Low: return "Niska";
    case GraphicsQuality::Medium: return "Średnia";
    case GraphicsQuality::High: return "Wysoka";
    case GraphicsQuality::Epic: return "Epicka";
    default: return "Własna";
    }
}

inline GraphicsSettings graphicsPreset(GraphicsQuality q) {
    GraphicsSettings s;
    s.quality = q;
    switch (q) {
    case GraphicsQuality::Low:
        s = {q, 1, 0.75f, 1024, 0.5f, false, 64, false, 0, false, false, 8, 0.0f, 20.0f, false, false, 0.006f, 500.0f, true, 2.0f, true, 4.0f};
        s.foliageShadowError = 6.0f;
        s.farVoxels = false;
        s.voxelPixels = 1.5f;
        s.forestProxyPixels = 1.5f;
        s.nearVoxels = false;
        s.shadowPages = 512;
        s.shadowTexels = 3.0f;
        break;
    case GraphicsQuality::Medium:
        s = {q, 1, 0.75f, 1024, 0.75f, true, 128, false, 16, true, false, 8, 45.0f, 30.0f, true, false, 0.004f, 900.0f, true, 1.5f, true, 3.0f}; // upscaling TAA
        s.foliageShadowError = 4.0f;
        s.farVoxels = true;
        s.voxelPixels = 1.5f;
        s.forestProxyPixels = 1.5f;
        s.nearVoxels = false;
        s.shadowPages = 1024;
        s.shadowTexels = 2.0f;
        break;
    case GraphicsQuality::High:
        s = {q, 1, 1.0f, 2048, 1.0f, true, 512, true, 32, true, true, 12, 70.0f, 45.0f, true, true, 0.0025f, 1500.0f, true, 1.0f, true, 2.0f};
        s.foliageShadowError = 3.0f;
        s.farVoxels = true;
        s.voxelPixels = 1.0f;
        s.nearVoxels = true;
        s.shadowPages = 1536;
        s.shadowTexels = 1.5f;
        break;
    case GraphicsQuality::Epic:
        s = {q, 4, 1.0f, 4096, 1.5f, true, 1024, true, 48, true, true, 16, 110.0f, 70.0f, true, true, 0.0015f, 2500.0f, true, 1.0f, true, 1.5f};
        s.foliageShadowError = 3.0f;
        s.farVoxels = true;
        s.voxelPixels = 1.0f;
        s.nearVoxels = true;
        s.shadowPages = 2048;
        s.shadowTexels = 1.0f;
        break;
    default:
        break;
    }
    return s;
}

// Wartosci w dozwolonych granicach (np. po wczytaniu z pliku).
inline GraphicsSettings sanitized(GraphicsSettings s) {
    s.msaa = std::clamp(s.msaa, 1, 8);
    s.renderScale = std::clamp(s.renderScale, 0.25f, 2.0f);
    s.shadowMapSize = std::clamp<std::uint32_t>(s.shadowMapSize, 256, 8192);
    s.shadowDistanceScale = std::clamp(s.shadowDistanceScale, 0.1f, 4.0f);
    s.maxLights = std::clamp(s.maxLights, 0, 4096);
    s.cloudSteps = std::clamp(s.cloudSteps, 0, 128);
    s.ssaoSamples = std::clamp(s.ssaoSamples, 1, 16);
    s.grassDistance = std::clamp(s.grassDistance, 0.0f, 300.0f);
    s.grassDensity = std::clamp(s.grassDensity, 1.0f, 200.0f);
    s.minObjectSize = std::clamp(s.minObjectSize, 0.0f, 0.05f);
    s.treeDistance = std::clamp(s.treeDistance, 0.0f, 5000.0f);
    s.clusterError = std::clamp(s.clusterError, 0.25f, 8.0f);
    s.clusterShadowError = std::clamp(s.clusterShadowError, 0.25f, 16.0f);
    s.foliageShadowError = std::clamp(s.foliageShadowError, 1.0f, 16.0f);
    s.voxelPixels = std::clamp(s.voxelPixels, 0.25f, 8.0f);
    s.shadowPages = std::clamp<std::uint32_t>(s.shadowPages, 256, 2048) / 64 * 64;
    s.shadowTexels = std::clamp(s.shadowTexels, 0.5f, 8.0f);
    s.forestProxyPixels = std::clamp(s.forestProxyPixels, 0.25f, 8.0f);
    return s;
}

} // namespace kaput
