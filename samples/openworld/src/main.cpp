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
//            --taa 0|1  (wygladzanie czasowe), --ssao 0|1  (przyslanianie otoczenia)
//            --trees <m>, --occlusion 0|1  (zasieg lasu, odrzucanie Hi-Z)
//            --density 0..2  (gestosc lasu)
//            --cluster-trees <n> [--cluster-radius <m>]  (wirtualna geometria: n drzew z klastrow wokol startu)
//            --cluster-debug 0|1|2|3  (podglad klastrow: material / kolor klastra / poziom hierarchii / raster)
//            --cluster-error <px>  (prog bledu ciecia hierarchii klastrow)
//            --cluster-vis 0|1  (bufor widocznosci klastrow)
//            --cluster-shadow-error <teksele>  (prog bledu klastrow w cieniach)
//            --foliage-shadow-error <x>  (mnoznik progu cieni dla drzew geometrycznych z liscmi)
//            --vsm 0|1 --shadow-px <px> --shadow-pages <n> --far-shadows 0|1  (wirtualna mapa cieni / kaskady, teksel cienia na ekranie, pula)
//            --sun-height <stopnie> --sun-speed <stopnie/s>  (wysokosc slonca nad horyzontem, jego ruch - test odswiezania stron cieni)
//            --cluster-sw 0|1 --cluster-sw-px <px>  (raster programowy malych klastrow, prog: promien na ekranie)
//            --parts <n> --part-clusters 0|1 --part-materials 0|1 --moving-parts <n>  (test wielu Partow wokol startu;
//            Party jako wirtualna geometria; polowa Partow z materialami z biblioteki; n pierwszych krazy)
//            --bench <s> [--bench-out plik] [--label tekst]  (pomiar wydajnosci: stala kamera bez wejscia,
//                bez VSync; czeka na wczytanie terenu, 3 s rozgrzewki, potem <s> sekund pomiaru; wynik do logu
//                i jako wiersz tabeli Markdown dopisany do pliku; potem wyjscie - docs/PERFORMANCE.md)
//            --fly <m/s>  (z --bench: kamera leci prosto przed siebie na stalej wysokosci)   --cloud-steps <n>

#include <kaput/Engine.h>
#include <kaput/camera/FlyCamera.h>
#include <kaput/core/Log.h>
#include <kaput/render/ClusterTestForest.h>
#include <kaput/scene/SceneSerializer.h>
#include <kaput/shader/SurfaceShader.h>
#include <kaput/render/SceneRenderer.h>
#include <kaput/scene/Scene.h>

