#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace kaput {

// Prosta pula watkow roboczych. Uzywana m.in. do generowania chunkow swiata w tle,
// zeby glowny watek (render) nigdy nie czekal na wczytywanie terenu.
class JobSystem {
public:
    using Job = std::function<void()>;

    // threadCount == 0 -> (liczba rdzeni - 1), minimum 1.
    explicit JobSystem(unsigned threadCount = 0);
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    void submit(Job job);
    void waitIdle();

    [[nodiscard]] unsigned threadCount() const { return static_cast<unsigned>(m_workers.size()); }
    [[nodiscard]] std::size_t queuedJobs() const;

private:
    void workerLoop();

    std::vector<std::thread> m_workers;
    std::deque<Job> m_queue;
    mutable std::mutex m_mutex;
    std::condition_variable m_wakeCv;
    std::condition_variable m_idleCv;
    std::size_t m_active = 0;
    bool m_stop = false;
};

} // namespace kaput
