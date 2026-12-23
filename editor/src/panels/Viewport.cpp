#include "panels/Panels.h"

#include <kaput/Engine.h>
#include <kaput/math/Ray.h>

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
// ImGuizmo wymaga wczesniejszego imgui.h.
#include <ImGuizmo.h>

namespace kaput::editor {
namespace {

using scene::Entity;

ImGuizmo::OPERATION gizmoOperation(Tool tool) {
    switch (tool) {
    case Tool::Scale: return ImGuizmo::SCALE;
    case Tool::Rotate: return ImGuizmo::ROTATE;
    default: return ImGuizmo::TRANSLATE;
    }
}

void drawGizmo(EditorContext& ctx, bool hovered) {
    Entity selected = ctx.selection();
    if (!selected || ctx.tool == Tool::Select) return;

    const ImGuiIO& io = ImGui::GetIO();
    const float aspect = io.DisplaySize.x / std::max(io.DisplaySize.y, 1.0f);
    const glm::dvec3 origin = ctx.sceneRenderer->origin().origin();

    // Gizmo pracuje w przestrzeni renderowania (wzgledem floating origin) - floaty wystarczaja.
    glm::dmat4 world = ctx.scene.worldMatrix(selected);
    world[3] -= glm::dvec4(origin, 0.0);
    glm::mat4 model(world);
    const glm::mat4 view = ctx.sceneRenderer->view(ctx.camera);
    // ImGuizmo dostaje zwykla (nie reverse-Z) projekcje - sluzy tylko do rzutowania na ekran.
    const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(ctx.camera.fovDeg), aspect, ctx.camera.nearPlane,
                                                 ctx.camera.farPlane);

    const ImGuizmo::OPERATION op = gizmoOperation(ctx.tool);
    const ImGuizmo::MODE mode = (ctx.localSpace || op == ImGuizmo::SCALE) ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
    float snap[3] = {ctx.snap.move, ctx.snap.move, ctx.snap.move};
    if (op == ImGuizmo::ROTATE) snap[0] = snap[1] = snap[2] = ctx.snap.rotate;
    if (op == ImGuizmo::SCALE) snap[0] = snap[1] = snap[2] = ctx.snap.scale;

    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y);

    // Migawka do cofania w chwili chwycenia uchwytu (Manipulate zmienia macierz juz w tej klatce).
    if (hovered && ImGuizmo::IsOver() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ctx.beginEdit();

    if (ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj), op, mode, glm::value_ptr(model), nullptr,
                             ctx.snap.enabled ? snap : nullptr)) {
        glm::dmat4 result(model);
        result[3] += glm::dvec4(origin, 0.0);
        ctx.scene.setWorldMatrix(selected, result);
        ctx.dirty = true;
    }
}

void pick(EditorContext& ctx) {
    const ImGuiIO& io = ImGui::GetIO();
    const glm::vec2 ndc{2.0f * io.MousePos.x / io.DisplaySize.x - 1.0f, 1.0f - 2.0f * io.MousePos.y / io.DisplaySize.y};
    const float aspect = io.DisplaySize.x / std::max(io.DisplaySize.y, 1.0f);
    const glm::mat4 invViewProj = glm::inverse(ctx.sceneRenderer->viewProj(ctx.camera, aspect));
    const Ray ray = screenRay(ndc, invViewProj, ctx.sceneRenderer->origin().origin());

    if (auto hit = ctx.scene.raycast(ray)) ctx.select(hit->entity);
    else ctx.clearSelection();
}

