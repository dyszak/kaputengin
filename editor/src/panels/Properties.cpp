#include "panels/Panels.h"

#include <kaput/core/Image.h>
#include <kaput/shader/SurfaceShader.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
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

// Pole wartosci parametru materialu (bez tekstur). true = zmiana.
bool paramValueWidget(const shader::ParamInfo& p, glm::vec4& value) {
    switch (p.type) {
    case shader::ParamType::Float: return ImGui::DragFloat("##v", &value.x, 0.01f);
    case shader::ParamType::Int: {
        int i = static_cast<int>(value.x);
        const bool changed = ImGui::DragInt("##v", &i, 0.1f);
        value.x = static_cast<float>(i);
        return changed;
    }
    case shader::ParamType::Bool: {
        bool b = value.x != 0.0f;
        const bool changed = ImGui::Checkbox("##v", &b);
        value.x = b ? 1.0f : 0.0f;
        return changed;
    }
    case shader::ParamType::Vec2: return ImGui::DragFloat2("##v", &value.x, 0.01f);
    case shader::ParamType::Vec3: return ImGui::DragFloat3("##v", &value.x, 0.01f);
    case shader::ParamType::Vec4: return ImGui::DragFloat4("##v", &value.x, 0.01f);
    case shader::ParamType::Color: return ImGui::ColorEdit3("##v", &value.x, ImGuiColorEditFlags_Float);
    case shader::ParamType::Texture: return false;
    }
    return false;
}

void paramTooltip(const shader::ParamInfo& p) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s %s%s%s\nPPM: przywróć wartość z kodu", shader::paramTypeName(p.type), p.name.c_str(),
                          p.comment.empty() ? "" : "\n", p.comment.c_str());
}

// Pliki obrazow w folderze projektu (sciezki wzgledne, '/') - lista odswiezana co kilka sekund.
const std::vector<std::string>& imageFiles(EditorContext& ctx) {
    static std::vector<std::string> files;
    static double scannedAt = -100.0;
    static std::filesystem::path scannedRoot;
    std::error_code ec;
    const std::filesystem::path root =
        ctx.scenePath.empty() ? std::filesystem::current_path(ec) : ctx.scenePath.parent_path();
    if (ImGui::GetTime() - scannedAt < 3.0 && root == scannedRoot) return files;
    scannedAt = ImGui::GetTime();
    scannedRoot = root;
    files.clear();
    std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec);
    for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (it->is_directory(ec)) {
            // bez katalogow budowania i ukrytych
            if (name.starts_with(".") || name == "build" || name == "out" || name == "_deps" || it.depth() > 4)
                it.disable_recursion_pending();
            continue;
        }
        if (!isImageFile(it->path())) continue;
        const std::u8string rel = std::filesystem::relative(it->path(), root, ec).generic_u8string();
        files.emplace_back(rel.begin(), rel.end());
        if (files.size() >= 300) break;
    }
    std::sort(files.begin(), files.end());
    return files;
}

