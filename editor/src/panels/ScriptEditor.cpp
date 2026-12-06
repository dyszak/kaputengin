#include "panels/Panels.h"

#include <kaput/ui/ImGuiLayer.h>

#include <algorithm>
#include <imgui.h>
#include <string>

namespace kaput::editor {
namespace {

// InputText na std::string (bufor rosnie razem z tekstem).
int resizeCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

} // namespace

void drawScriptEditor(EditorContext& ctx) {
    if (!ctx.openScriptId.valid()) return;
    scene::Entity script = ctx.scene.findById(ctx.openScriptId);
    if (!script || !script.has<scene::ScriptComponent>()) {
        ctx.openScriptId = UUID(0); // skrypt usuniety
        return;
    }

    const std::string title = "Skrypt: " + script.name() + kScriptEditorWindow;
    // Za pierwszym razem na srodku ekranu (potem ImGui pamieta pozycje / dokowanie w kaputstudio.ini).
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.45f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(760, 560), ImGuiCond_FirstUseEver);
    bool open = true;
    if (ImGui::Begin(title.c_str(), &open)) {
        auto& component = script.get<scene::ScriptComponent>();
        const scene::Entity parent = script.parent();
        ImGui::TextDisabled("script.Parent = %s", parent ? parent.name().c_str() : "workspace");
        ImGui::SameLine();
        if (ImGui::Checkbox("Włączony", &component.enabled)) ctx.dirty = true;
        if (ImGui::IsItemActivated()) ctx.beginEdit();
        ImGui::SameLine();
        const auto lines = std::count(component.source.begin(), component.source.end(), '\n') + 1;
        ImGui::TextDisabled("| %d linii", static_cast<int>(lines));
        if (ctx.playing) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Gra trwa - kod tylko do odczytu (Stop, aby edytować)");
        }

        ImGuiInputTextFlags flags = ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackResize;
        if (ctx.playing) flags |= ImGuiInputTextFlags_ReadOnly;

        ImGui::PushFont(ImGuiLayer::monoFont());
        std::string& source = component.source;
        if (ImGui::InputTextMultiline("##source", source.data(), source.capacity() + 1, ImVec2(-FLT_MIN, -FLT_MIN),
                                      flags, resizeCallback, &source))
            ctx.dirty = true;
        if (ImGui::IsItemActivated()) ctx.beginEdit(); // jedna migawka cofania na sesje edycji
        ImGui::PopFont();
    }
    ImGui::End();
    if (!open) ctx.openScriptId = UUID(0);
}

} // namespace kaput::editor
