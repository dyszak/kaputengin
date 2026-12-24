#pragma once

#include "kaput/math/ShadowClipmap.h"
#include "kaput/render/Renderer.h"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <vector>

namespace kaput {

// Pudelka swiata, w ktorych zmienily sie obiekty rzucajace cien (stare i nowe polozenie) - zbierane przez renderery obiektow,
// oddawane do VirtualShadowMap::invalidate. Za duzo zmian = wszystko nieaktualne.
class ShadowDirtyBoxes {
public:
    struct Box {
        glm::dvec3 min, max;
        std::uint32_t minLevel = 0, maxLevel = vsm::kLevels - 1; // poziomy stron, ktorych dotyczy zmiana
    };
    static constexpr std::size_t kMaxBoxes = 4096;    // wysylane na GPU
    static constexpr std::size_t kMaxStored = 131072; // ponad to - wszystko nieaktualne

    void add(const glm::dvec3& min, const glm::dvec3& max, std::uint32_t minLevel = 0, std::uint32_t maxLevel = vsm::kLevels - 1) {
        if (m_all) return;
        if (m_boxes.size() >= kMaxStored) addAll();
        else m_boxes.push_back({min, max, minLevel, maxLevel});
    }
    void addAll() {
        m_all = true;
        m_boxes.clear();
    }
    void append(ShadowDirtyBoxes& other) {
        if (other.m_all) addAll();
        for (const Box& b : other.m_boxes) add(b.min, b.max, b.minLevel, b.maxLevel);
        other.clear();
    }
    void compact(); // laczy bliskie pudelka, az zostanie najwyzej kMaxBoxes
    void clear() {
        m_all = false;
        m_boxes.clear();
    }
    [[nodiscard]] bool all() const { return m_all; }
    [[nodiscard]] const std::vector<Box>& boxes() const { return m_boxes; }

private:
    std::vector<Box> m_boxes;
    bool m_all = false;
};

struct VirtualShadowParams {
    glm::vec3 sun{0.0f, 1.0f, 0.0f}; // kierunek do slonca
    glm::dvec3 camera{0.0};
    glm::dvec3 floatingOrigin{0.0};
    float projScale = 1.0f;    // projection[1][1]
    float sceneHeight = 1.0f;  // px
    float distance = 0.0f;     // zasieg cieni (m)
    float texels = 1.0f;       // teksel cienia na ekranie <= tyle px (GraphicsSettings::shadowTexels)
    // Od tego poziomu cien lasu rzucaja kolumny koron (1.12b, TreeRenderer::prepareShadowPages); vsm::kLevels = nigdzie.
    std::uint32_t forestLevel = vsm::kLevels;
    std::optional<double> water; // wysokosc wody (swiat) - jej powierzchnia tez zada stron
    // Ustawienia wplywajace na tresc stron (wiatr, las, progi ciecia, gotowosc zasobow...): zmiana = wszystko od nowa.
    std::uint64_t casterKey = 0;
};

struct VirtualShadowStats {
    bool active = false;
    // Z GPU (z opoznieniem kilku klatek):
    std::uint32_t drawnPages = 0;     // strony narysowane w klatce
    std::uint32_t requestedPages = 0; // strony zadane przez piksele i zapas
    std::uint32_t missingPages = 0;   // zadane, ale bez miejsca lub ponad budzet (czytany grubszy poziom)
    std::uint32_t mappedPages = 0;    // strony puli uzyte w ostatnich klatkach
    std::uint32_t budget = 0;         // budzet stron na klatke (maleje po przepelnieniu list)
    std::uint32_t overflow = 0;       // 1 = lista stron, 2 = wezly albo instancje klastrow
    std::uint32_t boxes = 0;          // pudelka zmian z CPU w klatce
};

// Wirtualna mapa cieni slonca (ROADMAP 1.12): poziomy clipmapy (math/ShadowClipmap.h) podzielone na strony 128 x 128 we
// wspolnej puli. Strone dostaje tylko miejsce, na ktorym widac piksele (shadow_mark.comp na glebi poprzedniej klatki), a jej
// tresc zostaje, dopoki nic pod nia sie nie zmieni. Klatka:
//   prepare  - przydzial i wybor stron do narysowania (shadow_pages.comp); potem renderery obiektow wybieraja, co trafia do
//              rysowanych stron (compute, common/shadow_pages.glsl);
//   finish   - bariera przed rysowaniem i statystyki;
//   clear    - w przebiegu Renderer::beginShadowPages: czyszczenie rysowanych stron, po nim obiekty;
//   mark     - Renderer::setShadowMarkPass: strony potrzebne pikselom (dla nastepnej klatki).
// Tablica stron jest na GPU (Renderer::shadowPages, set 0 / binding 10) - CPU wysyla tylko uklad poziomow i pudelka zmian.
class VirtualShadowMap {
public:
    explicit VirtualShadowMap(Renderer& renderer);
    ~VirtualShadowMap();
    VirtualShadowMap(const VirtualShadowMap&) = delete;
    VirtualShadowMap& operator=(const VirtualShadowMap&) = delete;

