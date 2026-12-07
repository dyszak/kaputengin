#pragma once

#include "kaput/core/JobSystem.h"
#include "kaput/platform/Input.h"
#include "kaput/platform/Window.h"
#include "kaput/render/Renderer.h"
#include "kaput/ui/ImGuiLayer.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace kaput {

class Engine;

// Gra (lub edytor) dziedziczy po Application i nadpisuje potrzebne metody.
// Kolejnosc w kazdej klatce: onUpdate -> onGui -> onRender.
class Application {
public:
    virtual ~Application() = default;
    virtual void onInit(Engine&) {}
    virtual void onUpdate(Engine&, double /*dt*/) {}
    // Interfejs Dear ImGui (tylko gdy EngineConfig::enableImGui).
    virtual void onGui(Engine&) {}
    // Wywolywane miedzy beginFrame/endFrame - mozna nagrywac komendy do frame.cmd.
    virtual void onRender(Engine&, const FrameContext& /*frame*/) {}
    // Wywolywane przed zniszczeniem renderera - tu zwalniaj zasoby GPU.
    virtual void onShutdown(Engine&) {}
    // Utrata GPU (VK_ERROR_DEVICE_LOST, np. reset sterownika po zawieszonym shaderze). Zwolnij tu wszystkie
    // swoje zasoby GPU i zwroc true - Engine odtworzy renderer i wywola onDeviceRestored. false = koniec programu.
    virtual bool onDeviceLost(Engine&) { return false; }
    virtual void onDeviceRestored(Engine&) {}
};

struct EngineConfig {
    WindowDesc window;
    unsigned workerThreads = 0; // 0 = automatycznie
    bool enableImGui = false;
    GraphicsSettings graphics; // jakosc grafiki (presety: graphicsPreset), zmiana w trakcie: Engine::setGraphics
    ImGuiLayerDesc imgui;
#ifdef NDEBUG
    bool enableValidation = false;
#else
    bool enableValidation = true; // warstwy walidacji Vulkan (jesli zainstalowany Vulkan SDK)
#endif
};

class Engine {
public:
    explicit Engine(const EngineConfig& config = {});
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Glowna petla: wejscie -> update -> UI -> render (Vulkan) -> present.
    int run(Application& app);
    void quit() { m_running = false; }

    [[nodiscard]] Window& window() { return *m_window; }
    [[nodiscard]] Input& input() { return m_input; }
    [[nodiscard]] JobSystem& jobs() { return *m_jobs; }
    [[nodiscard]] Renderer& renderer() { return *m_renderer; }
    [[nodiscard]] ImGuiLayer* imgui() { return m_imgui.get(); } // nullptr, gdy UI wylaczone
    // Jakosc grafiki - od nastepnej klatki, zostaje tez po odtworzeniu renderera (utrata GPU).
    void setGraphics(const GraphicsSettings& settings) {
        m_rendererDesc.graphics = sanitized(settings);
        m_renderer->setGraphics(m_rendererDesc.graphics);
    }
    [[nodiscard]] const GraphicsSettings& graphics() const { return m_rendererDesc.graphics; }
    // Antyaliasing MSAA sceny (1, 2, 4, 8) - skrot do setGraphics (jakosc staje sie "Wlasna").
    void setMsaa(int samples) {
        GraphicsSettings g = m_rendererDesc.graphics;
        g.msaa = samples;
        g.quality = GraphicsQuality::Custom;
        setGraphics(g);
    }

    [[nodiscard]] double time() const { return m_time; }
    [[nodiscard]] double deltaTime() const { return m_deltaTime; }
    [[nodiscard]] std::uint64_t frameIndex() const { return m_frame; }

private:
    bool recoverDevice(Application& app, const char* reason);

    std::unique_ptr<Window> m_window;
    RendererDesc m_rendererDesc;
    std::vector<double> m_deviceLosses; // czasy utrat GPU (petla utrat = koniec)
    std::unique_ptr<Renderer> m_renderer;
    std::unique_ptr<ImGuiLayer> m_imgui;
    std::unique_ptr<JobSystem> m_jobs;
    Input m_input;
    bool m_running = true;
    double m_time = 0.0;
    double m_deltaTime = 0.0;
    std::uint64_t m_frame = 0;
};

} // namespace kaput
