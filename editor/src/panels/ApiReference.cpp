#include "panels/Panels.h"
#include "widgets/CodeEditor.h"

#include <kaput/scripting/ApiDocs.h>
#include <kaput/ui/ImGuiLayer.h>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace kaput::editor {
namespace {

using scripting::ApiEntry;
using scripting::ApiKind;

const char* kindName(ApiKind kind) {
    switch (kind) {
    case ApiKind::Module: return "moduł";
    case ApiKind::Function: return "funkcja";
    case ApiKind::Method: return "metoda";
    case ApiKind::Field: return "pole";
    case ApiKind::Constant: return "stała";
    case ApiKind::Event: return "zdarzenie";
    case ApiKind::Keyword: return "słowo kluczowe";
    }
    return "";
}

ImVec4 kindColor(ApiKind kind) {
    switch (kind) {
    case ApiKind::Module: return ImVec4(0.31f, 0.79f, 0.69f, 1.0f);
    case ApiKind::Function:
    case ApiKind::Method: return ImVec4(0.86f, 0.86f, 0.67f, 1.0f);
    case ApiKind::Field: return ImVec4(0.61f, 0.86f, 1.0f, 1.0f);
    case ApiKind::Constant: return ImVec4(0.34f, 0.61f, 0.84f, 1.0f);
    case ApiKind::Event: return ImVec4(0.81f, 0.57f, 0.47f, 1.0f);
    case ApiKind::Keyword: return ImVec4(0.77f, 0.53f, 0.75f, 1.0f);
    }
    return ImVec4(1, 1, 1, 1);
}

bool containsNoCase(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           }) != hay.end();
}

