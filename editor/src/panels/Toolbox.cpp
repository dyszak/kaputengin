#include "panels/Panels.h"

#include <algorithm>
#include <imgui.h>
#include <string>

namespace kaput::editor {
namespace {

enum class ItemKind { Part, Folder, Script, Material };

struct ToolboxItem {
    const char* label;
    const char* description;
    ItemKind kind;
    geometry::PrimitiveShape shape;
};

constexpr ToolboxItem kItems[] = {
    {"Blok", "Prostopadłościan - podstawowy klocek do budowania", ItemKind::Part, geometry::PrimitiveShape::Block},
    {"Kula", "Kula", ItemKind::Part, geometry::PrimitiveShape::Sphere},
    {"Walec", "Walec (oś Y)", ItemKind::Part, geometry::PrimitiveShape::Cylinder},
    {"Klin", "Klin - rampy i dachy", ItemKind::Part, geometry::PrimitiveShape::Wedge},
    {"Płyta", "Cienka płaszczyzna (podłoże, podłoga)", ItemKind::Part, geometry::PrimitiveShape::Plane},
    {"Folder", "Pusty obiekt do grupowania", ItemKind::Folder, geometry::PrimitiveShape::Block},
    {"Skrypt", "Skrypt Lua - działa po naciśnięciu Graj (F5). Wstawiany do zaznaczonego obiektu.", ItemKind::Script, geometry::PrimitiveShape::Block},
    {"Materiał", "Materiał z własnym shaderem GLSL (folder Materialy). Zaznaczony Part od razu go dostaje.", ItemKind::Material, geometry::PrimitiveShape::Block},
};

} // namespace

void drawToolbox(EditorContext& ctx, bool* open) {
    if (!ImGui::Begin(kToolboxWindow, open)) {
        ImGui::End();
        return;
    }

    // Wstawianie do zaznaczonego Folderu (jak w Roblox: nowy obiekt trafia do zaznaczonego rodzica).
    scene::Entity parent = ctx.selection();
    // Skrypt trafia do zaznaczonego obiektu (rowniez Partu) - wtedy w Lua `self` to ten obiekt.
    scene::Entity scriptParent = parent;
    if (scriptParent && scriptParent.has<scene::ScriptComponent>()) scriptParent = scriptParent.parent();
    if (parent && parent.objectClass() != scene::ObjectClass::Folder) parent = parent.parent();
    ImGui::TextDisabled("Wstaw do: %s", parent ? parent.name().c_str() : "Workspace");
    ImGui::Spacing();

    // Siatka kafelkow, ktora dopasowuje sie do szerokosci panelu.
    const float tile = ImGui::GetFontSize() * 5.0f;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const int columns = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + spacing) / (tile + spacing)));
    int column = 0;
    for (const ToolboxItem& item : kItems) {
        if (column++ % columns != 0) ImGui::SameLine();
        if (ImGui::Button(item.label, ImVec2(tile, tile * 0.6f))) {
            switch (item.kind) {
            case ItemKind::Folder: ctx.insertFolder(parent); break;
            case ItemKind::Script: ctx.insertScript(scriptParent); break;
            case ItemKind::Material: ctx.insertMaterial(ctx.selection()); break;
            case ItemKind::Part: ctx.insertPart(item.shape, parent); break;
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", item.description);
    }

    ImGui::End();
}

} // namespace kaput::editor
