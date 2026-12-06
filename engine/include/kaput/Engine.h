#pragma once

#include "kaput/core/JobSystem.h"
#include "kaput/platform/Input.h"
#include "kaput/platform/Window.h"

#include <cstdint>
#include <memory>

namespace kaput {

class Engine;

// Gra dziedziczy po Application i nadpisuje potrzebne metody.
class Application {
public:
    virtual ~Application() = default;
    virtual void onInit(Engine&) {}
    virtual void onUpdate(Engine&, double /*dt*/) {}
    virtual void onRender(Engine&) {}
    virtual void onShutdown(Engine&) {}
};

struct EngineConfig {
    WindowDesc window;
    unsigned workerThreads = 0; // 0 = automatycznie
};

class Engine {
public:
    explicit Engine(const EngineConfig& config = {});
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Glowna petla: wejscie -> update -> render -> swap.
    int run(Application& app);
    void quit() { m_running = false; }

    [[nodiscard]] Window& window() { return *m_window; }
    [[nodiscard]] Input& input() { return m_input; }
    [[nodiscard]] JobSystem& jobs() { return *m_jobs; }

    [[nodiscard]] double time() const { return m_time; }
    [[nodiscard]] double deltaTime() const { return m_deltaTime; }
    [[nodiscard]] std::uint64_t frameIndex() const { return m_frame; }

private:
    std::unique_ptr<Window> m_window;
    std::unique_ptr<JobSystem> m_jobs;
    Input m_input;
    bool m_running = true;
    double m_time = 0.0;
    double m_deltaTime = 0.0;
    std::uint64_t m_frame = 0;
};

} // namespace kaput
