#include "kaput/Engine.h"

#include "kaput/core/Log.h"

#include <algorithm>
#include <chrono>

namespace kaput {

Engine::Engine(const EngineConfig& config) {
    log::info("kaputengin starting (Vulkan)");
    m_window = std::make_unique<Window>(config.window);
    m_rendererDesc =
        RendererDesc{.vsync = config.window.vsync, .enableValidation = config.enableValidation, .graphics = config.graphics};
    m_renderer = std::make_unique<Renderer>(*m_window, m_rendererDesc);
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
        try {
            FrameContext* frame = (fb.x > 0 && fb.y > 0) ? m_renderer->beginFrame() : nullptr;
            if (frame) {
                app.onRender(*this, *frame);
                m_renderer->beginOverlayPass(); // UI bez MSAA i glebi, na wyniku sceny
                if (m_imgui) m_imgui->render(frame->cmd);
                m_renderer->endFrame();
            } else {
                if (m_imgui) m_imgui->discardFrame();
                if (fb.x <= 0 || fb.y <= 0) m_window->waitEvents(); // zminimalizowane - nie marnuj CPU/GPU
            }
        } catch (const vk::DeviceLostError& e) {
            if (!recoverDevice(app, e.what())) throw;
        }
        ++m_frame;
    }

    m_renderer->waitIdle();
    app.onShutdown(*this);
    return 0;
}

bool Engine::recoverDevice(Application& app, const char* reason) {
    log::error("Utracono urzadzenie GPU ({}) - odtwarzam renderer", reason);
    // Trzy utraty w ciagu minuty: cos jest nie tak poza shaderami - nie probujemy w nieskonczonosc.
    std::erase_if(m_deviceLosses, [&](double t) { return m_time - t > 60.0; });
    m_deviceLosses.push_back(m_time);
    if (m_deviceLosses.size() >= 3) {
        log::error("GPU tracone zbyt czesto - koniec programu");
        return false;
    }
    if (!app.onDeviceLost(*this)) return false;
    if (m_imgui) m_imgui->releaseGpu();
    m_renderer.reset(); // niszczenie obiektow na utraconym urzadzeniu jest dozwolone
    m_renderer = std::make_unique<Renderer>(*m_window, m_rendererDesc);
    if (m_imgui) m_imgui->restoreGpu(*m_renderer);
    app.onDeviceRestored(*this);
    log::info("Renderer odtworzony po utracie GPU");
    return true;
}

} // namespace kaput
