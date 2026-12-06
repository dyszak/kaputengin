#include "kaput/Engine.h"

#include "kaput/core/Log.h"

#include <algorithm>
#include <chrono>

namespace kaput {

Engine::Engine(const EngineConfig& config) {
    log::info("kaputengin starting (Vulkan)");
    m_window = std::make_unique<Window>(config.window);
    m_renderer = std::make_unique<Renderer>(
        *m_window, RendererDesc{.vsync = config.window.vsync, .enableValidation = config.enableValidation});
    m_jobs = std::make_unique<JobSystem>(config.workerThreads);
}

Engine::~Engine() {
    m_jobs.reset();     // najpierw watki robocze
    m_renderer.reset(); // potem GPU (czeka az skonczy prace)
    m_window.reset();   // na koncu okno
    log::info("kaputengin stopped");
}

int Engine::run(Application& app) {
    using Clock = std::chrono::steady_clock;

    app.onInit(*this);

    auto last = Clock::now();
    while (m_running && !m_window->shouldClose()) {
        m_window->pollEvents();
        m_input.update(*m_window);

        const auto now = Clock::now();
        // Ograniczamy dt, zeby po zawieszeniu (np. przeciaganie okna) nic nie "przeskoczylo".
        m_deltaTime = std::min(std::chrono::duration<double>(now - last).count(), 0.25);
        last = now;
        m_time += m_deltaTime;

        app.onUpdate(*this, m_deltaTime);

        const glm::ivec2 fb = m_window->framebufferSize();
        if (fb.x <= 0 || fb.y <= 0) {
            m_window->waitEvents(); // zminimalizowane - nie marnuj CPU/GPU
            continue;
        }
        if (FrameContext* frame = m_renderer->beginFrame()) {
            app.onRender(*this, *frame);
            m_renderer->endFrame();
        }
        ++m_frame;
    }

    m_renderer->waitIdle();
    app.onShutdown(*this);
    return 0;
}

} // namespace kaput