#include <algorithm>
#include <chrono>
#include <random>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <imgui.h>
#include <memory>
#include <string>
#include <vector>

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
    void setForestDensity(float d) { m_scene.settings().terrain.forestDensity = d; }
    void setViewDistance(int chunks) { m_scene.settings().terrain.viewDistance = chunks; }
    // Drzewa testowe wirtualnej geometrii (--cluster-trees): liczba, promien rozrzutu (m), podglad.
    void setClusterTrees(int count, double radius, int debugView, float softwarePixels) {
        m_clusterTreeCount = std::max(count, 0);
        m_clusterRadius = radius;
        m_clusterDebug = debugView;
        m_clusterSoftwarePixels = softwarePixels;
    }
    void setPartCount(int count, bool materials, int moving) { // --parts, --part-materials, --moving-parts
        m_partCount = std::max(count, 0);
        m_partMaterials = materials;
        m_movingCount = std::max(moving, 0);
    }
    // Tryb pomiaru (--bench): sekundy pomiaru, plik wynikow (pusty = tylko log), etykieta wiersza.
    void setBenchmark(double seconds, std::string out, std::string label) {
        m_benchSeconds = seconds;
        m_benchOut = std::move(out);
        m_benchLabel = std::move(label);
    }

    void setSunHeight(double degrees) { // --sun-height
        glm::vec3& sun = m_scene.settings().lighting.sunDirection;
        const glm::vec2 side = glm::normalize(glm::vec2(sun.x, sun.z)) * static_cast<float>(std::cos(glm::radians(degrees)));
        sun = {side.x, static_cast<float>(std::sin(glm::radians(degrees))), side.y};
    }
    void setSunSpeed(double degreesPerSecond) { m_sunSpeed = degreesPerSecond; } // --sun-speed
    void setBenchmarkFlight(double metersPerSecond) { m_benchSpeed = metersPerSecond; } // --fly: pomiar w locie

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
        // Podglad klastrow i prog rastra programowego - dla calej wirtualnej geometrii (las swiata, Party, las testowy).
        m_sceneRenderer->clusters().setDebugView(m_clusterDebug);
        if (m_clusterSoftwarePixels >= 0.0f) m_sceneRenderer->clusters().setSoftwareRasterPixels(m_clusterSoftwarePixels);
        if (m_clusterTreeCount > 0) createClusterTrees();
        // Test wielu Partow (--parts): "miasteczko" z prymitywow wokol startu, stawiane, gdy teren sie wczyta.
        std::mt19937 rng(77);
        std::uniform_real_distribution<double> u(-1.0, 1.0);
        std::uniform_real_distribution<float> u01(0.0f, 1.0f);
        const double partRadius = std::sqrt(static_cast<double>(m_partCount)) * 6.0;
        // --part-materials: co drugi Part z materialem z biblioteki (assets/materials, katalog roboczy = repozytorium).
        if (m_partMaterials && m_partCount > 0)
            for (const char* name : {"Lawa", "Metal", "Deski", "Cegla"}) {
                std::ifstream in(std::string("assets/materials/") + name + ".kmat", std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                std::string materialName;
                scene::MaterialComponent component;
                if (!scene::SceneSerializer::materialFromKmat(text, materialName, component)) continue;
                std::string first; // pierwszy parametr koloru (wartosci per Part)
                for (const shader::ParamInfo& p : shader::parseSurfaceShader(component.source).params)
                    if (p.type == shader::ParamType::Color) {
                        first = p.name;
                        break;
                    }
                scene::Entity material = m_scene.createMaterial(materialName, component.source);
                material.get<scene::MaterialComponent>() = std::move(component);
                m_partMaterialIds.push_back(material.id());
                m_partFirstParam.push_back(first);
            }
        for (int i = 0; i < m_partCount; ++i) {
            double x, z;
            do {
                x = u(rng);
                z = u(rng);
            } while (x * x + z * z > 1.0);
            m_partsPending.push_back({m_start.x + x * partRadius, m_start.z + z * partRadius, u01(rng), u01(rng), u01(rng)});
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

        if (m_benchSeconds <= 0.0) { // w trybie pomiaru kamera stoi (wejscie ignorowane)
            const bool mouseLook = window.cursorCaptured() || input.mouseDown(MouseButton::Right);
            m_camera.update(input, dt, mouseLook);
        } else if (m_benchSpeed > 0.0 && m_benchState != Bench::Loading) {
            // Przelot na wprost, stala wysokosc nad ziemia (lagodnie, jak lot nad lasem).
            const glm::dvec3 f(m_camera.forward());
            const double above = m_start.y - m_sceneRenderer->terrainHeight(m_start.x, m_start.z).value_or(0.0);
            m_camera.position += glm::normalize(glm::dvec3(f.x, 0.0, f.z)) * (m_benchSpeed * dt);
            const double target = m_sceneRenderer->terrainHeight(m_camera.position.x, m_camera.position.z).value_or(0.0) + above;
            m_camera.position.y += (target - m_camera.position.y) * std::min(dt * 1.5, 1.0);
        }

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

        m_clusterForest.update(*m_sceneRenderer);
        if (!m_partsPending.empty()) placeParts();
        m_time += dt;
        // --moving-parts: Party kraza (zapis przez transform() - dziennik zmian sceny; wektory ruchu klastrow).
        for (const MovingPart& p : m_moving) {
            scene::Entity e{p.handle, &m_scene};
            if (!e.valid()) continue;
            const double t = m_time * 1.5 + p.phase;
            e.transform().position = p.center + glm::dvec3(std::cos(t) * 3.0, 0.0, std::sin(t) * 3.0);
            e.transform().rotation = glm::angleAxis(t, glm::dvec3(0.0, 1.0, 0.0));
        }
        scene::Entity block{m_block, &m_scene};
        block.transform().position.x = -30.0 + 45.0 * std::sin(m_time * 0.8);
        if (m_sunSpeed != 0.0) {
            glm::vec3& sun = m_scene.settings().lighting.sunDirection;
            const auto a = static_cast<float>(glm::radians(m_sunSpeed * dt));
            sun = {sun.x * std::cos(a) - sun.z * std::sin(a), sun.y, sun.x * std::sin(a) + sun.z * std::cos(a)};
        }
        if (m_benchSeconds > 0.0) updateBenchmark(engine, dt);
    }

    void onGui(Engine& engine) override {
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
        ImGui::Text("Party: %zu (klastry: %zu, ruchome w klastrach: %zu, klasycznie w kadrze: %zu, odrzucone z odleglosci: %zu)",
                    s.meshes.parts, s.meshes.clusterParts, s.meshes.movingClusterParts, s.meshes.drawnParts,
                    s.meshes.distanceCulled);
        ImGui::Text("  przeliczone w klatce: %zu, pominiete zmiany: %zu, prepare %.2f ms", s.meshes.updatedParts,
                    s.meshes.untrackedChanges, s.meshes.prepareMs);
        if (s.terrain.grassTiles > 0)
            ImGui::Text("Trawa: %zu kafelkow, do %zu tys. zdzbel", s.terrain.grassTiles, s.terrain.grassBlades / 1000);
        if (s.trees.chunks > 0)
            ImGui::Text("Drzewa: %zu chunkow, %zu tys. miejsc, %zu komorek, %zu tys. w komorkach, %zu tys. instancji "
                        "(kadr i cienie)",
                        s.trees.chunks, s.trees.trees / 1000, s.trees.cells, s.trees.present / 1000, s.trees.visible / 1000);
        if (s.clusters.instances > 0)
            ImGui::Text("Klastry: %zu/%zu instancji, %zu klastrow, %zu tys. trojkatow, cienie %zu (%zu tys. tr.), zasloniete %zu, "
                        "wezly %zu, %s",
                        s.clusters.visibleInstances, s.clusters.instances, s.clusters.clusters, s.clusters.triangles / 1000,
                        s.clusters.shadowClusters, s.clusters.shadowTriangles / 1000, s.clusters.occluded, s.clusters.nodes,
                        s.clusters.visibilityBuffer ? "bufor widocznosci" : "rysowanie bezposrednie");
        if (s.clusters.visibilityBuffer)
            ImGui::Text("  kafle cieniowane: %zu, raster programowy: %zu klastrow, woksele: %zu instancji, %zu tys. promieni",
                        s.clusters.tiles, s.clusters.softwareClusters, s.clusters.voxelInstances, s.clusters.voxelPixels / 1000);
        if (s.trees.proxyChunks > 0)
            ImGui::Text("Daleki las: %zu chunkow, %zu wezlow w kadrze, %zu tys. promieni, %.1f MB, wypieczone %zu", s.trees.proxyChunks,
                        s.clusters.proxyNodes, s.clusters.proxyPixels / 1000, static_cast<double>(s.trees.proxyBytes) / 1048576.0,
                        s.trees.proxyBakes);
        if (s.clusters.overflow != 0)
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "  PRZEPELNIENIE list klastrow: 0x%x", s.clusters.overflow);
        if (s.shadows.active)
            ImGui::Text("Cienie: strony rysowane %u, zadane %u, bez miejsca %u, w puli %u, budzet %u, zmian %u%s", s.shadows.drawnPages,
                        s.shadows.requestedPages, s.shadows.missingPages, s.shadows.mappedPages, s.shadows.budget, s.shadows.boxes,
                        s.shadows.overflow != 0 ? " PRZEPELNIENIE" : "");
        const GpuTimings& gpu = engine.renderer().gpuTimings();
        if (gpu.available) {
            ImGui::Text("GPU: %.2f ms", gpu.totalMs);
            for (std::size_t i = 0; i < kGpuPhaseCount; ++i)
                if (gpu.ms[i] >= 0.05f)
                    ImGui::Text("  %-22s %6.2f ms", gpuPhaseName(static_cast<GpuPhase>(i)), gpu.ms[i]);
        }
        if (m_benchSeconds > 0.0)
            ImGui::Text("Pomiar: %s %.1f s", m_benchState == Bench::Loading ? "wczytywanie" :
                                              m_benchState == Bench::Warmup ? "rozgrzewka" : "pomiar",
                        m_benchTime);
        ImGui::End();
    }

    void onRender(Engine&, const FrameContext& frame) override {
        m_sceneRenderer->render(frame, m_scene, m_camera, {.wireframe = m_wireframe});
    }

    void onShutdown(Engine&) override { m_sceneRenderer.reset(); }

