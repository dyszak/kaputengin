// Przyklad "openworld": minimalna gra na kaputengin - lot nad nieskonczonym terenem.
// Pokazuje, jak uzyc silnika bez edytora: Scene + SceneRenderer + FlyCamera.
//
// Sterowanie:
//   PPM (przytrzymaj) / Tab  - rozgladanie sie mysza
//   W A S D, Q/E (Spacja)     - ruch, dol/gora
//   Shift / Ctrl              - szybciej x10 / wolniej x0.1
//   Kolko myszy               - zmiana predkosci bazowej
//   F1 wireframe, F2 teleport +100 km, F3 powrot na start, Esc wyjscie
//
// Argumenty: --camera x y z yaw pitch  (pozycja startowa kamery, np. do zrzutow ekranu)
//            --quality low|medium|high|epic  (jakosc grafiki, domyslnie high)
//            --waves 0..1  (stan morza: 0 = gladko, 1 = sztorm)
//            --clouds 0..1  (zachmurzenie)
//            --wind 0..1  (wiatr w trawie)
//            --grass-height <m>  (srednia wysokosc zdzbla)
//            --grass <m>  (zasieg trawy, 0 = bez trawy)
//            --ibl 0|1  (oswietlenie z otoczenia)
//            --scale 0.5..2  (rozdzielczosc sceny; < 1 z TAA = upscaling TAA)
//            --taa 0|1  (wygladzanie czasowe)

#include <kaput/Engine.h>
#include <kaput/camera/FlyCamera.h>
#include <kaput/core/Log.h>
#include <kaput/render/SceneRenderer.h>
#include <kaput/scene/Scene.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <imgui.h>
#include <memory>

using namespace kaput;

class OpenWorldSample final : public Application {
public:
    // Pozycja startowa (x, y, z, yaw, pitch) zamiast domyslnej.
    void setStartCamera(const double (&v)[5]) {
        m_start = {v[0], v[1], v[2]};
        m_startYaw = static_cast<float>(v[3]);
        m_startPitch = static_cast<float>(v[4]);
    }

    void setWaves(float waves) { m_scene.settings().terrain.waterWaves = waves; }
    void setClouds(float cover) { m_scene.settings().lighting.cloudCover = cover; }
    void setWind(float wind) { m_scene.settings().terrain.wind = wind; }
    void setGrassHeight(float h) { m_scene.settings().terrain.grassHeight = h; }

    void onInit(Engine& engine) override {
        m_sceneRenderer = std::make_unique<SceneRenderer>(engine.renderer(), engine.jobs());

        // Kilka obiektow w poblizu startu, zeby bylo widac Party.
        for (int i = 0; i < 5; ++i) {
            auto part = m_scene.createPart("Wieza", geometry::PrimitiveShape::Cylinder);
            part.transform().position = {i * 30.0 - 60.0, 160.0, -120.0};
            part.transform().scale = {8.0, 40.0, 8.0};
            part.get<scene::PartComponent>().color = {0.85f, 0.35f + i * 0.1f, 0.2f};
        }
        // Ruchomy blok miedzy wiezami (wektory ruchu TAA: bez smug za obiektem).
        auto block = m_scene.createPart("Wahadlo", geometry::PrimitiveShape::Block);
        block.transform().position = {-30.0, 165.0, -110.0};
        block.transform().scale = {6.0, 6.0, 6.0};
        block.get<scene::PartComponent>().color = {0.2f, 0.45f, 0.9f};
        m_block = block.handle();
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

        // Glaz na lace (trawa wokol rozchylona, pod nim jej nie ma) - gdy teren w tym miejscu jest juz wczytany.
        if (!m_rockPlaced) {
            if (auto h = m_sceneRenderer->terrainHeight(-3548.0, -3962.0)) {
                auto rock = m_scene.createPart("Glaz", geometry::PrimitiveShape::Sphere);
                rock.transform().position = {-3548.0, *h + 0.6, -3962.0};
                rock.transform().scale = {2.5, 2.0, 2.5};
                rock.get<scene::PartComponent>().color = {0.45f, 0.44f, 0.42f};
                m_rockPlaced = true;
            }
        }

        m_time += dt;
        scene::Entity block{m_block, &m_scene};
        block.transform().position.x = -30.0 + 45.0 * std::sin(m_time * 0.8);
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
        ImGui::Text("Party: %zu/%zu (odrzucone z odleglosci: %zu)", s.meshes.drawnParts, s.meshes.parts,
                    s.meshes.distanceCulled);
        if (s.terrain.grassTiles > 0)
            ImGui::Text("Trawa: %zu kafelkow, do %zu tys. zdzbel", s.terrain.grassTiles, s.terrain.grassBlades / 1000);
        if (s.trees.chunks > 0)
            ImGui::Text("Drzewa: %zu chunkow, %zu tys. miejsc, %zu komorek, %zu tys. w komorkach, %zu tys. w kadrze, "
                        "zasloniete (Hi-Z): %zu tys.",
                        s.trees.chunks, s.trees.trees / 1000, s.trees.cells, s.trees.present / 1000, s.trees.visible / 1000,
                        s.trees.occluded / 1000);
        ImGui::End();
    }

