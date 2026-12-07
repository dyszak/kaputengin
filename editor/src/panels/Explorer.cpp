#include "panels/Panels.h"

#include <cstdint>
#include <cstring>
#include <imgui.h>
#include <string>

namespace kaput::editor {
namespace {

using scene::Entity;

constexpr const char* kDragPayload = "KAPUT_ENTITY";

// Mala ikonka przed nazwa: kwadrat w kolorze Partu, zolta "teczka" dla Folderu,
// albo kolorowe kolko dla wezlow specjalnych.
void drawIcon(ImVec2 itemMin, float labelOffset, ImU32 color, bool round) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float size = ImGui::GetFontSize() * 0.62f;
    const float y = itemMin.y + (ImGui::GetFrameHeight() - size) * 0.5f;
    const ImVec2 a(itemMin.x + labelOffset, y);
    const ImVec2 b(a.x + size, a.y + size);
    if (round) dl->AddCircleFilled(ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), size * 0.5f, color);
    else dl->AddRectFilled(a, b, color, 2.0f);
}

ImU32 iconColor(Entity e) {
    if (e.has<scene::PartComponent>()) {
        const glm::vec3 c = e.get<scene::PartComponent>().color;
        return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, 1.0f));
    }
    if (e.has<scene::ScriptComponent>()) {
        return e.get<scene::ScriptComponent>().enabled ? IM_COL32(170, 120, 240, 255) : IM_COL32(110, 100, 130, 255);
    }
    if (e.has<scene::MaterialComponent>()) return IM_COL32(80, 205, 215, 255);
    if (e.has<scene::LightComponent>()) {
        const auto& l = e.get<scene::LightComponent>();
        return l.enabled ? ImGui::ColorConvertFloat4ToU32(ImVec4(l.color.r, l.color.g, l.color.b, 1.0f)) : IM_COL32(110, 110, 110, 255);
    }
    return IM_COL32(230, 190, 80, 255); // Folder
}

// Cel upuszczenia: zmiana rodzica (parent = pusty -> korzen Workspace).
void dropTarget(EditorContext& ctx, Entity newParent) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kDragPayload)) {
        std::uint64_t id = 0;
        std::memcpy(&id, payload->Data, sizeof(id));
        Entity dragged = ctx.scene.findById(UUID(id));
        const bool sameParent = dragged && dragged.parent() == newParent;
        if (dragged && !sameParent && dragged != newParent &&
            !(newParent && ctx.scene.isAncestorOf(dragged, newParent))) {
            ctx.beginEdit();
            ctx.scene.setParent(dragged, newParent);
        }
    }
    ImGui::EndDragDropTarget();
}

// Zwraca true, gdy obiekt zostal usuniety (wtedy `e` jest juz niewazny).
bool contextMenu(EditorContext& ctx, Entity e) {
    if (ImGui::BeginPopupContextItem()) {
        ctx.select(e);
        if (ImGui::MenuItem("Duplikuj", "Ctrl+D")) ctx.duplicateSelection();
        if (ImGui::MenuItem("Usuń", "Delete")) {
            ctx.deleteSelection();
            // Obiekt juz nie istnieje - reszta menu (e.parent(), "Wstaw do srodka") odwolalaby sie
            // do usunietej encji EnTT (to byl crash przy usuwaniu z menu Eksploratora).
            ImGui::EndPopup();
            return true;
        }
        if (ImGui::MenuItem("Pokaż", "F")) ctx.focusSelection();
        ImGui::Separator();
        if (ImGui::BeginMenu("Wstaw do środka")) {
            if (ImGui::MenuItem("Skrypt")) ctx.insertScript(e);
            if (ImGui::MenuItem("Folder")) ctx.insertFolder(e);
            if (e.has<scene::PartComponent>() && ImGui::MenuItem("Nowy materiał dla tego Partu")) ctx.insertMaterial(e);
            for (int i = 0; i < static_cast<int>(geometry::PrimitiveShape::Count); ++i) {
                const auto shape = static_cast<geometry::PrimitiveShape>(i);
                const std::string name(geometry::primitiveName(shape));
                if (ImGui::MenuItem(name.c_str())) ctx.insertPart(shape, e);
            }
            ImGui::EndMenu();
        }
        if (e.parent() && ImGui::MenuItem("Przenieś do Workspace")) {
            ctx.beginEdit();
            ctx.scene.setParent(e, Entity{});
        }
        ImGui::EndPopup();
    }
    return false;
}

