#include "kaput/Engine.h"

#include "kaput/core/Log.h"
#include "kaput/render/GL.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace kaput {

Engine::Engine(const EngineConfig& config) {
    log::info("kaputengin starting");
    m_window = std::make_unique<Window>(config.window);

    if (!gl::load(&glfwGetProcAddress)) throw std::runtime_error("Failed to load OpenGL functions");
    log::info("OpenGL: {}", reinterpret_cast<const char*>(gl::GetString(gl::VERSION)));
    log::info("GPU:    {}", reinterpret_cast<const char*>(gl::GetString(gl::RENDERER)));
    gl::Enable(gl::MULTISAMPLE);

    m_jobs = std::make_unique<JobSystem>(config.workerThreads);
}

Engine::~Engine() {
    m_jobs.reset();   // najpierw watki robocze
    m_window.reset(); // potem kontekst GL i okno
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
        if (fb.x > 0 && fb.y > 0) {
            gl::Viewport(0, 0, fb.x, fb.y);
            app.onRender(*this);
        }

        m_window->swapBuffers();
        ++m_frame;
    }

    app.onShutdown(*this);
    return 0;
}

} // namespace kaput
