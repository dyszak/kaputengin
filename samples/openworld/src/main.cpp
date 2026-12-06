// Przyklad "openworld": minimalna gra na kaputengin - lot nad nieskonczonym terenem.
// Pokazuje, jak uzyc silnika bez edytora: Scene + SceneRenderer + FlyCamera.
//
// Sterowanie:
//   PPM (przytrzymaj) / Tab  - rozgladanie sie mysza
//   W A S D, Q/E (Spacja)     - ruch, dol/gora
//   Shift / Ctrl              - szybciej x10 / wolniej x0.1
//   Kolko myszy               - zmiana predkosci bazowej
//   F1 wireframe, F2 teleport +100 km, F3 powrot na start, Esc wyjscie

#include <kaput/Engine.h>
#include <kaput/camera/FlyCamera.h>
#include <kaput/core/Log.h>
#include <kaput/render/SceneRenderer.h>
#include <kaput/scene/Scene.h>

#include <algorithm>
#include <imgui.h>
#include <memory>

using namespace kaput;

class OpenWorldSample final : public Application {
public:
    void onInit(Engine& engine) override {
        m_sceneRenderer = std::make_unique<SceneRenderer>(engine.renderer(), engine.jobs());

        // Kilka obiektow w poblizu startu, zeby bylo widac Party.
        for (int i = 0; i < 5; ++i) {
            auto part = m_scene.createPart("Wieza", geometry::PrimitiveShape::Cylinder);
            part.transform().position = {i * 30.0 - 60.0, 160.0, -120.0};
            part.transform().scale = {8.0, 40.0, 8.0};
            part.get<scene::PartComponent>().color = {0.85f, 0.35f + i * 0.1f, 0.2f};
        }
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

        if (auto ground = m_sceneRenderer->terrainHeight(m_camera.position.x, m_camera.position.z)) {
            m_camera.position.y = std::max(m_camera.position.y, *ground + 2.0);
        }
        m_sceneRenderer->update(m_scene, m_camera.position);
    }

    void onGui(Engine&) override {
        // Prosty overlay ze statystykami (Dear ImGui).
        const auto& s = m_sceneRenderer->stats();
        ImGui::SetNextWindowPos(ImVec2(10, 10));
        ImGui::SetNextWindowBgAlpha(0.6f);
        ImGui::Begin("Stats", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
        ImGui::Text("%.0f FPS", ImGui::GetIO().Framerate);
        ImGui::Text("Pozycja: %.0f, %.0f, %.0f", m_camera.position.x, m_camera.position.y, m_camera.position.z);
        ImGui::Text("Predkosc: %.0f m/s", m_camera.speed);
        ImGui::Text("Chunki: %zu/%zu (rysowane %zu)", s.streaming.residentChunks, s.streaming.desiredChunks,
                    s.terrain.drawnChunks);
        ImGui::Text("Party: %zu/%zu", s.meshes.drawnParts, s.meshes.parts);
        ImGui::End();
    }

    void onRender(Engine&, const FrameContext& frame) override {
        m_sceneRenderer->render(frame, m_scene, m_camera, {.wireframe = m_wireframe});
    }

    void onShutdown(Engine&) override { m_sceneRenderer.reset(); }

private:
    void resetCamera() {
        m_camera.position = {0.0, 200.0, 0.0};
        m_camera.yawDeg = -90.0f;
        m_camera.pitchDeg = -10.0f;
    }

    scene::Scene m_scene;
    std::unique_ptr<SceneRenderer> m_sceneRenderer;
    FlyCamera m_camera;
    bool m_wireframe = false;
};

int main() {
    try {
        EngineConfig config;
        config.window.title = "kaputengin - openworld";
        config.enableImGui = true;
        config.imgui.iniFile = ""; // overlay nie potrzebuje zapisu ukladu
        Engine engine(config);
        OpenWorldSample app;
        return engine.run(app);
    } catch (const std::exception& e) {
        log::error("Fatal: {}", e.what());
        return 1;
    }
}
