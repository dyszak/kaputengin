#include "panels/Panels.h"

#include <kaput/Engine.h>
#include <kaput/math/Ray.h>

#include <algorithm>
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
        ImGui::Text("Party: %zu/%zu", s.meshes.drawnParts, s.meshes.parts);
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
    if ((state.hovered || state.looking) && keyboardFree) {
        ctx.camera.update(input, engine.deltaTime(), state.looking);
    }

    // --- zaznaczanie kliknieciem ---
    if (state.hovered && !state.looking && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGuizmo::IsOver()) {
        pick(ctx);
    }
    if ((state.hovered || state.looking) && keyboardFree && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        ctx.focusSelection();
    }

    ImGui::End();

    if (ctx.showStats) drawStats(ctx, rect);
}

} // namespace kaput::editor
