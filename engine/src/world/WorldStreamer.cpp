#include "kaput/world/WorldStreamer.h"

#include "kaput/world/Vegetation.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <mutex>
#include <thread>

namespace kaput::world {

struct WorldStreamer::Shared {
    struct Result {
        std::uint64_t ticket;
        ChunkMeshData mesh;
    };

    std::mutex mutex;
    std::deque<Result> results;
    std::atomic<bool> cancelled{false};
    std::atomic<int> running{0};
};

WorldStreamer::WorldStreamer(std::shared_ptr<const TerrainGenerator> terrain, JobSystem& jobs,
                             StreamingSettings settings)
    : m_terrain(std::move(terrain)), m_jobs(jobs), m_settings(std::move(settings)),
      m_shared(std::make_shared<Shared>()) {
    if (m_settings.maxJobsInFlight <= 0) {
        m_settings.maxJobsInFlight = static_cast<int>(std::max(1u, m_jobs.threadCount()) * 2);
    }
}

WorldStreamer::~WorldStreamer() {
    // Zadania w kolejce zobacza flage i nic nie zrobia; czekamy az wszystkie sie zakoncza.
    m_shared->cancelled.store(true);
    while (m_shared->running.load() > 0) std::this_thread::yield();
}

void WorldStreamer::setCallbacks(ChunkReadyFn onReady, ChunkUnloadFn onUnload) {
    m_onReady = std::move(onReady);
    m_onUnload = std::move(onUnload);
}

int WorldStreamer::lodForDistance(double distanceInChunks) const {
    const auto& d = m_settings.lodDistances;
    for (std::size_t i = 0; i < d.size(); ++i) {
        if (distanceInChunks < d[i]) return static_cast<int>(i);
    }
    return static_cast<int>(d.size());
}

void WorldStreamer::update(const WorldPos& focus) {
    drainResults();

    const double cs = m_settings.chunkSize;
    const int radius = m_settings.viewDistance;
    const ChunkCoord center = chunkCoordFromWorld(focus, cs);

    auto distanceTo = [&](ChunkCoord c) {
        const double dx = (c.x + 0.5) * cs - focus.x;
        const double dz = (c.z + 0.5) * cs - focus.z;
        return std::sqrt(dx * dx + dz * dz) / cs;
    };

    // 1. Ktore chunki powinny istniec i z jakim LOD?
    m_requests.clear();
    std::size_t desired = 0;
    for (int dz = -radius; dz <= radius; ++dz) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const ChunkCoord c{center.x + dx, center.z + dz};
            const double dist = distanceTo(c);
            if (dist > radius) continue;
            ++desired;

            const int lod = lodForDistance(dist);
            const ChunkState& st = m_chunks[c];
            if (st.residentLod == lod || st.pendingLod == lod) continue;
            m_requests.push_back({c, lod, dist});
        }
    }

    // 2. Najblizsze najpierw, z limitem zadan w locie (backpressure).
    std::sort(m_requests.begin(), m_requests.end(),
              [](const Request& a, const Request& b) { return a.distance < b.distance; });
    for (const Request& r : m_requests) {
        if (m_inFlight >= m_settings.maxJobsInFlight) break;
        submit(r);
    }

    // 3. Wyladuj chunki poza zasiegiem (z histereza, zeby nie migaly na granicy).
    std::size_t resident = 0;
    for (auto it = m_chunks.begin(); it != m_chunks.end();) {
        if (distanceTo(it->first) > radius + m_settings.unloadHysteresis) {
            if (it->second.residentLod >= 0 && m_onUnload) m_onUnload(it->first);
            it = m_chunks.erase(it); // ewentualny wynik w locie zostanie odrzucony
        } else {
            if (it->second.residentLod >= 0) ++resident;
            ++it;
        }
    }

    m_stats.desiredChunks = desired;
    m_stats.residentChunks = resident;
    m_stats.jobsInFlight = m_inFlight;
}

void WorldStreamer::submit(const Request& request) {
    ChunkState& st = m_chunks[request.coord];
    st.pendingLod = request.lod;
    st.ticket = ++m_nextTicket;
    ++m_inFlight;

    m_shared->running.fetch_add(1);
    m_jobs.submit([shared = m_shared, terrain = m_terrain, coord = request.coord, lod = request.lod,
                   ticket = st.ticket, chunkSize = m_settings.chunkSize,
                   baseRes = m_settings.baseResolution, forest = m_settings.forestGrid] {
        struct RunningGuard {
            Shared& s;
            ~RunningGuard() { s.running.fetch_sub(1); }
        } guard{*shared};

        if (shared->cancelled.load()) return;
        ChunkMeshData mesh = buildChunkMesh(*terrain, coord, lod, chunkSize, baseRes);
        if (forest) {
            ForestGrid grid = forestGrid(*terrain, coord, chunkSize);
            mesh.forestCells = forestProxyCells(forestSeed(*terrain), coord, grid, chunkSize);
            mesh.forest = std::move(grid.samples);
        }
        std::lock_guard lock(shared->mutex);
        shared->results.push_back({ticket, std::move(mesh)});
    });
}

void WorldStreamer::drainResults() {
    int uploads = 0;
    while (uploads < m_settings.maxUploadsPerFrame) {
        Shared::Result result;
        {
            std::lock_guard lock(m_shared->mutex);
            if (m_shared->results.empty()) break;
            result = std::move(m_shared->results.front());
            m_shared->results.pop_front();
        }
        --m_inFlight;

        auto it = m_chunks.find(result.mesh.coord);
        if (it == m_chunks.end() || it->second.ticket != result.ticket) continue; // nieaktualny

        it->second.residentLod = result.mesh.lod;
        it->second.pendingLod = -1;
        ++m_stats.chunksBuilt;
        if (m_onReady) m_onReady(std::move(result.mesh));
        ++uploads;
    }
}

} // namespace kaput::world
