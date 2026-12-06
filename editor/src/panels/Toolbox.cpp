#include "panels/Panels.h"

#include <algorithm>
#include <imgui.h>
#include <string>

namespace kaput::editor {
namespace {

struct ToolboxItem {
    const char* label;
    const char* description;
    bool folder;
    geometry::PrimitiveShape shape;
};

constexpr ToolboxItem kItems[] = {
    {"Blok", "Prostopadłościan - podstawowy klocek do budowania", false, geometry::PrimitiveShape::Block},
    {"Kula", "Kula", false, geometry::PrimitiveShape::Sphere},
    {"Walec", "Walec (oś Y)", false, geometry::PrimitiveShape::Cylinder},
    {"Klin", "Klin - rampy i dachy", false, geometry::PrimitiveShape::Wedge},
    {"Płyta", "Cienka płaszczyzna (podłoże, podłoga)", false, geometry::PrimitiveShape::Plane},
    {"Folder", "Pusty obiekt do grupowania", true, geometry::PrimitiveShape::Block},
};

} // namespace

void drawToolbox(EditorContext& ctx, bool* open) {
    if (!ImGui::Begin(kToolboxWindow, open)) {
        ImGui::End();
        return;
    }

    // Wstawianie do zaznaczonego Folderu (jak w Roblox: nowy obiekt trafia do zaznaczonego rodzica).
    scene::Entity parent = ctx.selection();
    if (parent && parent.has<scene::PartComponent>()) parent = parent.parent();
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
            if (item.folder) ctx.insertFolder(parent);
            else ctx.insertPart(item.shape, parent);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", item.description);
    }

    ImGui::End();
}

} // namespace kaput::editor
