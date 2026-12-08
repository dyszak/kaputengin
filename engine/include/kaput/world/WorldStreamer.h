#pragma once

#include "kaput/core/JobSystem.h"
#include "kaput/world/ChunkMesher.h"
#include "kaput/world/TerrainGenerator.h"
#include "kaput/world/WorldTypes.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace kaput::world {

struct StreamingSettings {
    double chunkSize = kDefaultChunkSize;
    int viewDistance = 16;                           // promien w chunkach
    std::vector<double> lodDistances = {3.0, 6.0, 10.0}; // odl. (w chunkach) granic LOD 0,1,2 -> dalej LOD 3
    int baseResolution = 64;                         // komorek na bok dla LOD 0
    int maxUploadsPerFrame = 6;                      // budzet: ile gotowych chunkow oddac na klatke
    int maxJobsInFlight = 0;                         // 0 -> 2 * liczba watkow roboczych
    double unloadHysteresis = 1.5;                   // zapas (w chunkach) przed wyladowaniem
    bool forestGrid = false;                         // ChunkMeshData::forest (world::forestGrid) w tym samym zadaniu
};

struct StreamingStats {
    std::size_t desiredChunks = 0;
    std::size_t residentChunks = 0;
    int jobsInFlight = 0;
    std::uint64_t chunksBuilt = 0;
};

// Serce otwartego swiata: na podstawie pozycji kamery decyduje, ktore chunki maja
// istniec i z jakim LOD, zleca ich generowanie w tle (JobSystem), oddaje gotowe
// siatki przez callback w watku glownym i wyladowuje chunki poza zasiegiem.
//
// Wymaganie: JobSystem musi zyc dluzej niz WorldStreamer.
class WorldStreamer {
public:
    using ChunkReadyFn = std::function<void(ChunkMeshData&&)>;
    using ChunkUnloadFn = std::function<void(ChunkCoord)>;

    WorldStreamer(std::shared_ptr<const TerrainGenerator> terrain, JobSystem& jobs, StreamingSettings settings = {});
    ~WorldStreamer();

    WorldStreamer(const WorldStreamer&) = delete;
    WorldStreamer& operator=(const WorldStreamer&) = delete;

    void setCallbacks(ChunkReadyFn onReady, ChunkUnloadFn onUnload);

    // Wywolywac raz na klatke z watku glownego.
    void update(const WorldPos& focus);

    [[nodiscard]] int lodForDistance(double distanceInChunks) const;
    [[nodiscard]] const StreamingStats& stats() const { return m_stats; }
    [[nodiscard]] const StreamingSettings& settings() const { return m_settings; }

private:
    struct ChunkState {
        int residentLod = -1; // LOD aktualnie oddany do renderera (-1 = brak)
        int pendingLod = -1;  // LOD w trakcie generowania (-1 = brak)
        std::uint64_t ticket = 0;
    };
    struct Request {
        ChunkCoord coord;
        int lod;
        double distance;
    };
    struct Shared;

    void drainResults();
    void submit(const Request& request);

    std::shared_ptr<const TerrainGenerator> m_terrain;
    JobSystem& m_jobs;
    StreamingSettings m_settings;
    std::shared_ptr<Shared> m_shared;

    std::unordered_map<ChunkCoord, ChunkState, ChunkCoordHash> m_chunks;
    std::vector<Request> m_requests;
    std::uint64_t m_nextTicket = 0;
    int m_inFlight = 0;

    ChunkReadyFn m_onReady;
    ChunkUnloadFn m_onUnload;
    StreamingStats m_stats;
};

} // namespace kaput::world
