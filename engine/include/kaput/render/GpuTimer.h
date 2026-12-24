#pragma once

#include "kaput/render/vk/VkCommon.h"

#include <array>
#include <cstdint>
#include <vector>

namespace kaput {

namespace vk {
class Context;
}

// Etapy klatki mierzone na GPU (timestampy Vulkan). Czas etapu = od jego znacznika do nastepnego znacznika;
// etap moze wystapic kilka razy w klatce (czasy sie sumuja). Renderer stawia znaczniki przebiegow,
// SceneRenderer dzieli przygotowanie i scene na rodzaje obiektow (Renderer::gpuPhase).
enum class GpuPhase : std::uint8_t {
    Prepare,     // wysylanie danych, IBL, inne compute przed przebiegami
    GrassCull,   // wybor zdzbel trawy (compute)
    TreeCull,    // wybor komorek lasu (compute)
    ClusterCull, // wybor klastrow wirtualnej geometrii (compute)
    ClusterRaster, // bufor widocznosci klastrow + klasyfikacja kafli
    ClusterVoxels, // woksele dalekich instancji (raymarching cegielek do bufora widocznosci, 1.10)
    ShadowPages, // wirtualna mapa cieni: przydzial stron i wybor obiektow (compute, 1.12)
    Shadows,     // kaskady cieni
    Opaque,      // scena nieprzezroczysta (teren i to, czego nie oznaczono osobno)
    Grass,       // trawa
    Clusters,    // klastry wirtualnej geometrii
    Parts,       // Party
    Sky,         // niebo i chmury
    Occlusion,   // kopia sceny, piramida Hi-Z, przebieg 2 odrzucania, SSAO
    Transparent, // woda, przezroczyste, drzewa odsloniete w przebiegu 2
    Taa,         // wektory ruchu i TAA
    Post,        // postprocess (bloom, ekspozycja)
    Ui,          // kompozycja i UI
    Count
};
inline constexpr std::size_t kGpuPhaseCount = static_cast<std::size_t>(GpuPhase::Count);
[[nodiscard]] const char* gpuPhaseName(GpuPhase phase);

struct GpuTimings {
    bool available = false;                    // GPU ma timestampy i jest juz pomiar
    std::array<float, kGpuPhaseCount> ms{};    // czas etapow (ms)
    float totalMs = 0.0f;                      // od pierwszego do ostatniego znacznika klatki
};

// Timestampy GPU per klatka w locie: wyniki klatki czytane, gdy jej plot jest juz zasygnalizowany
// (collect w beginFrame nastepnego uzycia tego slotu), bez czekania.
class GpuTimer {
public:
    static constexpr std::uint32_t kMaxStamps = 48;

    GpuTimer(vk::Context& context, std::uint32_t framesInFlight);
    ~GpuTimer();
    GpuTimer(const GpuTimer&) = delete;
    GpuTimer& operator=(const GpuTimer&) = delete;

    [[nodiscard]] bool supported() const { return m_pool != VK_NULL_HANDLE; }
    // Po czekaniu na plot klatki slot: odczyt jej wynikow.
    void collect(std::uint32_t slot);
    // Poczatek nagrywania klatki (poza przebiegiem renderowania): reset zapytan i pierwszy znacznik.
    void begin(VkCommandBuffer cmd, std::uint32_t slot);
    // Zmiana etapu (bez znacznika, gdy etap ten sam).
    void phase(VkCommandBuffer cmd, GpuPhase phase);
    // Koniec klatki: ostatni znacznik.
    void end(VkCommandBuffer cmd);

    // Ostatnia zmierzona klatka i srednia wygladzona (do wyswietlania).
    [[nodiscard]] const GpuTimings& last() const { return m_last; }
    [[nodiscard]] const GpuTimings& smoothed() const { return m_smoothed; }

private:
    void stamp(VkCommandBuffer cmd, GpuPhase phase);

    VkDevice m_device = VK_NULL_HANDLE;
    VkQueryPool m_pool = VK_NULL_HANDLE;
    float m_periodNs = 1.0f;
    std::uint64_t m_mask = ~0ull;
    struct Slot {
        std::uint32_t count = 0;
        std::array<GpuPhase, kMaxStamps> phases{};
    };
    std::vector<Slot> m_slots;
    std::uint32_t m_slot = 0;
    bool m_recording = false;
    GpuPhase m_current = GpuPhase::Prepare;
    GpuTimings m_last, m_smoothed;
};

} // namespace kaput