// Ikony swiatel (sa niewidoczne w scenie): kolko z promieniami w kolorze swiatla, reflektor ze strzalka.
// Zwraca swiatlo pod kursorem (do zaznaczania kliknieciem).
Entity drawLightIcons(EditorContext& ctx, bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();
    const float aspect = io.DisplaySize.x / std::max(io.DisplaySize.y, 1.0f);
    const glm::mat4 viewProj = ctx.sceneRenderer->viewProj(ctx.camera, aspect);
    const glm::dvec3 origin = ctx.sceneRenderer->origin().origin();
    auto toScreen = [&](const glm::vec3& p, ImVec2& out) {
        const glm::vec4 clip = viewProj * glm::vec4(p, 1.0f);
        if (clip.w <= 0.05f) return false;
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        out = ImVec2((ndc.x * 0.5f + 0.5f) * io.DisplaySize.x, (0.5f - ndc.y * 0.5f) * io.DisplaySize.y);
        return true;
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = ImGui::GetFontSize() * 0.45f;
    Entity under;
    float best = r * 1.8f;
    auto view = ctx.scene.registry().view<scene::LightComponent>();
    for (const entt::entity handle : view) {
        const auto& light = view.get<scene::LightComponent>(handle);
        const Entity e = ctx.scene.wrap(handle);
        const glm::dmat4 world = ctx.scene.worldMatrix(e);
        const glm::vec3 pos(glm::dvec3(world[3]) - origin);
        ImVec2 c;
        if (!toScreen(pos, c)) continue;
        const bool selected = ctx.selection() == e;
        const ImU32 col = light.enabled ? ImGui::ColorConvertFloat4ToU32(ImVec4(light.color.r, light.color.g, light.color.b, 1.0f))
                                        : IM_COL32(120, 120, 120, 255);
        dl->AddCircleFilled(c, r + 2.0f, IM_COL32(20, 20, 24, 170));
        dl->AddCircleFilled(c, r * 0.55f, col);
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * 0.785398f;
            const ImVec2 d(std::cos(a), std::sin(a));
            dl->AddLine(ImVec2(c.x + d.x * r * 0.75f, c.y + d.y * r * 0.75f), ImVec2(c.x + d.x * r * 1.3f, c.y + d.y * r * 1.3f),
                        col, 1.5f);
        }
        if (selected) dl->AddCircle(c, r * 1.7f, IM_COL32(80, 170, 255, 255), 0, 2.0f);
        if (light.type == scene::LightType::Spot) {
            const glm::dvec3 axis = -glm::dvec3(world[2]);
            if (glm::length(axis) > 1e-9) {
                ImVec2 tip;
                const float len = std::min(light.range * 0.25f, 4.0f);
                if (toScreen(pos + glm::vec3(glm::normalize(axis)) * len, tip)) dl->AddLine(c, tip, col, 2.0f);
            }
        }
        const float dx = io.MousePos.x - c.x, dy = io.MousePos.y - c.y;
        const float dist = std::sqrt(dx * dx + dy * dy);
        if (hovered && dist < best) {
            best = dist;
            under = e;
        }
    }
    return under;
}

// Gra z postacia: WASD - ruch wzgledem kamery, Spacja - skok, PPM - obrot kamery, kolko - przyblizenie.
void controlPlayer(EditorContext& ctx, const Input& input, const ViewportState& state, bool keyboardFree) {
    PlayerCamera& cam = ctx.playerCamera;
    if (state.looking) {
        const glm::dvec2 d = input.mouseDelta();
        cam.yawDeg = std::fmod(cam.yawDeg + static_cast<float>(d.x) * ctx.camera.sensitivity, 360.0f);
        cam.pitchDeg = std::clamp(cam.pitchDeg - static_cast<float>(d.y) * ctx.camera.sensitivity, -80.0f, 60.0f);
    }
    if ((state.hovered || state.looking) && input.scroll() != 0.0)
        cam.distance = std::clamp(cam.distance * std::pow(0.85, input.scroll()), 2.0, 80.0);

    glm::dvec3 move(0.0);
    bool jump = false;
    if (keyboardFree) {
        const double yaw = glm::radians(static_cast<double>(cam.yawDeg));
        const glm::dvec3 forward(std::cos(yaw), 0.0, std::sin(yaw));
        const glm::dvec3 right(-forward.z, 0.0, forward.x);
        if (input.down(Key::W) || input.down(Key::Up)) move += forward;
        if (input.down(Key::S) || input.down(Key::Down)) move -= forward;
        if (input.down(Key::D) || input.down(Key::Right)) move += right;
        if (input.down(Key::A) || input.down(Key::Left)) move -= right;
        if (glm::length(move) > 1e-6) move = glm::normalize(move);
        jump = input.down(Key::Space);
    }
    ctx.playerMove = move;
    ctx.playerJump = jump;
}

