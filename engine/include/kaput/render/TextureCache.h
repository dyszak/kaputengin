#pragma once

#include "kaput/core/Image.h"
#include "kaput/core/JobSystem.h"
#include "kaput/render/Renderer.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace kaput {

// Tekstury materialow wczytywane z plikow (sciezki z kodu shadera: uniform sampler2D X = "assets/...png").
// Dekodowanie w watkach JobSystem, wysylanie na GPU w watku glownym. Zmiana pliku na dysku = ponowne
// wczytanie (hot reload). Do czasu wczytania (i przy bledzie) shader dostaje biala teksture.
class TextureCache {
public:
    TextureCache(Renderer& renderer, JobSystem& jobs);
    ~TextureCache();

    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    // Katalog, wzgledem ktorego szukamy sciezek wzglednych (np. folder sceny); potem katalog roboczy.
    void setAssetRoot(std::filesystem::path root) { m_root = std::move(root); }
    [[nodiscard]] const std::filesystem::path& assetRoot() const { return m_root; }

    // Raz na klatke: konczy wczytywanie, sprawdza zmiany plikow, zwalnia dawno nieuzywane tekstury.
    void update();
    // Widok tekstury do descriptor setu ("" albo jeszcze nie gotowa = biala).
    [[nodiscard]] VkImageView view(const std::string& path);
    [[nodiscard]] VkImageView white() const { return m_white.view; }
    // Czy jakas tekstura zmienila sie od ostatniego update (trzeba odswiezyc descriptor sety).
    [[nodiscard]] std::uint64_t version() const { return m_version; }
    [[nodiscard]] std::size_t loadedCount() const;

    // Rozwiazanie sciezki wzglednej (pierwszy istniejacy plik) albo nullopt.
    [[nodiscard]] std::optional<std::filesystem::path> resolve(const std::string& path) const;

private:
    struct LoadJob {
        std::filesystem::path file;
        std::optional<Image> image;
        std::string error;
        std::atomic<bool> done{false};
    };
    struct Entry {
        GpuTexture texture;
        GpuTexture pending;            // nowa wersja - wysylana na GPU na poczatku nastepnej klatki
        std::uint64_t pendingReady = 0; // od ktorej klatki mozna jej uzywac
        std::filesystem::path file;
        std::filesystem::file_time_type mtime{};
        std::shared_ptr<LoadJob> job;
        std::uint64_t lastUsed = 0;
        bool failed = false;
    };

    void startLoad(const std::string& key, Entry& entry);

    Renderer& m_renderer;
    JobSystem& m_jobs;
    std::filesystem::path m_root;
    GpuTexture m_white;
    std::unordered_map<std::string, Entry> m_entries;
    std::uint64_t m_frame = 0;
    std::uint64_t m_version = 1;
    double m_lastCheck = 0.0;
};

} // namespace kaput