private:
    enum class Bench { Loading, Warmup, Measure };

    void placeParts() {
        std::vector<PendingPart> waiting;
        for (const PendingPart& p : m_partsPending) {
            const auto h = m_sceneRenderer->terrainHeight(p.x, p.z);
            if (!h) {
                waiting.push_back(p);
                continue;
            }
            if (*h < 1.5) continue;
            const auto shape = static_cast<geometry::PrimitiveShape>(static_cast<int>(p.a * 4.0f)); // blok..klin
            auto part = m_scene.createPart("Test", shape);
            const glm::dvec3 size(1.0 + p.b * 5.0, 1.0 + p.c * 9.0, 1.0 + p.a * 5.0);
            part.transform().position = {p.x, *h + size.y * 0.5 - 0.2, p.z};
            part.transform().scale = size;
            part.transform().rotation = glm::angleAxis(p.b * 6.2831853, glm::dvec3(0.0, 1.0, 0.0));
            part.get<scene::PartComponent>().color = {0.3f + 0.6f * p.a, 0.3f + 0.5f * p.c, 0.35f + 0.4f * p.b};
            if (!m_partMaterialIds.empty() && p.c < 0.5f) {
                const std::size_t mi = static_cast<std::size_t>(p.c * 8.0f) % m_partMaterialIds.size();
                auto& pc = part.get<scene::PartComponent>();
                pc.material = m_partMaterialIds[mi];
                // co drugi z wlasna wartoscia pierwszego parametru (Party z wartosciami per Part, 1.8d)
                if (p.b < 0.5f && !m_partFirstParam[mi].empty())
                    pc.materialParams[m_partFirstParam[mi]] = glm::vec4(p.a, 1.0f - p.a, p.b * 2.0f, 1.0f);
            }
            if (static_cast<int>(m_moving.size()) < m_movingCount)
                m_moving.push_back({part.handle(), part.transform().position, p.a * 6.2831853});
        }
        m_partsPending.swap(waiting);
    }

    // Las testowy klastrow (ClusterTestForest) wokol punktu startu.
    void createClusterTrees() {
        m_clusterForest.plant(*m_sceneRenderer, m_start, m_clusterTreeCount, m_clusterRadius);
    }

    void updateBenchmark(Engine& engine, double dt) {
        const auto& s = m_sceneRenderer->stats();
        m_benchTime += dt;
        if (m_benchState == Bench::Loading) {
            // Teren wczytany: wszystkie chunki w pamieci i brak zadan (najwyzej 60 s czekania).
            const bool ready = s.streaming.desiredChunks > 0 && s.streaming.residentChunks == s.streaming.desiredChunks &&
                               s.streaming.jobsInFlight == 0;
            if (ready || m_benchTime > 60.0) {
                m_benchState = Bench::Warmup;
                m_benchTime = 0.0;
            }
            return;
        }
        if (m_benchState == Bench::Warmup) {
            if (m_benchTime >= 3.0) {
                m_benchState = Bench::Measure;
                m_benchTime = 0.0;
                m_frameMs.clear();
                m_gpuSum = {};
                m_gpuFrames = 0;
                m_overflow = 0;
                m_overflowFrames = 0;
                m_drawnPages = m_missingPages = 0;
                m_maxDrawnPages = m_pageOverflowFrames = 0;
            }
            return;
        }
        m_frameMs.push_back(static_cast<float>(dt * 1000.0));
        if (const std::uint32_t o = m_sceneRenderer->stats().clusters.overflow; o != 0) {
            m_overflow |= o;
            ++m_overflowFrames;
        }
        const VirtualShadowStats& pages = m_sceneRenderer->stats().shadows;
        m_drawnPages += pages.drawnPages;
        m_maxDrawnPages = std::max(m_maxDrawnPages, pages.drawnPages);
        m_missingPages += pages.missingPages;
        if (pages.overflow != 0) ++m_pageOverflowFrames;
        const GpuTimings& gpu = engine.renderer().gpuTimingsLast();
        if (gpu.available) {
            for (std::size_t i = 0; i < kGpuPhaseCount; ++i) m_gpuSum.ms[i] += gpu.ms[i];
            m_gpuSum.totalMs += gpu.totalMs;
            ++m_gpuFrames;
        }
        if (m_benchTime < m_benchSeconds) return;
        finishBenchmark(engine);
        engine.quit();
    }

    void finishBenchmark(Engine& engine) {
        const auto& s = m_sceneRenderer->stats();
        double sum = 0.0;
        for (float v : m_frameMs) sum += v;
        const double avgMs = m_frameMs.empty() ? 0.0 : sum / static_cast<double>(m_frameMs.size());
        std::vector<float> sorted = m_frameMs;
        std::sort(sorted.begin(), sorted.end());
        const double p99 = sorted.empty() ? 0.0 : sorted[std::min(sorted.size() - 1, sorted.size() * 99 / 100)];
        const double worst = sorted.empty() ? 0.0 : sorted.back();
        // Klatki ponad budzet 60 FPS (%).
        const auto late = sorted.end() - std::upper_bound(sorted.begin(), sorted.end(), 1000.0f / 60.0f);
        const double latePercent = sorted.empty() ? 0.0 : 100.0 * static_cast<double>(late) / static_cast<double>(sorted.size());
        const auto n = static_cast<float>(std::max(m_gpuFrames, 1));
        auto gpu = [&](GpuPhase p) { return m_gpuSum.ms[static_cast<std::size_t>(p)] / n; };
        const glm::ivec2 ext = engine.window().framebufferSize();
        char line[1024];
        std::snprintf(line, sizeof line,
                      "| %s | %dx%d | %.0f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %zu | %zu | %zu | %.2f | %.2f | %zu | %zu | %.2f | %zu | %zu | %.2f | %zu | %zu | %zu | %.2f | %zu | %zu | %.2f | %zu | %zu | %zu | %zu | %zu | %.2f | %.1f |",
                      m_benchLabel.empty() ? "-" : m_benchLabel.c_str(), ext.x, ext.y, avgMs > 0.0 ? 1000.0 / avgMs : 0.0,
                      avgMs, p99, m_gpuSum.totalMs / n, gpu(GpuPhase::TreeCull), gpu(GpuPhase::Shadows),
                      gpu(GpuPhase::Grass), gpu(GpuPhase::Opaque), gpu(GpuPhase::Sky), gpu(GpuPhase::Occlusion) + gpu(GpuPhase::Transparent),
                      s.trees.trees / 1000, s.trees.present / 1000, s.trees.visible / 1000, gpu(GpuPhase::ClusterCull),
                      gpu(GpuPhase::Clusters), s.clusters.clusters, s.clusters.triangles / 1000, gpu(GpuPhase::ClusterRaster),
                      s.clusters.shadowTriangles / 1000, s.clusters.softwareClusters, gpu(GpuPhase::Parts),
                      s.meshes.clusterParts, s.meshes.drawnParts, s.clusters.uploadedInstances, s.meshes.prepareMs,
                      s.meshes.updatedParts, s.meshes.movingClusterParts, gpu(GpuPhase::ClusterVoxels),
                      s.clusters.voxelInstances, s.clusters.voxelPixels / 1000, s.clusters.proxyNodes, s.clusters.proxyPixels / 1000,
                      s.trees.proxyBytes / 1024, worst, latePercent);
        log::info("Benchmark ({} klatek, GPU {} klatek):", m_frameMs.size(), m_gpuFrames);
        if (m_overflow != 0)
            log::warn("  przepelnienie list klastrow: 0x{:x} w {} klatkach (miganie)", m_overflow, m_overflowFrames);
        if (s.shadows.active) {
            const auto frames = static_cast<double>(std::max<std::size_t>(m_frameMs.size(), 1));
            log::info("  strony cieni: rysowane sr. {:.0f} (najwiecej {}), zadane {}, w puli {}, bez miejsca sr. {:.0f}, budzet {}, przepelnienie w {} klatkach",
                      static_cast<double>(m_drawnPages) / frames, m_maxDrawnPages, s.shadows.requestedPages, s.shadows.mappedPages,
                      static_cast<double>(m_missingPages) / frames, s.shadows.budget, m_pageOverflowFrames);
        }
        for (std::size_t i = 0; i < kGpuPhaseCount; ++i)
            log::info("  {:<24} {:.2f} ms", gpuPhaseName(static_cast<GpuPhase>(i)), m_gpuSum.ms[i] / n);
        if (m_benchSpeed > 0.0)
            log::info("  koniec lotu: {:.0f} {:.0f} {:.0f}", m_camera.position.x, m_camera.position.y, m_camera.position.z);
        log::info("  najdluzsza klatka {:.2f} ms, ponad 16,7 ms: {:.1f}% klatek", worst, latePercent);
        log::info("{}", line);
        if (!m_benchOut.empty()) {
            if (std::FILE* f = std::fopen(m_benchOut.c_str(), "a")) {
                std::fprintf(f, "%s\n", line);
                std::fclose(f);
            }
        }
    }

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
    // Drzewa testowe wirtualnej geometrii.
    int m_clusterTreeCount = 0;
    double m_clusterRadius = 400.0;
    int m_clusterDebug = 0;
    float m_clusterSoftwarePixels = -1.0f; // < 0 = domyslny prog ClusterRenderer
    ClusterTestForest m_clusterForest;
    struct PendingPart {
        double x, z;
        float a, b, c; // losowe 0..1: ksztalt, rozmiar, kolor
    };
    int m_partCount = 0;
    bool m_partMaterials = false;
    int m_movingCount = 0;
    struct MovingPart {
        entt::entity handle;
        world::WorldPos center;
        double phase;
    };
    std::vector<MovingPart> m_moving;
    std::vector<UUID> m_partMaterialIds;
    std::vector<std::string> m_partFirstParam;
    std::vector<PendingPart> m_partsPending;
    // Tryb pomiaru (--bench).
    double m_benchSeconds = 0.0;
    double m_benchSpeed = 0.0; // --fly (m/s)
    std::string m_benchOut, m_benchLabel;
    Bench m_benchState = Bench::Loading;
    double m_benchTime = 0.0;
    std::uint64_t m_drawnPages = 0, m_missingPages = 0; // wirtualna mapa cieni (sumy klatek)
    std::uint32_t m_maxDrawnPages = 0, m_pageOverflowFrames = 0;
    double m_sunSpeed = 0.0; // --sun-speed (stopnie/s wokol osi pionowej)
    std::vector<float> m_frameMs;
    GpuTimings m_gpuSum;
    int m_gpuFrames = 0;
    std::uint32_t m_overflow = 0;
    int m_overflowFrames = 0;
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
            else if (!std::strcmp(argv[i], "--ssao")) config.graphics.ssao = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--trees")) config.graphics.treeDistance = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--occlusion")) config.graphics.occlusionCulling = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--bench")) config.window.vsync = false; // pomiar bez limitu klatek
            else if (!std::strcmp(argv[i], "--cloud-steps")) config.graphics.cloudSteps = std::atoi(argv[i + 1]);
            else if (!std::strcmp(argv[i], "--cluster-error")) config.graphics.clusterError = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--cluster-shadow-error")) config.graphics.clusterShadowError = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--foliage-shadow-error")) config.graphics.foliageShadowError = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--cluster-sw")) config.graphics.softwareRaster = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--part-clusters")) config.graphics.partClusters = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--cluster-vis")) config.graphics.visibilityBuffer = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--voxels")) config.graphics.farVoxels = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--near-voxels")) config.graphics.nearVoxels = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--proxy")) config.graphics.forestProxy = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--proxy-px")) config.graphics.forestProxyPixels = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--vsm")) config.graphics.virtualShadows = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--far-shadows")) config.graphics.farShadows = std::atoi(argv[i + 1]) != 0;
            else if (!std::strcmp(argv[i], "--shadow-px")) config.graphics.shadowTexels = static_cast<float>(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--shadow-pages")) config.graphics.shadowPages = static_cast<std::uint32_t>(std::atoi(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--voxel-px")) config.graphics.voxelPixels = static_cast<float>(std::atof(argv[i + 1]));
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
            else if (!std::strcmp(argv[i], "--sun-height")) app.setSunHeight(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--sun-speed")) app.setSunSpeed(std::atof(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--wind")) app.setWind(static_cast<float>(std::atof(argv[i + 1])));
            else if (!std::strcmp(argv[i], "--grass-height")) app.setGrassHeight(static_cast<float>(std::atof(argv[i + 1])));
            else if (!std::strcmp(argv[i], "--view")) app.setViewDistance(std::atoi(argv[i + 1]));
            else if (!std::strcmp(argv[i], "--density")) app.setForestDensity(static_cast<float>(std::atof(argv[i + 1])));
        {
            double benchSeconds = 0.0;
            std::string out, label;
            for (int i = 1; i + 1 < argc; ++i)
                if (!std::strcmp(argv[i], "--bench")) benchSeconds = std::atof(argv[i + 1]);
                else if (!std::strcmp(argv[i], "--bench-out")) out = argv[i + 1];
                else if (!std::strcmp(argv[i], "--label")) label = argv[i + 1];
                else if (!std::strcmp(argv[i], "--fly")) app.setBenchmarkFlight(std::atof(argv[i + 1]));
            if (benchSeconds > 0.0) app.setBenchmark(benchSeconds, std::move(out), std::move(label));
            int clusterTrees = 0, clusterDebug = 0;
            double clusterRadius = 400.0;
            float clusterSoftwarePixels = -1.0f;
            for (int i = 1; i + 1 < argc; ++i)
                if (!std::strcmp(argv[i], "--cluster-trees")) clusterTrees = std::atoi(argv[i + 1]);
                else if (!std::strcmp(argv[i], "--cluster-radius")) clusterRadius = std::atof(argv[i + 1]);
                else if (!std::strcmp(argv[i], "--cluster-debug")) clusterDebug = std::atoi(argv[i + 1]);
                else if (!std::strcmp(argv[i], "--cluster-sw-px")) clusterSoftwarePixels = static_cast<float>(std::atof(argv[i + 1]));
            app.setClusterTrees(clusterTrees, clusterRadius, clusterDebug, clusterSoftwarePixels);
            int parts = 0, movingParts = 0;
            bool partMaterials = false;
            for (int i = 1; i + 1 < argc; ++i)
                if (!std::strcmp(argv[i], "--parts")) parts = std::atoi(argv[i + 1]);
                else if (!std::strcmp(argv[i], "--part-materials")) partMaterials = std::atoi(argv[i + 1]) != 0;
                else if (!std::strcmp(argv[i], "--moving-parts")) movingParts = std::atoi(argv[i + 1]);
            app.setPartCount(parts, partMaterials, movingParts);
        }
        return engine.run(app);
    } catch (const std::exception& e) {
        log::error("Fatal: {}", e.what());
        return 1;
    }
}