void drawStats(EditorContext& ctx, const ViewportRect& rect) {
    const auto& s = ctx.sceneRenderer->stats();
    ImGui::SetNextWindowPos(ImVec2(rect.x + 10.0f, rect.y + 10.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##ViewportStats", nullptr, flags)) {
        const auto& p = ctx.camera.position;
        ImGui::Text("%.0f FPS  (%.2f ms)", ImGui::GetIO().Framerate, 1000.0f / ImGui::GetIO().Framerate);
        ImGui::Text("Kamera: %.1f, %.1f, %.1f", p.x, p.y, p.z);
        ImGui::Text("Prędkość: %.0f m/s", ctx.camera.speed);
        ImGui::Text("Chunki: %zu/%zu (rysowane %zu)", s.streaming.residentChunks, s.streaming.desiredChunks,
                    s.terrain.drawnChunks);
        ImGui::Text("Party: %zu (wirtualna geometria: %zu, klasycznie w kadrze: %zu, odrzucone z odległości: %zu)",
                    s.meshes.parts, s.meshes.clusterParts, s.meshes.drawnParts,
                    s.meshes.distanceCulled);
        ImGui::Text("Światła: %u", s.lights);
        if (s.clusters.instances > 0) {
            const auto& c = s.clusters;
            ImGui::Text("Klastry: %zu/%zu instancji, %zu klastrów, %zu tys. trójkątów (programowo: %zu klastrów)",
                        c.visibleInstances, c.instances, c.clusters, c.triangles / 1000, c.softwareClusters);
            ImGui::Text("  cienie: %zu klastrów, %zu tys. trójkątów; zasłonięte (Hi-Z): %zu; %s", c.shadowClusters,
                        c.shadowTriangles / 1000, c.occluded,
                        c.visibilityBuffer ? "bufor widoczności" : "rysowanie bezpośrednie");
            if (c.voxelInstances > 0)
                ImGui::Text("  woksele (daleko): %zu instancji, %zu tys. promieni", c.voxelInstances, c.voxelPixels / 1000);
            if (s.trees.proxyChunks > 0)
                ImGui::Text("  las po horyzont: %zu chunków, %zu węzłów, %zu tys. promieni, %.1f MB", s.trees.proxyChunks,
                            c.proxyNodes, c.proxyPixels / 1000, static_cast<double>(s.trees.proxyBytes) / 1048576.0);
            if (c.overflow != 0)
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "  Przepełnienie list klastrów: 0x%x", c.overflow);
        }
        // Czas GPU per etap klatki (timestampy, wygladzone); pomijamy etapy ponizej 0,05 ms.
        const GpuTimings& gpu = ctx.engine->renderer().gpuTimings();
        if (gpu.available) {
            ImGui::Text("GPU: %.2f ms", gpu.totalMs);
            for (std::size_t i = 0; i < kGpuPhaseCount; ++i)
                if (gpu.ms[i] >= 0.05f)
                    ImGui::Text("  %-22s %6.2f ms", gpuPhaseName(static_cast<GpuPhase>(i)), gpu.ms[i]);
        }
        if (s.trees.chunks > 0)
            ImGui::Text("Drzewa: %zu chunków, %zu tys. miejsc, %zu komórek, %zu tys. w komórkach, %zu tys. instancji "
                        "(kadr i cienie)",
                        s.trees.chunks, s.trees.trees / 1000, s.trees.cells, s.trees.present / 1000, s.trees.visible / 1000);
        if (ctx.physics) {
            const auto& ps = ctx.physics->stats();
            ImGui::Text("Fizyka: %zu ciał (%zu ruchome, %zu aktywne), teren %zu, %.2f ms", ps.bodies,
                        ps.dynamicBodies, ps.activeBodies, ps.terrainChunks, ps.stepMs);
            if (auto ch = ctx.physics->character())
                ImGui::Text("Gracz: %.1f, %.1f, %.1f %s", ch->position.x, ch->position.y, ch->position.z,
                            ch->onGround ? "(na ziemi)" : "(w powietrzu)");
        }
    }
    ImGui::End();
}

} // namespace

void drawViewport(EditorContext& ctx, const ViewportRect& rect, ViewportState& state) {
    Engine& engine = *ctx.engine;
    const ImGuiIO& io = ImGui::GetIO();

    // Przezroczyste okno nad srodkowym wezlem dokowania: daje poprawne "hover"
    // (myszka nad widokiem 3D, a nie nad panelem) i liste rysowania dla gizmo.
    ImGui::SetNextWindowPos(ImVec2(rect.x, rect.y));
    ImGui::SetNextWindowSize(ImVec2(rect.width, rect.height));
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##Viewport", nullptr, flags);
    ImGui::PopStyleVar();

    state.hovered = ImGui::IsWindowHovered();
    if (ctx.playing) {
        // Ramka przypomina, ze zmiany w trakcie gry zostana cofniete po Stop.
        ImGui::GetWindowDrawList()->AddRect(ImVec2(rect.x + 1, rect.y + 1),
                                            ImVec2(rect.x + rect.width - 1, rect.y + rect.height - 1),
                                            IM_COL32(240, 160, 40, 255), 0.0f, 0, 3.0f);
    }
    const Entity lightUnderMouse = ctx.playing ? Entity{} : drawLightIcons(ctx, state.hovered);
    drawGizmo(ctx, state.hovered);

    // --- kamera: PPM = rozgladanie (jak w Roblox Studio), WASD gdy mysz nad widokiem ---
    Input& input = engine.input();
    if (state.hovered && input.mousePressed(MouseButton::Right)) {
        state.looking = true;
        engine.window().setCursorCaptured(true);
    }
    if (state.looking && !input.mouseDown(MouseButton::Right)) {
        state.looking = false;
        engine.window().setCursorCaptured(false);
    }
    const bool keyboardFree = !io.WantTextInput && !io.KeyCtrl;
    if (ctx.hasPlayer()) {
        controlPlayer(ctx, input, state, keyboardFree);
    } else if ((state.hovered || state.looking) && keyboardFree) {
        ctx.camera.update(input, engine.deltaTime(), state.looking);
    }

    // --- zaznaczanie kliknieciem ---
    if (state.hovered && !state.looking && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGuizmo::IsOver()) {
        if (lightUnderMouse) ctx.select(lightUnderMouse);
        else pick(ctx);
    }
    if ((state.hovered || state.looking) && keyboardFree && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        ctx.focusSelection();
    }

    ImGui::End();

    if (ctx.showStats) drawStats(ctx, rect);
}

} // namespace kaput::editor