void drawEntityNode(EditorContext& ctx, Entity e) {
    const bool isSelected = ctx.selectedId == e.id();
    const bool hasChildren = !e.children().empty();

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding;
    if (isSelected) flags |= ImGuiTreeNodeFlags_Selected;
    if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

    // Odstep na ikonke; identyfikator ImGui = UUID (nazwy moga sie powtarzac).
    const std::string label = "      " + e.name() + "##" + std::to_string(e.id().value());
    const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
    drawIcon(ImGui::GetItemRectMin(), ImGui::GetTreeNodeToLabelSpacing(), iconColor(e), e.has<scene::MaterialComponent>());

    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) ctx.select(e);
    // Podwojne klikniecie: skrypt / material -> edytor kodu, inny obiekt -> kamera na obiekt.
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !hasChildren) {
        if (e.has<scene::ScriptComponent>() || e.has<scene::MaterialComponent>()) ctx.openScript(e);
        else ctx.focusSelection();
    }

    if (ImGui::BeginDragDropSource()) {
        const std::uint64_t id = e.id().value();
        ImGui::SetDragDropPayload(kDragPayload, &id, sizeof(id));
        ImGui::Text("%s", e.name().c_str());
        ImGui::EndDragDropSource();
    }
    dropTarget(ctx, e);
    const bool destroyed = contextMenu(ctx, e);

    if (hasChildren && open) {
        if (!destroyed) {
            // Kopia: dzieci moga sie zmienic w trakcie (drag & drop, usuwanie).
            const std::vector<entt::entity> children = e.children();
            for (entt::entity child : children) {
                Entity c = ctx.scene.wrap(child);
                if (c.valid()) drawEntityNode(ctx, c);
            }
        }
        ImGui::TreePop();
    }
}

void specialNode(EditorContext& ctx, const char* label, SpecialNode node, ImU32 color) {
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                               ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding;
    if (ctx.selectedSpecial == node) flags |= ImGuiTreeNodeFlags_Selected;
    ImGui::TreeNodeEx(label, flags);
    drawIcon(ImGui::GetItemRectMin(), ImGui::GetTreeNodeToLabelSpacing(), color, true);
    if (ImGui::IsItemClicked()) ctx.selectSpecial(node);
}

} // namespace

void drawExplorer(EditorContext& ctx, bool* open) {
    if (!ImGui::Begin(kExplorerWindow, open)) {
        ImGui::End();
        return;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 2.0f));

    // "Workspace" - korzen wszystkich obiektow sceny (upuszczenie tu = brak rodzica).
    ImGui::SetNextItemOpen(true, ImGuiCond_Once);
    const bool workspaceOpen = ImGui::TreeNodeEx("      Workspace", ImGuiTreeNodeFlags_SpanAvailWidth |
                                                                       ImGuiTreeNodeFlags_FramePadding |
                                                                       ImGuiTreeNodeFlags_OpenOnArrow);
    drawIcon(ImGui::GetItemRectMin(), ImGui::GetTreeNodeToLabelSpacing(), IM_COL32(90, 160, 240, 255), true);
    dropTarget(ctx, Entity{});
    if (workspaceOpen) {
        const std::vector<entt::entity> roots = ctx.scene.roots();
        for (entt::entity root : roots) {
            Entity e = ctx.scene.wrap(root);
            if (e.valid()) drawEntityNode(ctx, e);
        }
        ImGui::TreePop();
    }

    specialNode(ctx, "      Lighting", SpecialNode::Lighting, IM_COL32(250, 210, 80, 255));
    specialNode(ctx, "      Terrain", SpecialNode::Terrain, IM_COL32(110, 180, 90, 255));
    specialNode(ctx, "      Physics", SpecialNode::Physics, IM_COL32(230, 120, 70, 255));
    specialNode(ctx, "      Player", SpecialNode::Player, IM_COL32(80, 140, 230, 255));

    ImGui::PopStyleVar();

    // Klikniecie w puste miejsce panelu czysci zaznaczenie.
    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered())
        ctx.clearSelection();

    ImGui::End();
}

} // namespace kaput::editor
