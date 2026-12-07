#include "kaput/render/TextureCache.h"

#include "kaput/core/Log.h"

#include <chrono>

namespace kaput {
namespace {

constexpr std::uint64_t kEvictAfterFrames = 600; // ~10 s bez uzycia -> zwolnij pamiec GPU
constexpr double kCheckInterval = 1.0;          // sprawdzanie zmian plikow (hot reload), s

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

TextureCache::TextureCache(Renderer& renderer, JobSystem& jobs) : m_renderer(renderer), m_jobs(jobs) {
    const std::uint8_t white[4] = {255, 255, 255, 255};
    m_white = renderer.createTexture(white, 1, 1);
    std::error_code ec;
    m_root = std::filesystem::current_path(ec);
}

TextureCache::~TextureCache() {
    for (auto& [key, e] : m_entries) {
        m_renderer.destroyTexture(e.texture);
        m_renderer.destroyTexture(e.pending);
    }
    m_renderer.destroyTexture(m_white);
}

std::optional<std::filesystem::path> TextureCache::resolve(const std::string& path) const {
    if (path.empty()) return std::nullopt;
    const std::filesystem::path p(std::u8string(path.begin(), path.end())); // sciezki w UTF-8
    std::error_code ec;
    if (p.is_absolute()) {
        if (std::filesystem::is_regular_file(p, ec)) return p;
        return std::nullopt;
    }
    for (const std::filesystem::path& base : {m_root, std::filesystem::current_path(ec)}) {
        if (base.empty()) continue;
        const std::filesystem::path candidate = base / p;
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return std::nullopt;
}

void TextureCache::startLoad(const std::string& key, Entry& entry) {
    const auto file = resolve(key);
    if (!file) {
        if (!entry.failed) log::warn("[Shader] tekstura '{}' nie istnieje (szukano w {} i w katalogu roboczym)", key,
                                     m_root.string());
        entry.failed = true;
        entry.file.clear();
        return;
    }
    std::error_code ec;
    entry.file = *file;
    entry.mtime = std::filesystem::last_write_time(*file, ec);
    auto job = std::make_shared<LoadJob>();
    job->file = *file;
    entry.job = job;
    m_jobs.submit([job] {
        job->image = loadImage(job->file, &job->error);
        job->done.store(true, std::memory_order_release);
    });
}

VkImageView TextureCache::view(const std::string& path) {
    if (path.empty()) return m_white.view;
    auto [it, inserted] = m_entries.try_emplace(path);
    Entry& e = it->second;
    e.lastUsed = m_frame;
    if (inserted) startLoad(path, e);
    return e.texture ? e.texture.view : m_white.view;
}

void TextureCache::update() {
    ++m_frame;
    const double now = nowSeconds();
    const bool check = now - m_lastCheck > kCheckInterval;
    if (check) m_lastCheck = now;

    for (auto it = m_entries.begin(); it != m_entries.end();) {
        Entry& e = it->second;
        // Tekstura utworzona w poprzedniej klatce zostala juz wyslana (Renderer::beginFrame) - podmieniamy.
        if (e.pending && m_frame >= e.pendingReady) {
            m_renderer.destroyTexture(e.texture);
            e.texture = e.pending;
            e.pending = {};
            ++m_version;
        }
        if (e.job && e.job->done.load(std::memory_order_acquire)) {
            const std::shared_ptr<LoadJob> job = std::move(e.job);
            if (job->image && job->image->width > 0) {
                m_renderer.destroyTexture(e.pending);
                e.pending = m_renderer.createTexture(job->image->rgba.data(), job->image->width, job->image->height);
                e.pendingReady = m_frame + 1;
                e.failed = false;
                ++m_version;
                log::info("[Shader] tekstura {} ({}x{})", it->first, job->image->width, job->image->height);
            } else {
                e.failed = true;
                log::warn("[Shader] tekstura '{}': {}", it->first, job->error);
            }
        }
        // Dawno nieuzywana: zwolnij (wczytamy ponownie, gdy wroci do uzycia).
        if (!e.job && !e.pending && m_frame - e.lastUsed > kEvictAfterFrames) {
            m_renderer.destroyTexture(e.texture);
            it = m_entries.erase(it);
            ++m_version;
            continue;
        }
        // Hot reload: zmieniony plik albo plik, ktory wlasnie sie pojawil.
        if (check && !e.job) {
            std::error_code ec;
            if (e.file.empty()) {
                if (resolve(it->first)) startLoad(it->first, e);
            } else if (std::filesystem::last_write_time(e.file, ec) != e.mtime && !ec) {
                startLoad(it->first, e);
            }
        }
        ++it;
    }
}

std::size_t TextureCache::loadedCount() const {
    std::size_t n = 0;
    for (const auto& [key, e] : m_entries)
        if (e.texture) ++n;
    return n;
}

} // namespace kaput
