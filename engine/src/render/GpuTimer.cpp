#include "kaput/render/GpuTimer.h"

#include "kaput/render/vk/Context.h"

namespace kaput {

const char* gpuPhaseName(GpuPhase phase) {
    switch (phase) {
    case GpuPhase::Prepare: return "Przygotowanie";
    case GpuPhase::GrassCull: return "Trawa - wybór";
    case GpuPhase::TreeCull: return "Drzewa - wybór";
    case GpuPhase::ClusterCull: return "Klastry - wybór";
    case GpuPhase::ClusterRaster: return "Klastry - widoczność";
    case GpuPhase::ClusterVoxels: return "Klastry - woksele";
    case GpuPhase::ShadowPages: return "Cienie - strony";
    case GpuPhase::Shadows: return "Cienie";
    case GpuPhase::Opaque: return "Teren";
    case GpuPhase::Grass: return "Trawa";
    case GpuPhase::Clusters: return "Klastry";
    case GpuPhase::Parts: return "Party";
    case GpuPhase::Sky: return "Niebo, chmury";
    case GpuPhase::Occlusion: return "Kopia, Hi-Z, SSAO";
    case GpuPhase::Transparent: return "Woda, przezroczyste";
    case GpuPhase::Taa: return "Ruch, TAA";
    case GpuPhase::Post: return "Postprocess";
    case GpuPhase::Ui: return "Kompozycja, UI";
    case GpuPhase::Count: break;
    }
    return "?";
}

GpuTimer::GpuTimer(vk::Context& context, std::uint32_t framesInFlight) : m_device(context.device()) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(context.physicalDevice(), &props);
    std::uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice(), &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice(), &familyCount, families.data());
    const std::uint32_t bits =
        context.queueFamily() < familyCount ? families[context.queueFamily()].timestampValidBits : 0;
    if (bits == 0 || props.limits.timestampPeriod <= 0.0f) return; // brak timestampow - pomiar wylaczony
    m_periodNs = props.limits.timestampPeriod;
    m_mask = bits >= 64 ? ~0ull : ((1ull << bits) - 1);
    m_slots.resize(framesInFlight);
    const VkQueryPoolCreateInfo info{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                     .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                     .queryCount = kMaxStamps * framesInFlight};
    KAPUT_VK_CHECK(vkCreateQueryPool(m_device, &info, nullptr, &m_pool));
}

GpuTimer::~GpuTimer() {
    if (m_pool) vkDestroyQueryPool(m_device, m_pool, nullptr);
}

void GpuTimer::collect(std::uint32_t slot) {
    if (!m_pool || slot >= m_slots.size()) return;
    Slot& s = m_slots[slot];
    const std::uint32_t count = s.count;
    s.count = 0;
    if (count < 2) return;
    std::array<std::uint64_t, kMaxStamps> t{};
    const VkResult r = vkGetQueryPoolResults(m_device, m_pool, slot * kMaxStamps, count,
                                             sizeof(std::uint64_t) * count, t.data(), sizeof(std::uint64_t),
                                             VK_QUERY_RESULT_64_BIT);
    if (r != VK_SUCCESS) return; // np. VK_NOT_READY - pomijamy te klatke
    GpuTimings timings;
    const double toMs = static_cast<double>(m_periodNs) * 1e-6;
    for (std::uint32_t i = 0; i + 1 < count; ++i) {
        const std::uint64_t a = t[i] & m_mask, b = t[i + 1] & m_mask;
        const std::uint64_t d = b >= a ? b - a : (b + m_mask + 1 - a); // przepelnienie licznika
        timings.ms[static_cast<std::size_t>(s.phases[i])] += static_cast<float>(static_cast<double>(d) * toMs);
    }
    for (float v : timings.ms) timings.totalMs += v;
    timings.available = true;
    m_last = timings;
    if (!m_smoothed.available) {
        m_smoothed = timings;
    } else {
        constexpr float k = 0.05f; // ok. 20 klatek
        for (std::size_t i = 0; i < kGpuPhaseCount; ++i) m_smoothed.ms[i] += (timings.ms[i] - m_smoothed.ms[i]) * k;
        m_smoothed.totalMs += (timings.totalMs - m_smoothed.totalMs) * k;
    }
}

void GpuTimer::begin(VkCommandBuffer cmd, std::uint32_t slot) {
    m_recording = false;
    if (!m_pool || slot >= m_slots.size()) return;
    m_slot = slot;
    m_slots[slot].count = 0;
    vkCmdResetQueryPool(cmd, m_pool, slot * kMaxStamps, kMaxStamps);
    m_recording = true;
    stamp(cmd, GpuPhase::Prepare);
}

void GpuTimer::phase(VkCommandBuffer cmd, GpuPhase phase) {
    if (!m_recording || phase == m_current) return;
    stamp(cmd, phase);
}

void GpuTimer::end(VkCommandBuffer cmd) {
    if (!m_recording) return;
    stamp(cmd, GpuPhase::Count);
    m_recording = false;
}

void GpuTimer::stamp(VkCommandBuffer cmd, GpuPhase phase) {
    Slot& s = m_slots[m_slot];
    // Ostatni wolny znacznik zostaje na koniec klatki (nadmiar etapow liczy sie do poprzedniego).
    if (s.count >= kMaxStamps || (phase != GpuPhase::Count && s.count + 1 >= kMaxStamps)) return;
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_pool, m_slot * kMaxStamps + s.count);
    s.phases[s.count++] = phase;
    m_current = phase;
}

} // namespace kaput
