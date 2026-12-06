#include "panels/Panels.h"

#include <imgui.h>
#include <imgui_internal.h> // SeparatorEx

namespace kaput::editor {
namespace {

// Przycisk narzedzia podswietlony, gdy aktywny (jak "wcisniety" przycisk wstazki).
bool toolButton(const char* label, bool active, const char* tooltip) {
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::Button(label, ImVec2(0, ImGui::GetFrameHeight() * 1.6f));
    if (active) ImGui::PopStyleColor();
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tooltip);
    return clicked;
}

void groupLabel(const char* text) {
    ImGui::SameLine();
    ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", text);
    ImGui::SameLine();
}

} // namespace

float drawToolbar(EditorContext& ctx) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float height = ImGui::GetFrameHeight() * 1.6f + ImGui::GetStyle().WindowPadding.y * 2.0f;
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, height));
    ImGui::SetNextWindowViewport(vp->ID);

    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg));
    ImGui::Begin("##Toolbar", nullptr, flags);
    ImGui::PopStyleColor();

    ImGui::TextDisabled("Narzędzia");
    ImGui::SameLine();
    if (toolButton("Zaznacz", ctx.tool == Tool::Select, "Zaznaczanie (Ctrl+1)")) ctx.tool = Tool::Select;
    ImGui::SameLine();
    if (toolButton("Przesuń", ctx.tool == Tool::Move, "Przesuwanie (Ctrl+2)")) ctx.tool = Tool::Move;
    ImGui::SameLine();
    if (toolButton("Skaluj", ctx.tool == Tool::Scale, "Zmiana rozmiaru (Ctrl+3)")) ctx.tool = Tool::Scale;
    ImGui::SameLine();
    if (toolButton("Obróć", ctx.tool == Tool::Rotate, "Obracanie (Ctrl+4)")) ctx.tool = Tool::Rotate;
    ImGui::SameLine();
    if (toolButton(ctx.localSpace ? "Lokalnie" : "Globalnie", false,
                   "Układ gizmo: lokalny obiektu / globalny świata"))
        ctx.localSpace = !ctx.localSpace;

    groupLabel("Przyciąganie");
    const float fieldWidth = ImGui::GetFontSize() * 3.2f;
    ImGui::AlignTextToFramePadding();
    ImGui::Checkbox("##snap", &ctx.snap.enabled);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Włącz/wyłącz przyciąganie do siatki");
    ImGui::BeginDisabled(!ctx.snap.enabled);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fieldWidth);
    ImGui::DragFloat("m##move", &ctx.snap.move, 0.05f, 0.05f, 100.0f, "%.2f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fieldWidth);
    ImGui::DragFloat("°##rot", &ctx.snap.rotate, 0.5f, 1.0f, 90.0f, "%.0f");
    ImGui::EndDisabled();

    groupLabel("Wstaw");
    if (toolButton("Blok", false, "Wstaw blok przed kamerą")) ctx.insertPart(geometry::PrimitiveShape::Block);
    ImGui::SameLine();
    if (toolButton("Kula", false, "Wstaw kulę")) ctx.insertPart(geometry::PrimitiveShape::Sphere);
    ImGui::SameLine();
    if (toolButton("Walec", false, "Wstaw walec")) ctx.insertPart(geometry::PrimitiveShape::Cylinder);
    ImGui::SameLine();
    if (toolButton("Klin", false, "Wstaw klin")) ctx.insertPart(geometry::PrimitiveShape::Wedge);

    groupLabel("Test");
    ImGui::BeginDisabled();
    toolButton("Graj", false, nullptr);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Tryb gry pojawi się razem ze skryptami i fizyką (zob. docs/ROADMAP.md)");

    ImGui::End();
    return height;
}

} // namespace kaput::editor
