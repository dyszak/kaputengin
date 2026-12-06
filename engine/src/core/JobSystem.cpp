#include "kaput/core/JobSystem.h"

#include "kaput/core/Log.h"

#include <exception>

namespace kaput {

JobSystem::JobSystem(unsigned threadCount) {
    if (threadCount == 0) {
        const unsigned hw = std::thread::hardware_concurrency();
        threadCount = hw > 1 ? hw - 1 : 1;
    }
    m_workers.reserve(threadCount);
    for (unsigned i = 0; i < threadCount; ++i) {
        m_workers.emplace_back([this] { workerLoop(); });
    }
    log::info("JobSystem: {} worker threads", threadCount);
}

JobSystem::~JobSystem() {
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wakeCv.notify_all();
    for (auto& worker : m_workers) worker.join();
}

void JobSystem::submit(Job job) {
    {
        std::lock_guard lock(m_mutex);
        m_queue.push_back(std::move(job));
    }
    m_wakeCv.notify_one();
}

void JobSystem::waitIdle() {
    std::unique_lock lock(m_mutex);
    m_idleCv.wait(lock, [this] { return m_queue.empty() && m_active == 0; });
}

std::size_t JobSystem::queuedJobs() const {
    std::lock_guard lock(m_mutex);
    return m_queue.size();
}

void JobSystem::workerLoop() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(m_mutex);
            m_wakeCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
            if (m_stop && m_queue.empty()) return;
            job = std::move(m_queue.front());
            m_queue.pop_front();
            ++m_active;
        }

        try {
            job();
        } catch (const std::exception& e) {
            log::error("JobSystem: job threw exception: {}", e.what());
        } catch (...) {
            log::error("JobSystem: job threw unknown exception");
        }

        {
            std::lock_guard lock(m_mutex);
            --m_active;
            if (m_queue.empty() && m_active == 0) m_idleCv.notify_all();
        }
    }
}

} // namespace kaput