    void onRender(Engine&, const FrameContext& frame) override {
        m_sceneRenderer->render(frame, m_scene, m_camera, {.wireframe = m_wireframe});
    }

    void onShutdown(Engine&) override { m_sceneRenderer.reset(); }

private:
    void resetCamera() {
        m_camera.position = m_start;
        m_camera.yawDeg = m_startYaw;
        m_camera.pitchDeg = m_startPitch;
    }

    scene::Scene m_scene;
    std::unique_ptr<SceneRenderer> m_sceneRenderer;
    FlyCamera m_camera;
    bool m_wireframe = false;
    entt::entity m_block = entt::null;
    double m_time = 0.0;
    bool m_rockPlaced = false;
    world::WorldPos m_start{0.0, 200.0, 0.0};
    float m_startYaw = -90.0f;
    float m_startPitch = -10.0f;
};

int main(int argc, char** argv) {
    try {
        EngineConfig config;
        config.window.title = "kaputengin - openworld";
        config.enableImGui = true;
        config.imgui.iniFile = ""; // overlay nie potrzebuje zapisu ukladu
        for (int i = 1; i + 1 < argc; ++i) {
            if (std::strcmp(argv[i], "--quality") != 0) continue;
            const char* q = argv[i + 1];
            if (!std::strcmp(q, "low")) config.graphics = graphicsPreset(GraphicsQuality::Low);
            if (!std::strcmp(q, "medium")) config.graphics = graphicsPreset(GraphicsQuality::Medium);
            if (!std::strcmp(q, "high")) config.graphics = graphicsPreset(GraphicsQuality::High);
            if (!std::strcmp(q, "epic")) config.graphics = graphicsPreset(GraphicsQuality::Epic);
        }
        for (int i = 1; i + 1 < argc; ++i)
            if (!std::strcmp(argv[i], "--grass")) config.graphics.grassDistance = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--ibl")) config.graphics.environmentLighting = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--scale")) config.graphics.renderScale = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--taa")) config.graphics.taa = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--trees")) config.graphics.treeDistance = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--tree-detail")) config.graphics.treeDetail = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--occlusion")) config.graphics.occlusionCulling = std::atoi(argv[i + 1]) != 0;
        Engine engine(config);
        OpenWorldSample app;
        for (int i = 1; i + 5 < argc; ++i) {
            if (std::strcmp(argv[i], "--camera") != 0) continue;
            double v[5];
            for (int k = 0; k < 5; ++k) v[k] = std::atof(argv[i + 1 + k]);
            app.setStartCamera(v);
        }
        for (int i = 1; i + 1 < argc; ++i)
            if (!std::strcmp(argv[i], "--waves")) app.setWaves(static_cast<float>(std::atof(argv[i + 1])));
            else if (!std::strcmp(argv[i], "--clouds")) app.setClouds(static_cast<float>(std::atof(argv[i + 1])));
            else if (!std::strcmp(argv[i], "--wind")) app.setWind(static_cast<float>(std::atof(argv[i + 1])));
            else if (!std::strcmp(argv[i], "--grass-height")) app.setGrassHeight(static_cast<float>(std::atof(argv[i + 1])));
        return engine.run(app);
    } catch (const std::exception& e) {
        log::error("Fatal: {}", e.what());
        return 1;
    }
}