// Tekstura: sciezka (wpisywana) + lista obrazow z folderu projektu. true = zmiana.
bool textureWidget(EditorContext& ctx, std::string& path) {
    bool changed = false;
    const float button = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(-button - ImGui::GetStyle().ItemSpacing.x);
    char buf[260];
    std::strncpy(buf, path.c_str(), sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    if (ImGui::InputTextWithHint("##path", "(biała)", buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
        path = buf;
        changed = true;
    }
    ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button("...", ImVec2(button, 0))) ImGui::OpenPopup("##images");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Wybierz obraz z folderu projektu (PNG, JPG, TGA, BMP)");
    if (ImGui::BeginPopup("##images")) {
        if (ImGui::Selectable("(biała)", path.empty())) {
            path.clear();
            changed = true;
        }
        const auto& files = imageFiles(ctx);
        if (files.empty()) ImGui::TextDisabled("Brak obrazów w folderze projektu");
        for (const std::string& f : files)
            if (ImGui::Selectable(f.c_str(), f == path)) {
                path = f;
                changed = true;
            }
        ImGui::EndPopup();
    }
    return changed;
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
        row("Biblioteka");
        if (ImGui::Button("Zapisz w bibliotece", ImVec2(-FLT_MIN, 0))) ctx.exportMaterial(e);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Zapisuje materiał do materials/%s.kmat (folder projektu) - pojawi się w panelu Wstaw",
                              e.name().c_str());
        ImGui::EndTable();
    }

    const shader::SurfaceInfo& info = parsedMaterial(material.source);
    if (ImGui::CollapsingHeader("Parametry", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (info.params.empty())
            ImGui::TextDisabled("Brak parametrów. Dodaj w kodzie np.:\nuniform float Speed = 1.0; // opis\nuniform sampler2D Tekstura = \"assets/textures/cegla.png\";");
        if (!info.params.empty() && beginTable("##params")) {
            for (const shader::ParamInfo& p : info.params) {
                row(p.name.c_str());
                ImGui::PushID(p.name.c_str());
                if (p.type == shader::ParamType::Texture) {
                    const auto stored = material.textures.find(p.name);
                    std::string path = stored != material.textures.end() ? stored->second : p.defaultTexture;
                    if (textureWidget(ctx, path)) {
                        ctx.beginEdit();
                        if (path == p.defaultTexture) material.textures.erase(p.name);
                        else material.textures[p.name] = path;
                        ctx.dirty = true;
                    }
                    paramTooltip(p);
                    if (ImGui::BeginPopupContextItem("##reset")) {
                        if (ImGui::MenuItem("Przywróć teksturę z kodu", nullptr, false, stored != material.textures.end())) {
                            ctx.beginEdit();
                            material.textures.erase(p.name);
                            ctx.dirty = true;
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                    continue;
                }
                const auto stored = material.params.find(p.name);
                glm::vec4 value = stored != material.params.end() ? stored->second : p.defaultValue;
                const bool changed = paramValueWidget(p, value);
                trackEdit(ctx);
                if (changed) {
                    material.params[p.name] = value;
                    ctx.dirty = true;
                }
                paramTooltip(p);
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

    if (e.has<scene::LightComponent>() && ImGui::CollapsingHeader("Światło", ImGuiTreeNodeFlags_DefaultOpen) &&
        beginTable("##light")) {
        auto& light = e.get<scene::LightComponent>();
        row("Włączone");
        if (ImGui::Checkbox("##lightEnabled", &light.enabled)) ctx.dirty = true;
        trackEdit(ctx);
        row("Rodzaj");
        int type = light.type == scene::LightType::Spot ? 1 : 0;
        const char* types[] = {"Punktowe", "Reflektor"};
        if (ImGui::Combo("##lightType", &type, types, 2)) {
            ctx.beginEdit();
            light.type = type == 1 ? scene::LightType::Spot : scene::LightType::Point;
            ctx.dirty = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Reflektor świeci stożkiem wzdłuż osi -Z obiektu (obróć go narzędziem Obróć).");
        row("Kolor");
        ImGui::ColorEdit3("##lightColor", &light.color.x);
        trackEdit(ctx);
        row("Jasność");
        ImGui::DragFloat("##brightness", &light.brightness, 0.05f, 0.0f, 1000.0f, "%.2f");
        trackEdit(ctx);
        row("Zasięg (m)");
        ImGui::DragFloat("##range", &light.range, 0.1f, 0.1f, 500.0f, "%.1f");
        trackEdit(ctx);
        if (light.type == scene::LightType::Spot) {
            row("Kąt (°)");
            ImGui::SliderFloat("##angle", &light.angle, 1.0f, 179.0f, "%.0f");
            trackEdit(ctx);
        }
        ImGui::EndTable();
        ImGui::TextDisabled("Wstaw do Partu, żeby świeciło z jego środka.");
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

    // Parametry materialu tylko dla tego Partu (Lua: part:setParam) - np. inny kolor tej samej lawy.
    if (e.has<scene::PartComponent>()) {
        auto& part = e.get<scene::PartComponent>();
        const Entity materialEntity = ctx.scene.findById(part.material);
        if (materialEntity && materialEntity.has<scene::MaterialComponent>()) {
            const auto& material = materialEntity.get<scene::MaterialComponent>();
            const shader::SurfaceInfo& info = parsedMaterial(material.source);
            const bool any = std::any_of(info.params.begin(), info.params.end(),
                                         [](const shader::ParamInfo& p) { return p.type != shader::ParamType::Texture; });
            if (any && ImGui::CollapsingHeader("Parametry materiału (ten Part)") && beginTable("##partparams")) {
                for (const shader::ParamInfo& p : info.params) {
                    if (p.type == shader::ParamType::Texture) continue;
                    const auto own = part.materialParams.find(p.name);
                    const bool overridden = own != part.materialParams.end();
                    glm::vec4 value = p.defaultValue;
                    if (const auto it = material.params.find(p.name); it != material.params.end()) value = it->second;
                    if (overridden) value = own->second;
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::AlignTextToFramePadding();
                    if (overridden) ImGui::TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "%s *", p.name.c_str());
                    else ImGui::TextDisabled("%s", p.name.c_str());
                    ImGui::TableSetColumnIndex(1);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    ImGui::PushID(p.name.c_str());
                    const bool changed = paramValueWidget(p, value);
                    trackEdit(ctx);
                    if (changed) {
                        part.materialParams[p.name] = value;
                        ctx.dirty = true;
                    }
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                        ImGui::SetTooltip("%s\nSzary = wartość z materiału, niebieski * = tylko ten Part.\nPPM: jak w materiale",
                                          p.comment.empty() ? p.name.c_str() : p.comment.c_str());
                    if (ImGui::BeginPopupContextItem("##reset")) {
                        if (ImGui::MenuItem("Jak w materiale", nullptr, false, overridden)) {
                            ctx.beginEdit();
                            part.materialParams.erase(p.name);
                            ctx.dirty = true;
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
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
        row("DrawDistance");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::DragFloat("##drawdistance", &part.drawDistance, 1.0f, 0.0f, 100000.0f,
                             part.drawDistance > 0.0f ? "%.0f m" : "bez limitu")) {
            part.drawDistance = std::max(0.0f, part.drawDistance);
            ctx.dirty = true;
        }
        trackEdit(ctx);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Odległość rysowania: dalej od kamery Part i jego cień nie są rysowane (0 = bez limitu).\n"
                              "Drobne obiekty i tak znikają, gdy są na ekranie mniejsze niż próg z Widok → Grafika.");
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
    row("Cienie");
    if (ImGui::Checkbox("##shadows", &l.shadows)) ctx.dirty = true;
    trackEdit(ctx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cienie słońca: Party, teren, trawa i drzewa.");
    row("Zasięg cieni (m)");
    ImGui::SliderFloat("##shadowDistance", &l.shadowDistance, 20.0f, 2000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    trackEdit(ctx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Dalej - więcej cieni. Wirtualna mapa cieni nie traci przy tym ostrości z bliska, kaskady tak.");
    row("Zachmurzenie");
    ImGui::SliderFloat("##cloudCover", &l.cloudCover, 0.0f, 1.0f, "%.2f");
    trackEdit(ctx);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("0 = bezchmurnie, 0.4 = pojedyncze kumulusy, 1 = pochmurno. Chmury rzucają cienie na teren.");
    row("Wiatr chmur (m/s)");
    ImGui::SliderFloat("##cloudSpeed", &l.cloudSpeed, 0.0f, 60.0f, "%.0f");
    trackEdit(ctx);
    ImGui::EndTable();

    // Efekty koncowego obrazu (scena liczona w HDR): ekspozycja, poswiata, korekcja koloru.
    auto& p = ctx.scene.settings().post;
    ImGui::SeparatorText("Ekspozycja i efekty");
    if (!beginTable("##post")) return;
    row("Auto ekspozycja");
    if (ImGui::Checkbox("##autoExposure", &p.autoExposure)) ctx.dirty = true;
    trackEdit(ctx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Obraz dopasowuje się do jasności sceny, jak oko (np. wejście do ciemnego wnętrza).");
    row("Ekspozycja (EV)");
    ImGui::SliderFloat("##exposure", &p.exposure, -4.0f, 4.0f, "%+.2f");
    trackEdit(ctx);
    row("Bloom");
    ImGui::SliderFloat("##bloom", &p.bloom, 0.0f, 3.0f, "%.2f");
    trackEdit(ctx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Poświata wokół jasnych miejsc: słońce, lampy, świecące materiały (s.emissive).");
    row("Kontrast");
    ImGui::SliderFloat("##contrast", &p.contrast, 0.5f, 1.5f, "%.2f");
    trackEdit(ctx);
    row("Nasycenie");
    ImGui::SliderFloat("##saturation", &p.saturation, 0.0f, 2.0f, "%.2f");
    trackEdit(ctx);
    row("Temperatura");
    ImGui::SliderFloat("##temperature", &p.temperature, -1.0f, 1.0f, "%+.2f");
    trackEdit(ctx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ujemna - chłodniej (niebieski), dodatnia - cieplej.");
    row("Winieta");
    ImGui::SliderFloat("##vignette", &p.vignette, 0.0f, 1.0f, "%.2f");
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
    row("Woda");
    if (ImGui::Checkbox("##water", &t.water)) ctx.dirty = true;
    trackEdit(ctx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Morze na wysokości 0: fale, załamanie światła, piana przy brzegu, odbicia.");
    row("Kolor wody");
    ImGui::ColorEdit3("##waterColor", &t.waterColor.x);
    trackEdit(ctx);
    row("Mętność wody");
    ImGui::SliderFloat("##waterOpacity", &t.waterOpacity, 0.0f, 1.0f, "%.2f");
    trackEdit(ctx);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("0 = krystalicznie czysta (widać dno głęboko), 1 = mętna. Głębia zabarwia się kolorem wody.");
    row("Stan morza");
    ImGui::SliderFloat("##waterWaves", &t.waterWaves, 0.0f, 1.0f, "%.2f");
    trackEdit(ctx);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("0 = gładka tafla, 0.3 = lekka fala, 0.6 = wzburzone morze, 1 = sztorm (wysokie fale, białe grzywy).");
    row("Trawa");
    if (ImGui::Checkbox("##grass", &t.grass)) ctx.dirty = true;
    trackEdit(ctx);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Źdźbła trawy na łąkach (nie na plaży, skałach i śniegu).\nZasięg i gęstość: Widok → Grafika.");
    row("Wysokość trawy (m)");
    ImGui::SliderFloat("##grassHeight", &t.grassHeight, 0.1f, 1.5f, "%.2f");
    trackEdit(ctx);
    row("Wiatr");
    ImGui::SliderFloat("##wind", &t.wind, 0.0f, 1.0f, "%.2f");
    trackEdit(ctx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Jak mocno wiatr kołysze trawą i koronami drzew: 0 = cisza, 1 = wichura.");
    row("Drzewa");
    if (ImGui::Checkbox("##trees", &t.trees)) ctx.dirty = true;
    trackEdit(ctx);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Proceduralne drzewa i krzewy: lasy i polany, wyżej iglaste.\n"
                          "Pnie drzew mają kolizje. Zasięg i szczegółowość: Widok → Grafika.");
    row("Gęstość lasu");
    ImGui::SliderFloat("##forestDensity", &t.forestDensity, 0.0f, 2.0f, "%.2f");
    trackEdit(ctx);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("0 = bez drzew, 1 = naturalna, 2 = gęsty las (więcej drzew także na polanach).");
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
