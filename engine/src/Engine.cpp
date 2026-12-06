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
    if (config.enableImGui) m_imgui = std::make_unique<ImGuiLayer>(*m_window, *m_renderer, config.imgui);
    m_jobs = std::make_unique<JobSystem>(config.workerThreads);
}

Engine::~Engine() {
    m_jobs.reset();     // najpierw watki robocze
    m_imgui.reset();    // UI (zasoby GPU)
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

        if (m_imgui) m_imgui->beginFrame();
        app.onUpdate(*this, m_deltaTime);
        if (m_imgui) app.onGui(*this);

        const glm::ivec2 fb = m_window->framebufferSize();
        FrameContext* frame = (fb.x > 0 && fb.y > 0) ? m_renderer->beginFrame() : nullptr;
        if (frame) {
            app.onRender(*this, *frame);
            if (m_imgui) m_imgui->render(frame->cmd);
            m_renderer->endFrame();
        } else {
            if (m_imgui) m_imgui->discardFrame();
            if (fb.x <= 0 || fb.y <= 0) m_window->waitEvents(); // zminimalizowane - nie marnuj CPU/GPU
        }
        ++m_frame;
    }

    m_renderer->waitIdle();
    app.onShutdown(*this);
    return 0;
}

} // namespace kaput
