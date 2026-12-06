// Sandbox: przykladowa "gra" pokazujaca otwarty swiat w kaputengin.
//
// Sterowanie:
//   PPM (przytrzymaj) / Tab  - rozgladanie sie mysza
//   W A S D, Q/E (Spacja)     - ruch, dol/gora
//   Shift / Ctrl              - szybciej x10 / wolniej x0.1
//   Kolko myszy               - zmiana predkosci bazowej
//   F1                        - siatka (wireframe)
//   F2                        - teleport +100 km na wschod (test floating origin)
//   F3                        - powrot na start
//   Esc                       - wyjscie

#include <kaput/Engine.h>
#include <kaput/core/Log.h>
#include <kaput/render/GL.h>
#include <kaput/render/TerrainRenderer.h>
#include <kaput/scene/FlyCamera.h>
#include <kaput/world/FloatingOrigin.h>
#include <kaput/world/TerrainGenerator.h>
#include <kaput/world/WorldStreamer.h>

#include <algorithm>
#include <format>
#include <memory>

using namespace kaput;

class OpenWorldDemo final : public Application {
public:
    void onInit(Engine& engine) override {
        world::TerrainSettings terrainSettings;
        terrainSettings.seed = 20261206;
        m_terrain = std::make_shared<world::TerrainGenerator>(terrainSettings);

        world::StreamingSettings streaming;
        streaming.viewDistance = 16; // 16 chunkow * 256 m = ~4 km widocznosci
        m_streamer = std::make_unique<world::WorldStreamer>(m_terrain, engine.jobs(), streaming);
        m_renderer = std::make_unique<TerrainRenderer>(streaming.chunkSize);

        m_streamer->setCallbacks(
            [this](world::ChunkMeshData&& mesh) { m_renderer->onChunkReady(std::move(mesh)); },
            [this](world::ChunkCoord coord) { m_renderer->onChunkUnloaded(coord); });

        resetCamera();
        log::info("Controls: RMB/Tab look, WASD+QE move, Shift fast, wheel speed, F1 wireframe, "
                  "F2 teleport +100km, F3 reset, Esc quit");
    }

    void onUpdate(Engine& engine, double dt) override {
        Input& input = engine.input();
        Window& window = engine.window();

        if (input.pressed(Key::Escape)) engine.quit();
        if (input.pressed(Key::Tab)) window.setCursorCaptured(!window.cursorCaptured());
        if (input.pressed(Key::F1)) m_wireframe = !m_wireframe;
        if (input.pressed(Key::F2)) m_camera.position.x += 100'000.0;
        if (input.pressed(Key::F3)) resetCamera();

        const bool mouseLook = window.cursorCaptured() || input.mouseDown(MouseButton::Right);
        m_camera.update(input, dt, mouseLook);

        // Nie wpadaj pod teren.
        const double ground = m_terrain->heightAt(m_camera.position.x, m_camera.position.z) + 2.0;
        m_camera.position.y = std::max(m_camera.position.y, ground);

        if (m_origin.update(m_camera.position)) {
            log::info("Floating origin rebased -> ({:.0f}, {:.0f})", m_origin.origin().x, m_origin.origin().z);
        }

        m_streamer->update(m_camera.position);
        updateTitle(engine, dt);
    }

    void onRender(Engine& engine) override {
        const glm::ivec2 fb = engine.window().framebufferSize();
        const float aspect = static_cast<float>(fb.x) / static_cast<float>(fb.y);

        TerrainRenderParams params;
        params.floatingOrigin = m_origin.origin();
        params.cameraPos = m_origin.toLocal(m_camera.position);
        params.viewProj = m_camera.projection(aspect) * m_camera.view(m_origin.origin());
        params.wireframe = m_wireframe;

        gl::ClearColor(params.skyColor.r, params.skyColor.g, params.skyColor.b, 1.0f);
        gl::Clear(gl::COLOR_BUFFER_BIT | gl::DEPTH_BUFFER_BIT);
        m_renderer->render(params);
    }

    void onShutdown(Engine&) override {
        m_streamer.reset(); // czeka na zadania w tle
        m_renderer.reset(); // zwalnia bufory GPU, poki kontekst GL zyje
    }

private:
    void resetCamera() {
        m_camera.position = {0.0, std::max(m_terrain->heightAt(0.0, 0.0), 0.0) + 120.0, 0.0};
        m_camera.yawDeg = -90.0f;
        m_camera.pitchDeg = -10.0f;
    }

    void updateTitle(Engine& engine, double dt) {
        m_titleTimer += dt;
        ++m_titleFrames;
        if (m_titleTimer < 0.5) return;

        const auto& s = m_streamer->stats();
        const auto& r = m_renderer->stats();
        engine.window().setTitle(std::format(
            "kaputengin | {:.0f} FPS | pos ({:.0f}, {:.0f}, {:.0f}) | speed {:.0f} m/s | chunks {}/{} "
            "(drawn {}, jobs {}) | {:.1f}k tris",
            m_titleFrames / m_titleTimer, m_camera.position.x, m_camera.position.y, m_camera.position.z,
            m_camera.speed, s.residentChunks, s.desiredChunks, r.drawnChunks, s.jobsInFlight,
            static_cast<double>(r.triangles) / 1000.0));
        m_titleTimer = 0.0;
        m_titleFrames = 0;
    }

    std::shared_ptr<world::TerrainGenerator> m_terrain;
    std::unique_ptr<world::WorldStreamer> m_streamer;
    std::unique_ptr<TerrainRenderer> m_renderer;
    world::FloatingOrigin m_origin;
    FlyCamera m_camera;
    bool m_wireframe = false;
    double m_titleTimer = 0.0;
    int m_titleFrames = 0;
};

int main() {
    try {
        EngineConfig config;
        config.window.title = "kaputengin";
        Engine engine(config);
        OpenWorldDemo app;
        return engine.run(app);
    } catch (const std::exception& e) {
        log::error("Fatal: {}", e.what());
        return 1;
    }
}
