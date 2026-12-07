#include "panels/Panels.h"

#include <imgui.h>

namespace kaput::editor {

void drawOutput(EditorContext& ctx, bool* open) {
    if (!ImGui::Begin(kOutputWindow, open)) {
        ImGui::End();
        return;
    }

    static bool showInfo = true, showWarn = true, showError = true, autoScroll = true;
    static ImGuiTextFilter filter;
    static std::size_t lastVersion = 0;

    if (ImGui::SmallButton("Wyczyść")) ctx.logs.clear();
    ImGui::SameLine();
    ImGui::Checkbox("Info", &showInfo);
    ImGui::SameLine();
    ImGui::Checkbox("Ostrzeżenia", &showWarn);
    ImGui::SameLine();
    ImGui::Checkbox("Błędy", &showError);
    ImGui::SameLine();
    ImGui::Checkbox("Przewijaj", &autoScroll);
    ImGui::SameLine();
    filter.Draw("Filtr", ImGui::GetFontSize() * 10.0f);
    ImGui::Separator();

    ImGui::BeginChild("##log", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    for (const LogEntry& entry : ctx.logs.snapshot()) {
        ImVec4 color(0.85f, 0.85f, 0.85f, 1.0f);
        switch (entry.level) {
        case log::Level::Trace:
        case log::Level::Info:
            if (!showInfo) continue;
            break;
        case log::Level::Warn:
            if (!showWarn) continue;
            color = ImVec4(1.0f, 0.78f, 0.30f, 1.0f);
            break;
        case log::Level::Error:
            if (!showError) continue;
            color = ImVec4(1.0f, 0.40f, 0.40f, 1.0f);
            break;
        }
        if (!filter.PassFilter(entry.text.c_str())) continue;
        ImGui::TextDisabled("%8.2f", entry.time);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(entry.text.c_str());
        ImGui::PopStyleColor();
        // Blad skryptu: klik przenosi do linii w edytorze kodu.
        if (entry.level == log::Level::Error && (entry.text.find("[Lua] ") != std::string::npos || entry.text.find("[Shader] ") != std::string::npos) &&
            ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("Kliknij, aby przejść do kodu");
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ctx.openScriptFromLog(entry.text);
        }
    }
    // Przewin na dol tylko gdy przyszly nowe wpisy, a uzytkownik byl na dole.
    const std::size_t version = ctx.logs.version();
    if (autoScroll && version != lastVersion && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 20.0f)
        ImGui::SetScrollHereY(1.0f);
    lastVersion = version;
    ImGui::EndChild();

    ImGui::End();
}

} // namespace kaput::editor
