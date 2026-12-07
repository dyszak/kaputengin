#include "panels/Panels.h"

#include <kaput/shader/SurfaceShader.h>

#include <cstring>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <string>
#include <type_traits>
#include <variant>

namespace kaput::editor {
namespace {

using scene::Entity;

// Zapis do cofania w chwili rozpoczecia edycji pola (klikniecie/przeciaganie),
// a nie w kazdej klatce przeciagania.
void trackEdit(EditorContext& ctx) {
    if (ImGui::IsItemActivated()) ctx.beginEdit();
}

// Tabela "nazwa | wartosc" jak w oknie Properties w Roblox Studio.
bool beginTable(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable)) return false;
    ImGui::TableSetupColumn("Nazwa", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.5f);
    ImGui::TableSetupColumn("Wartość", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

void row(const char* label) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

bool dragDouble3(EditorContext& ctx, const char* id, glm::dvec3& v, float speed, double min = 0.0,
                 double max = 0.0) {
    const bool changed = ImGui::DragScalarN(id, ImGuiDataType_Double, &v.x, 3, speed, max > min ? &min : nullptr,
                                            max > min ? &max : nullptr, "%.3f");
    trackEdit(ctx);
    return changed;
}

// Parametry z kodu materialu (linie `uniform`) - parsowanie tylko po zmianie kodu.
const shader::SurfaceInfo& parsedMaterial(const std::string& source) {
    static std::string cachedSource;
    static shader::SurfaceInfo cachedInfo;
    static bool valid = false;
    if (!valid || source != cachedSource) {
        cachedInfo = shader::parseSurfaceShader(source);
        cachedSource = source;
        valid = true;
    }
    return cachedInfo;
}

int materialUsers(EditorContext& ctx, UUID material) {
    int count = 0;
    for (const auto [handle, part] : ctx.scene.registry().view<scene::PartComponent>().each())
        if (part.material == material) ++count;
    return count;
}

// Material: kod, tryb mieszania i wartosci parametrow (jak w Lua mat:setParam).
void materialProperties(EditorContext& ctx, Entity e) {
    auto& material = e.get<scene::MaterialComponent>();
    if (ImGui::CollapsingHeader("Materiał", ImGuiTreeNodeFlags_DefaultOpen) && beginTable("##material")) {
        row("Shader");
        if (ImGui::Button("Edytuj kod (GLSL)", ImVec2(-FLT_MIN, 0))) ctx.openScript(e);
        row("Przezroczysty");
        if (ImGui::Checkbox("##transparent", &material.transparent)) ctx.dirty = true;
        trackEdit(ctx);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mieszanie z tłem wg s.alpha");
        row("Dwustronny");
        if (ImGui::Checkbox("##doublesided", &material.doubleSided)) ctx.dirty = true;
        trackEdit(ctx);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rysuj także tylne ściany");
        row("Używany przez");
        ImGui::TextDisabled("%d Part(ów)", materialUsers(ctx, e.id()));
        ImGui::EndTable();
    }

    const shader::SurfaceInfo& info = parsedMaterial(material.source);
    if (ImGui::CollapsingHeader("Parametry", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (info.params.empty())
            ImGui::TextDisabled("Brak parametrów. Dodaj w kodzie np.:\nuniform float Speed = 1.0; // opis");
        if (!info.params.empty() && beginTable("##params")) {
            for (const shader::ParamInfo& p : info.params) {
                row(p.name.c_str());
                ImGui::PushID(p.name.c_str());
                const auto stored = material.params.find(p.name);
                glm::vec4 value = stored != material.params.end() ? stored->second : p.defaultValue;
                bool changed = false;
                switch (p.type) {
                case shader::ParamType::Float: changed = ImGui::DragFloat("##v", &value.x, 0.01f); break;
                case shader::ParamType::Int: {
                    int i = static_cast<int>(value.x);
                    changed = ImGui::DragInt("##v", &i, 0.1f);
                    value.x = static_cast<float>(i);
                    break;
                }
                case shader::ParamType::Bool: {
                    bool b = value.x != 0.0f;
                    changed = ImGui::Checkbox("##v", &b);
                    value.x = b ? 1.0f : 0.0f;
                    break;
                }
                case shader::ParamType::Vec2: changed = ImGui::DragFloat2("##v", &value.x, 0.01f); break;
                case shader::ParamType::Vec3: changed = ImGui::DragFloat3("##v", &value.x, 0.01f); break;
                case shader::ParamType::Vec4: changed = ImGui::DragFloat4("##v", &value.x, 0.01f); break;
                case shader::ParamType::Color:
                    changed = ImGui::ColorEdit3("##v", &value.x, ImGuiColorEditFlags_Float);
                    break;
                }
                trackEdit(ctx);
                if (changed) {
                    material.params[p.name] = value;
                    ctx.dirty = true;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("%s %s%s%s\nPPM: przywróć wartość z kodu", shader::paramTypeName(p.type),
                                      p.name.c_str(), p.comment.empty() ? "" : "\n", p.comment.c_str());
                if (ImGui::BeginPopupContextItem("##reset")) {
                    if (ImGui::MenuItem("Przywróć wartość z kodu", nullptr, false, stored != material.params.end())) {
                        ctx.beginEdit();
                        material.params.erase(p.name);
                        ctx.dirty = true;
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        for (const shader::CompileMessage& err : info.errors)
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Linia %d: %s", err.line, err.message.c_str());
    }
    ImGui::TextDisabled("Lua: mat:setParam(\"Nazwa\", wartość), part.material = mat");
}

// Wlasne dane obiektu (Lua: obj.attrs.nazwa) - edycja, usuwanie i dodawanie.
void attributeProperties(EditorContext& ctx, Entity e) {
    if (!ImGui::CollapsingHeader("Atrybuty")) return;
    if (e.has<scene::AttributesComponent>() && beginTable("##attrs")) {
        auto& values = e.get<scene::AttributesComponent>().values;
        std::string toRemove;
        for (auto& [name, value] : values) {
            ImGui::PushID(name.c_str());
            row(name.c_str());
            const float removeWidth = ImGui::GetFrameHeight();
            ImGui::SetNextItemWidth(-removeWidth - ImGui::GetStyle().ItemSpacing.x);
            std::visit(
                [&](auto& v) {
                    using T = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<T, double>) ImGui::DragScalar("##v", ImGuiDataType_Double, &v, 0.1f);
                    else if constexpr (std::is_same_v<T, bool>) ImGui::Checkbox("##v", &v);
                    else if constexpr (std::is_same_v<T, std::string>) {
                        char buf[256];
                        std::strncpy(buf, v.c_str(), sizeof(buf) - 1);
                        buf[sizeof(buf) - 1] = '\0';
                        if (ImGui::InputText("##v", buf, sizeof(buf))) v = buf;
                    } else if constexpr (std::is_same_v<T, glm::dvec3>)
                        ImGui::DragScalarN("##v", ImGuiDataType_Double, &v.x, 3, 0.1f);
                    else ImGui::ColorEdit3("##v", &v.rgb.x);
                },
                value);
            trackEdit(ctx);
            ImGui::SameLine();
            if (ImGui::Button("x", ImVec2(removeWidth, 0))) toRemove = name;
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (!toRemove.empty()) {
            ctx.beginEdit();
            e.get<scene::AttributesComponent>().values.erase(toRemove);
        }
    }

    // Nowy atrybut: nazwa + typ.
    static char newName[64] = "";
    static int newType = 0;
    const char* types[] = {"liczba", "tak/nie", "tekst", "vec3", "kolor"};
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    ImGui::InputTextWithHint("##newattr", "nazwa", newName, sizeof(newName));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    ImGui::Combo("##newtype", &newType, types, 5);
    ImGui::SameLine();
    if (ImGui::Button("Dodaj") && newName[0] != '\0') {
        ctx.beginEdit();
        scene::AttributeValue value = 0.0;
        switch (newType) {
        case 1: value = false; break;
        case 2: value = std::string(); break;
        case 3: value = glm::dvec3(0.0); break;
        case 4: value = scene::AttributeColor{}; break;
        default: break;
        }
        if (!e.has<scene::AttributesComponent>()) e.add<scene::AttributesComponent>();
        e.get<scene::AttributesComponent>().values[newName] = value;
        newName[0] = '\0';
        ctx.dirty = true;
    }
    ImGui::TextDisabled("W Lua: obj.attrs.nazwa (zapisywane w scenie)");
}

void entityProperties(EditorContext& ctx, Entity e) {
    // Katy Eulera trzymamy podczas edycji, zeby nie "przeskakiwaly" przy konwersji z kwaternionu.
    static UUID eulerFor{0};
    static glm::dvec3 euler{0.0};
    auto& t = e.transform();
    if (eulerFor != e.id() || !ImGui::IsAnyItemActive()) {
        euler = glm::degrees(glm::eulerAngles(t.rotation));
        eulerFor = e.id();
    }

    if (ImGui::CollapsingHeader("Dane", ImGuiTreeNodeFlags_DefaultOpen) && beginTable("##data")) {
        row("Nazwa");
        char name[128];
        std::strncpy(name, e.name().c_str(), sizeof(name) - 1);
        name[sizeof(name) - 1] = '\0';
        if (ImGui::InputText("##name", name, sizeof(name))) e.name() = name;
        trackEdit(ctx);

        row("Klasa");
        ImGui::TextDisabled("%s", scene::className(e.objectClass()));
        row("Rodzic");
        const Entity parent = e.parent();
        ImGui::TextDisabled("%s", parent ? parent.name().c_str() : "Workspace");
        row("UUID");
        ImGui::TextDisabled("%016llx", static_cast<unsigned long long>(e.id().value()));
        ImGui::EndTable();
    }

    if (e.has<scene::ScriptComponent>()) {
        // Skrypt nie ma ksztaltu ani polozenia - tylko kod i przelacznik.
        auto& script = e.get<scene::ScriptComponent>();
        if (ImGui::CollapsingHeader("Skrypt", ImGuiTreeNodeFlags_DefaultOpen) && beginTable("##script")) {
            row("Włączony");
            if (ImGui::Checkbox("##enabled", &script.enabled)) ctx.dirty = true;
            trackEdit(ctx);
            row("Kod");
            if (ImGui::Button("Edytuj kod", ImVec2(-FLT_MIN, 0))) ctx.openScript(e);
            ImGui::EndTable();
        }
        ImGui::TextDisabled("Skrypty działają po naciśnięciu Graj (F5).");
        return;
    }

    if (e.has<scene::MaterialComponent>()) {
        // Material to zasob (jak skrypt): bez polozenia, uzywany przez Party.
        materialProperties(ctx, e);
        return;
    }

    if (ImGui::CollapsingHeader("Transformacja", ImGuiTreeNodeFlags_DefaultOpen) && beginTable("##transform")) {
        row("Pozycja");
        dragDouble3(ctx, "##pos", t.position, 0.1f);
        row("Obrót (°)");
        if (dragDouble3(ctx, "##rot", euler, 0.5f)) t.rotation = glm::dquat(glm::radians(euler));
        row(e.has<scene::PartComponent>() ? "Rozmiar" : "Skala");
        dragDouble3(ctx, "##scale", t.scale, 0.05f, 0.001, 1.0e6);
        ImGui::EndTable();
    }

    if (e.has<scene::PartComponent>() && ImGui::CollapsingHeader("Wygląd", ImGuiTreeNodeFlags_DefaultOpen) &&
        beginTable("##part")) {
        auto& part = e.get<scene::PartComponent>();

        row("Kształt");
        const std::string current(geometry::primitiveName(part.shape));
        if (ImGui::BeginCombo("##shape", current.c_str())) {
            for (int i = 0; i < static_cast<int>(geometry::PrimitiveShape::Count); ++i) {
                const auto shape = static_cast<geometry::PrimitiveShape>(i);
                const std::string name(geometry::primitiveName(shape));
                if (ImGui::Selectable(name.c_str(), shape == part.shape) && shape != part.shape) {
                    ctx.beginEdit();
                    e.get<scene::PartComponent>().shape = shape; // referencja part nadal wazna (brak emplace)
                }
            }
            ImGui::EndCombo();
        }

        row("Kolor");
        ImGui::ColorEdit3("##color", &part.color.x, ImGuiColorEditFlags_Float);
        trackEdit(ctx);

        row("Materiał");
        const Entity current_material = ctx.scene.findById(part.material);
        const std::string materialName = current_material ? current_material.name() : "(brak)";
        UUID chosen = part.material;
        bool create = false;
        ImGui::SetNextItemWidth(current_material ? -ImGui::GetFrameHeight() * 2.2f : -FLT_MIN);
        if (ImGui::BeginCombo("##material", materialName.c_str())) {
            if (ImGui::Selectable("(brak) - zwykłe oświetlenie", !current_material)) chosen = UUID(0);
            for (const auto handle : ctx.scene.registry().view<scene::MaterialComponent>()) {
                const Entity m(handle, &ctx.scene);
                ImGui::PushID(static_cast<int>(m.id().value()));
                if (ImGui::Selectable(m.name().c_str(), m.id() == part.material)) chosen = m.id();
                ImGui::PopID();
            }
            ImGui::Separator();
            if (ImGui::Selectable("+ Nowy materiał...")) create = true;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("Własny shader GLSL (kolor Partu trafia do s.albedo)");
        if (current_material) {
            ImGui::SameLine(0, 4);
            if (ImGui::Button("Kod", ImVec2(-FLT_MIN, 0))) ctx.openScript(current_material);
        }
        if (chosen != part.material) {
            ctx.beginEdit();
            part.material = chosen;
            ctx.dirty = true;
        }
        ImGui::EndTable();
        if (create) ctx.insertMaterial(e); // po EndTable: tworzenie encji moze przeniesc pule komponentow
    }

    if (e.has<scene::PartComponent>() && ImGui::CollapsingHeader("Fizyka", ImGuiTreeNodeFlags_DefaultOpen) &&
        beginTable("##physics")) {
        auto& part = e.get<scene::PartComponent>();
        row("Anchored");
        if (ImGui::Checkbox("##anchored", &part.anchored)) ctx.dirty = true;
        trackEdit(ctx);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Zakotwiczony: stoi w miejscu. Wyłącz, żeby spadał w grze.");
        row("CanCollide");
        if (ImGui::Checkbox("##cancollide", &part.canCollide)) ctx.dirty = true;
        trackEdit(ctx);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Zderza się z innymi obiektami i graczem.");
        if (ctx.physics) {
            const glm::dvec3 v = ctx.physics->linearVelocity(e.id());
            row("Prędkość");
            ImGui::TextDisabled("%.2f m/s", glm::length(v));
        }
        ImGui::EndTable();
    }

    attributeProperties(ctx, e);
}

void lightingProperties(EditorContext& ctx) {
    auto& l = ctx.scene.settings().lighting;
    if (!beginTable("##lighting")) return;
    row("Kierunek słońca");
    ImGui::DragFloat3("##sun", &l.sunDirection.x, 0.01f, -1.0f, 1.0f, "%.2f");
    trackEdit(ctx);
    row("Kolor nieba");
    ImGui::ColorEdit3("##sky", &l.skyColor.x);
    trackEdit(ctx);
    row("Otoczenie");
    ImGui::SliderFloat("##ambient", &l.ambient, 0.0f, 1.0f, "%.2f");
    trackEdit(ctx);
    row("Gęstość mgły");
    ImGui::DragFloat("##fog", &l.fogDensity, 0.00001f, 0.0f, 0.05f, "%.5f");
    trackEdit(ctx);
    ImGui::EndTable();
}

void terrainProperties(EditorContext& ctx) {
    auto& t = ctx.scene.settings().terrain;
    if (!beginTable("##terrain")) return;
    row("Włączony");
    if (ImGui::Checkbox("##enabled", &t.enabled)) ctx.dirty = true;
    trackEdit(ctx);
    row("Ziarno (seed)");
    int seed = static_cast<int>(t.seed);
    if (ImGui::InputInt("##seed", &seed, 1, 100, ImGuiInputTextFlags_EnterReturnsTrue)) t.seed = static_cast<std::uint32_t>(seed);
    trackEdit(ctx);
    row("Zasięg (chunki)");
    ImGui::SliderInt("##view", &t.viewDistance, 2, 32);
    trackEdit(ctx);
    ImGui::EndTable();
    ImGui::TextDisabled("Teren jest generowany proceduralnie i nieskończony.");
}

void physicsProperties(EditorContext& ctx) {
    auto& p = ctx.scene.settings().physics;
    if (!beginTable("##physicsScene")) return;
    row("Grawitacja");
    if (dragDouble3(ctx, "##gravity", p.gravity, 0.05f) && ctx.physics) ctx.physics->setGravity(p.gravity);
    row("Usuwanie poniżej");
    ImGui::DragScalar("##fallen", ImGuiDataType_Double, &p.fallenPartsDestroyHeight, 1.0f, nullptr, nullptr, "%.0f m");
    trackEdit(ctx);
    ImGui::EndTable();
    ImGui::TextDisabled("Lua: scene.gravity. Szczegóły: docs/PHYSICS.md");
}

void playerProperties(EditorContext& ctx) {
    auto& p = ctx.scene.settings().player;
    if (!beginTable("##player")) return;
    bool changed = false;
    const auto field = [&](const char* label, const char* id, double& v, double min, double max, const char* fmt) {
        row(label);
        changed |= ImGui::DragScalar(id, ImGuiDataType_Double, &v, 0.05f, &min, &max, fmt);
        trackEdit(ctx);
    };
    field("Prędkość chodu", "##walk", p.walkSpeed, 0.0, 100.0, "%.1f m/s");
    field("Prędkość skoku", "##jump", p.jumpSpeed, 0.0, 100.0, "%.1f m/s");
    field("Wysokość", "##height", p.height, 0.5, 10.0, "%.2f m");
    field("Promień", "##radius", p.radius, 0.1, 3.0, "%.2f m");
    field("Max nachylenie", "##slope", p.maxSlopeDeg, 0.0, 89.0, "%.0f°");
    ImGui::EndTable();
    // W trakcie gry zmiany dzialaja od razu (jak player.walkSpeed w Lua).
    if (changed && ctx.physics) ctx.physics->setCharacterSettings(ctx.characterSettings());
    ImGui::TextDisabled("Postać pojawia się nad Partem \"SpawnLocation\".");
    ImGui::TextDisabled("Lua: player.walkSpeed, player.jumpSpeed, ...");
}

} // namespace

void drawProperties(EditorContext& ctx, bool* open) {
    if (!ImGui::Begin(kPropertiesWindow, open)) {
        ImGui::End();
        return;
    }

    if (Entity e = ctx.selection()) {
        entityProperties(ctx, e);
    } else if (ctx.selectedSpecial == SpecialNode::Lighting) {
        ImGui::SeparatorText("Lighting");
        lightingProperties(ctx);
    } else if (ctx.selectedSpecial == SpecialNode::Terrain) {
        ImGui::SeparatorText("Terrain");
        terrainProperties(ctx);
    } else if (ctx.selectedSpecial == SpecialNode::Physics) {
        ImGui::SeparatorText("Physics");
        physicsProperties(ctx);
    } else if (ctx.selectedSpecial == SpecialNode::Player) {
        ImGui::SeparatorText("Player");
        playerProperties(ctx);
    } else {
        ImGui::TextDisabled("Zaznacz obiekt w Eksploratorze lub w widoku 3D.");
    }

    ImGui::End();
}

} // namespace kaput::editor
