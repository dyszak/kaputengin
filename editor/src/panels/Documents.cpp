#include "panels/Panels.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace kaput::editor {

// Pasek zakladek nad widokiem 3D: Scena | skrypty | Dokumentacja API (jak karty w przegladarce / IDE).
ViewportRect drawDocumentTabs(EditorContext& ctx, const ViewportRect& central) {
    Documents& docs = ctx.documents;

    // Zakladki usunietych skryptow znikaja same (usuniecie, nowa scena, cofanie).
    std::erase_if(docs.scripts, [&](UUID id) {
        const scene::Entity e = ctx.scene.findById(id);
        return !e || !(e.has<scene::ScriptComponent>() || e.has<scene::MaterialComponent>());
    });
    if (docs.active == DocumentKind::Script &&
        std::find(docs.scripts.begin(), docs.scripts.end(), docs.activeScript) == docs.scripts.end()) {
        docs.active = docs.scripts.empty() ? DocumentKind::Scene : DocumentKind::Script;
        if (!docs.scripts.empty()) docs.activeScript = docs.scripts.back();
        docs.selectFrames = 3;
    }
    if (docs.active == DocumentKind::Docs && !docs.docsOpen) {
        docs.active = DocumentKind::Scene;
        docs.selectFrames = 3;
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float height = ImGui::GetFrameHeight() + style.FramePadding.y + 4.0f;
    ImGui::SetNextWindowPos(ImVec2(central.x, central.y));
    ImGui::SetNextWindowSize(ImVec2(central.width, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, style.Colors[ImGuiCol_MenuBarBg]);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav;
    ImGui::Begin("##DocumentTabs", nullptr, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);

    DocumentKind shown = docs.active;
    UUID shownScript = docs.activeScript;
    UUID closeRequest(0);
    bool closeDocs = false;
    const bool forcing = docs.selectFrames > 0;

    if (ImGui::BeginTabBar("##documents", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_FittingPolicyScroll)) {
        auto selectFlag = [&](DocumentKind kind, UUID script) {
            const bool target = docs.active == kind && (kind != DocumentKind::Script || docs.activeScript == script);
            return (forcing && target) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        };

        if (ImGui::BeginTabItem("Scena###doc_scene", nullptr,
                                ImGuiTabItemFlags_Leading | ImGuiTabItemFlags_NoReorder |
                                    selectFlag(DocumentKind::Scene, UUID(0)))) {
            shown = DocumentKind::Scene;
            ImGui::EndTabItem();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Widok 3D sceny");

        for (const UUID id : docs.scripts) {
            const scene::Entity script = ctx.scene.findById(id);
            const std::string label = script.name() + "###doc_script_" + std::to_string(id.value());
            bool open = true;
            if (ImGui::BeginTabItem(label.c_str(), &open, selectFlag(DocumentKind::Script, id))) {
                shown = DocumentKind::Script;
                shownScript = id;
                ImGui::EndTabItem();
            }
            if (ImGui::IsItemHovered()) {
                const scene::Entity parent = script.parent();
                ImGui::SetTooltip("Skrypt %s%s\nŚrodkowy przycisk myszy / Ctrl+W - zamknij",
                                  parent ? (parent.name() + "/").c_str() : "", script.name().c_str());
            }
            if (!open) closeRequest = id;
        }

        if (docs.docsOpen) {
            bool open = true;
            if (ImGui::BeginTabItem("Dokumentacja API###doc_api", &open, selectFlag(DocumentKind::Docs, UUID(0)))) {
                shown = DocumentKind::Docs;
                ImGui::EndTabItem();
            }
            if (!open) closeDocs = true;
        }

        // "+" - nowy skrypt w zaznaczonym obiekcie, "?" - dokumentacja
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) ctx.insertScript(ctx.selection());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Nowy skrypt (w zaznaczonym obiekcie)");
        if (ImGui::TabItemButton("?", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) ctx.openDocs();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Dokumentacja API skryptów (F1 w edytorze kodu)");
        ImGui::EndTabBar();
    }
    ImGui::End();

    // Wybor uzytkownika (klik w zakladke) - chyba ze wlasnie programowo przelaczamy.
    if (forcing) {
        const bool reached = shown == docs.active && (shown != DocumentKind::Script || shownScript == docs.activeScript);
        docs.selectFrames = reached ? 0 : docs.selectFrames - 1;
    } else {
        docs.active = shown;
        if (shown == DocumentKind::Script) docs.activeScript = shownScript;
    }

    // Ctrl+W zamyka aktywna zakladke (takze z fokusem w edytorze kodu).
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_W)) {
        if (docs.active == DocumentKind::Script) closeRequest = docs.activeScript;
        else if (docs.active == DocumentKind::Docs) closeDocs = true;
    }
    if (closeRequest.valid()) ctx.closeScript(closeRequest);
    if (closeDocs) {
        docs.docsOpen = false;
        if (docs.active == DocumentKind::Docs) {
            docs.active = docs.scripts.empty() ? DocumentKind::Scene : DocumentKind::Script;
            if (!docs.scripts.empty()) docs.activeScript = docs.scripts.back();
            docs.selectFrames = 3;
        }
    }

    return {central.x, central.y + height, central.width, std::max(central.height - height, 1.0f)};
}

} // namespace kaput::editor