// Akapity opisu: zwykly tekst albo kod (akapit bez kropki/dwukropka na koncu).
void drawDetails(std::string_view details, bool glsl = false) {
    std::size_t pos = 0;
    while (pos < details.size()) {
        std::size_t end = details.find("\n\n", pos);
        if (end == std::string_view::npos) end = details.size();
        const std::string_view para = details.substr(pos, end - pos);
        pos = end + 2;
        if (para.empty()) continue;
        const char last = para.back();
        const bool prose = last == '.' || last == ':' || last == '!' || last == '?';
        if (prose) {
            ImGui::TextWrapped("%.*s", static_cast<int>(para.size()), para.data());
        } else {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(30, 30, 30, 255));
            const float lines = static_cast<float>(std::count(para.begin(), para.end(), '\n') + 1);
            ImGui::PushFont(ImGuiLayer::monoFont());
            const float h = lines * ImGui::GetTextLineHeightWithSpacing() + 16.0f + ImGui::GetStyle().ScrollbarSize;
            ImGui::PopFont();
            ImGui::BeginChild(ImGui::GetID(para.data()), ImVec2(-FLT_MIN, h), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::SetCursorPos(ImVec2(8.0f, 6.0f));
            drawHighlightedCode(para, glsl);
            ImGui::EndChild();
            ImGui::PopStyleColor();
            if (ImGui::BeginPopupContextItem("##copy")) {
                if (ImGui::MenuItem("Kopiuj przykład")) ImGui::SetClipboardText(std::string(para).c_str());
                ImGui::EndPopup();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("PPM - kopiuj przykład");
        }
        ImGui::Spacing();
    }
}

struct DocsState {
    std::string current;               // apiId, "#typ" albo "" (spis tresci)
    std::vector<std::string> history;  // wstecz
    unsigned seenRequest = 0;
    char search[96] = {};
    bool scrollToCurrent = false;
};

DocsState& state() {
    static DocsState s;
    return s;
}

void navigate(DocsState& st, std::string target) {
    if (target == st.current) return;
    st.history.push_back(st.current);
    if (st.history.size() > 100) st.history.erase(st.history.begin());
    st.current = std::move(target);
    st.scrollToCurrent = true;
}

// Link do wpisu w tresci (sygnatura + krotki opis).
void memberRow(DocsState& st, const ApiEntry& e) {
    ImGui::PushID(&e);
    ImGui::PushStyleColor(ImGuiCol_Text, kindColor(e.kind));
    ImGui::PushFont(ImGuiLayer::monoFont());
    if (ImGui::Selectable(std::string(e.signature).c_str(), false)) navigate(st, scripting::apiId(e));
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::Indent(16.0f);
    ImGui::TextDisabled("%.*s", static_cast<int>(e.summary.size()), e.summary.data());
    ImGui::Unindent(16.0f);
    ImGui::PopID();
}

void drawGroupPage(DocsState& st, std::string_view typeId) {
    const scripting::ApiType* type = scripting::findApiType(typeId);
    if (!type) return;
    ImGui::PushFont(ImGuiLayer::monoFont());
    ImGui::TextColored(ImVec4(0.31f, 0.79f, 0.69f, 1.0f), "%.*s", static_cast<int>(type->title.size()), type->title.data());
    ImGui::PopFont();
    ImGui::TextWrapped("%.*s", static_cast<int>(type->summary.size()), type->summary.data());
    ImGui::Separator();
    for (const ApiKind kind : {ApiKind::Function, ApiKind::Method, ApiKind::Module, ApiKind::Field, ApiKind::Constant, ApiKind::Event}) {
        bool header = false;
        for (const ApiEntry& e : scripting::apiEntries()) {
            if (e.owner != typeId || e.kind != kind) continue;
            if (!header) {
                ImGui::Spacing();
                ImGui::TextDisabled("%s", kind == ApiKind::Function ? "FUNKCJE" : kind == ApiKind::Method ? "METODY"
                                         : kind == ApiKind::Module ? "MODUŁY" : kind == ApiKind::Field ? "POLA"
                                         : kind == ApiKind::Constant ? "STAŁE" : "ZDARZENIA");
                header = true;
            }
            memberRow(st, e);
        }
    }
}

void drawEntryPage(DocsState& st, const ApiEntry& e) {
    // okruszki: Grupa > wpis
    if (const scripting::ApiType* type = scripting::findApiType(e.owner)) {
        if (ImGui::SmallButton(std::string(type->title).c_str())) navigate(st, "#" + std::string(type->id));
        ImGui::SameLine();
        ImGui::TextDisabled(">");
        ImGui::SameLine();
    }
    ImGui::TextDisabled("%s", kindName(e.kind));

    ImGui::Spacing();
    ImGui::PushFont(ImGuiLayer::monoFont());
    ImGui::PushStyleColor(ImGuiCol_Text, kindColor(e.kind));
    const std::string id = scripting::apiId(e);
    ImGui::TextUnformatted(id.c_str());
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(30, 30, 30, 255));
    ImGui::BeginChild("##sig", ImVec2(-FLT_MIN, ImGui::GetTextLineHeightWithSpacing() + 12.0f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::SetCursorPos(ImVec2(8.0f, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(220, 220, 170, 255));
    drawSignature(e.signature);
    ImGui::PopStyleColor();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopFont();

    ImGui::Spacing();
    ImGui::TextWrapped("%.*s", static_cast<int>(e.summary.size()), e.summary.data());
    ImGui::Spacing();
    if (!e.details.empty()) {
        const bool glsl = e.owner == "glsl" || e.owner == "Surface" || e.owner == "Vertex" || e.owner == "frame";
        drawDetails(e.details, glsl);
    }

    // Typ wyniku / pola - link do jego strony
    const std::string_view resultType = !e.returns.empty() ? e.returns : e.type;
    std::string_view base = resultType;
    if (base.ends_with("[]")) base.remove_suffix(2);
    if (!base.empty() && scripting::findApiType(base) && base != e.owner) {
        ImGui::TextDisabled(!e.returns.empty() ? "Zwraca:" : "Typ:");
        ImGui::SameLine();
        const std::string label = std::string(resultType) + "##typ";
        if (ImGui::SmallButton(label.c_str())) navigate(st, "#" + std::string(base));
    }

    // Modul / typ: lista czlonkow od razu na stronie wpisu
    if (e.kind == ApiKind::Module || (e.kind == ApiKind::Function && !e.type.empty())) {
        if (scripting::findApiType(e.type)) {
            ImGui::Separator();
            drawGroupPage(st, e.type);
        }
    }
}

void drawOverview(DocsState& st) {
    ImGui::PushFont(ImGuiLayer::monoFont());
    ImGui::TextColored(ImVec4(0.31f, 0.79f, 0.69f, 1.0f), "Kaput Lua API");
    ImGui::PopFont();
    ImGui::TextWrapped("Skrypty piszemy w Lua 5.4. Skrypt działa w trybie Graj (F5) i Uruchom (F8); `self` to obiekt, "
                       "w którym leży skrypt. Wszystkie nazwy w lowerCamelCase, zdarzenia przez obj:on(\"nazwa\", fn).");
    ImGui::Spacing();
    drawDetails("self.color = color.hex(\"#ff8040\")\n\nself:on(\"touch\", function(other, contact)\n"
                "    if other and player and player:owns(other) and contact.speed > 3 then\n"
                "        log.info(\"Gracz uderzył w\", self)\n    end\nend)\n\n"
                "scene.on(\"update\", function(dt)\n    self:rotate(vec3.up, 90 * dt)\nend)");
    ImGui::TextDisabled("W edytorze kodu: Ctrl+Spacja - podpowiedzi, Ctrl+klik albo F1 na nazwie - ta dokumentacja.");
    ImGui::Separator();
    for (const scripting::ApiType& type : scripting::apiTypes()) {
        ImGui::PushID(type.id.data());
        ImGui::PushFont(ImGuiLayer::monoFont());
        if (ImGui::Selectable(std::string(type.title).c_str())) navigate(st, "#" + std::string(type.id));
        ImGui::PopFont();
        ImGui::Indent(16.0f);
        ImGui::TextDisabled("%.*s", static_cast<int>(type.summary.size()), type.summary.data());
        ImGui::Unindent(16.0f);
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Pełny opis tekstowy: docs/SCRIPTING.md, podpowiedzi dla VS Code: docs/api/kaput.lua");
}

} // namespace

void drawApiReference(EditorContext& ctx, const ViewportRect& rect) {
    DocsState& st = state();
    if (st.seenRequest != ctx.documents.docsRequest) {
        st.seenRequest = ctx.documents.docsRequest;
        navigate(st, ctx.documents.docsEntry);
    }

    ImGui::SetNextWindowPos(ImVec2(rect.x, rect.y));
    ImGui::SetNextWindowSize(ImVec2(rect.width, rect.height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
    ImGui::Begin("##ApiReference", nullptr, flags);
    ImGui::PopStyleVar(2);

    // --- lewa kolumna: wyszukiwarka i spis ---
    const float listW = std::min(300.0f, rect.width * 0.35f);
    ImGui::BeginChild("##index", ImVec2(listW, 0), ImGuiChildFlags_Borders);
    ImGui::BeginDisabled(st.history.empty());
    if (ImGui::Button("<")) {
        st.current = st.history.back();
        st.history.pop_back();
        st.scrollToCurrent = true;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Wstecz (Alt+Lewo)");
    ImGui::SameLine();
    if (ImGui::Button("Spis")) navigate(st, "");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", "Szukaj (np. raycast, kolor)", st.search, sizeof(st.search));
    if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiKey_LeftArrow) && !st.history.empty()) {
        st.current = st.history.back();
        st.history.pop_back();
    }
    ImGui::Separator();

    ImGui::BeginChild("##tree");
    const std::string_view query = st.search;
    for (const scripting::ApiType& type : scripting::apiTypes()) {
        std::vector<const ApiEntry*> members;
        for (const ApiEntry& e : scripting::apiEntries()) {
            if (e.owner != type.id) continue;
            if (!query.empty() && !containsNoCase(scripting::apiId(e), query) && !containsNoCase(e.summary, query)) continue;
            members.push_back(&e);
        }
        if (members.empty()) continue;
        const bool containsCurrent = std::any_of(members.begin(), members.end(),
                                                 [&](const ApiEntry* e) { return scripting::apiId(*e) == st.current; });
        if (!query.empty() || (containsCurrent && st.scrollToCurrent)) ImGui::SetNextItemOpen(true);
        const bool groupSelected = st.current == "#" + std::string(type.id);
        ImGuiTreeNodeFlags nodeFlags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (groupSelected) nodeFlags |= ImGuiTreeNodeFlags_Selected;
        if (type.id == "") nodeFlags |= ImGuiTreeNodeFlags_DefaultOpen;
        const bool open = ImGui::TreeNodeEx(type.id.empty() ? "##globals" : type.id.data(), nodeFlags, "%.*s",
                                            static_cast<int>(type.title.size()), type.title.data());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) navigate(st, "#" + std::string(type.id));
        if (open) {
            for (const ApiEntry* e : members) {
                const std::string id = scripting::apiId(*e);
                const bool selected = id == st.current;
                ImGui::PushStyleColor(ImGuiCol_Text, kindColor(e->kind));
                const std::string label = std::string(e->name) + (e->kind == ApiKind::Event ? " (zdarzenie)" : "") + "##" + id;
                if (ImGui::Selectable(label.c_str(), selected)) navigate(st, id);
                ImGui::PopStyleColor();
                if (selected && st.scrollToCurrent) ImGui::SetScrollHereY(0.3f);
            }
            ImGui::TreePop();
        }
    }
    ImGui::EndChild();
    ImGui::EndChild();

    // --- prawa kolumna: tresc ---
    ImGui::SameLine();
    ImGui::BeginChild("##page", ImVec2(0, 0), ImGuiChildFlags_None);
    if (st.scrollToCurrent) ImGui::SetScrollY(0.0f);
    ImGui::Indent(12.0f);
    ImGui::Spacing();
    ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - 24.0f);
    if (st.current.empty()) {
        drawOverview(st);
    } else if (st.current.front() == '#') {
        drawGroupPage(st, std::string_view(st.current).substr(1));
    } else if (const ApiEntry* e = scripting::findApi(st.current)) {
        drawEntryPage(st, *e);
    } else {
        ImGui::TextDisabled("Nie ma wpisu \"%s\".", st.current.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::Unindent(12.0f);
    ImGui::EndChild();
    st.scrollToCurrent = false;

    ImGui::End();
}

} // namespace kaput::editor