    // Zmiany od poprzedniego prepare (czyszczone w prepare / skip).
    [[nodiscard]] ShadowDirtyBoxes& dirty() { return m_dirty; }

    void prepare(VkCommandBuffer cmd, const VirtualShadowParams& params);
    void skip(); // klatka bez wirtualnych cieni - nastepna zaczyna od nowa
    void finish(VkCommandBuffer cmd);
    void clear(VkCommandBuffer cmd);
    void mark(VkCommandBuffer cmd);
    // Przezroczyste obiekty klatki (przestrzen renderowania, pary min/max) - nie ma ich w glebi, a czytaja cienie. Przed mark.
    void setReceivers(std::span<const glm::vec4> bounds, const glm::vec3& camera);
    static constexpr std::size_t kMaxReceivers = 1024;

    // Zasieg cieni do konca terenu (1.12b): teren konczy sie na terrainDistance (m), a cien w mgle, ktora zostawia mniej niz
    // 1/32 koloru sceny, nie jest widoczny. Nigdy krocej niz zasieg ze sceny.
    [[nodiscard]] static float farDistance(float sceneDistance, float terrainDistance, float fogDensity);
    // Odleglosc (m) od kamery prostopadle do slonca, w ktorej obiekt moze jeszcze trafic do jakiejs strony.
    [[nodiscard]] static float casterReach(float distance, float projScale, float sceneHeight, float texels);

    [[nodiscard]] const VirtualShadowStats& stats() const { return m_stats; }
    static constexpr float kSpareDistance = 900.0f;     // promien stron zapasowych wokol kamery (m)
    static constexpr float kSpareFarDistance = 2600.0f; // to samo na najgrubszym poziomie
    static constexpr std::uint32_t kPageBudget = 384; // najwiecej stron rysowanych w klatce (zwykle polowa, zob. prepare)

private:
    void readStats();

    Renderer& m_renderer;
    ShadowClipmap m_map;
    ShadowDirtyBoxes m_dirty;
    std::uint32_t m_frame = 0; // wlasny licznik (wiek stron)
    // Zmiany calosci stron w krotkich odstepach = ruch slonca (klatki m_frame).
    static constexpr std::uint32_t kSunFastFrames = 64, kSunSlowFrames = 1024;
    std::uint32_t m_lastReset = 0, m_sunSlowUntil = 0, m_sunFastUntil = 0;
    bool m_everReset = false, m_sunCoarse = false;
    std::uint32_t m_poolBias = 0, m_biasFrame = 0; // zgrubienie poziomow (pol poziomu na krok), gdy pula (w ruchu slonca: budzet klatki) jest za mala
    std::uint32_t m_receivers = 0;
    std::uint64_t m_key = 0, m_generation = 0;
    glm::dvec3 m_prevCamera{0.0};
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pages = VK_NULL_HANDLE, m_mark = VK_NULL_HANDLE, m_clear = VK_NULL_HANDLE;
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_boxes{};
    std::array<void*, Renderer::kFramesInFlight> m_boxesMapped{};
    std::array<GpuBuffer, Renderer::kFramesInFlight> m_readback{};
    std::array<void*, Renderer::kFramesInFlight> m_readbackMapped{};
    std::array<bool, Renderer::kFramesInFlight> m_readbackValid{};
    VirtualShadowStats m_stats;
};

} // namespace kaput
