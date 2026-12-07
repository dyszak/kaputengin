#include "panels/Panels.h"
#include "widgets/CodeEditor.h"

#include <kaput/scripting/LuaLexer.h>

#include <imgui.h>

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_map>

namespace kaput::editor {
namespace {

// Stan zakladki skryptu (UI): edytor, ostatnio zsynchronizowany tekst, wyniki sprawdzania.
struct ScriptDocument {
    CodeEditor editor;
    std::string synced;          // tekst, ktory edytor i ScriptComponent maja wspolny
    bool loaded = false;
    bool editing = false;        // trwa sesja edycji (jedna migawka cofania sceny na sesje)
    bool syntaxDirty = true;
    double changedAt = 0.0;
    std::optional<scripting::SyntaxError> syntax;
    std::optional<CodeEditor::Marker> runtime; // ostatni blad wykonania z Konsoli
    std::size_t logVersion = 0;
};

std::unordered_map<std::uint64_t, ScriptDocument>& documents() {
    static std::unordered_map<std::uint64_t, ScriptDocument> docs;
    return docs;
}

// Bledy wykonania tego skryptu z Konsoli: "[Lua] Rodzic.Skrypt:12: komunikat".
void scanRuntimeErrors(EditorContext& ctx, ScriptDocument& doc, const std::string& chunk) {
    const std::size_t version = ctx.logs.version();
    if (version == doc.logVersion) return;
    const std::size_t fresh = version - doc.logVersion;
    doc.logVersion = version;
    const std::vector<LogEntry> entries = ctx.logs.snapshot();
    const std::size_t from = fresh >= entries.size() ? 0 : entries.size() - fresh;
    const std::string prefix = "[Lua] " + chunk + ":";
    for (std::size_t i = from; i < entries.size(); ++i) {
        const LogEntry& e = entries[i];
        if (e.level != log::Level::Error) continue;
        const std::size_t at = e.text.find(prefix);
        if (at == std::string::npos) continue;
        const char* p = e.text.c_str() + at + prefix.size();
        int line = 0;
        while (*p >= '0' && *p <= '9') line = line * 10 + (*p++ - '0');
        if (line <= 0 || *p != ':') continue;
        std::string message(p + 1);
        if (!message.empty() && message.front() == ' ') message.erase(0, 1);
        if (const std::size_t nl = message.find('\n'); nl != std::string::npos) message.resize(nl);
        doc.runtime = CodeEditor::Marker{line, "<- " + message, false};
    }
}

} // namespace

void drawScriptEditor(EditorContext& ctx, const ViewportRect& rect) {
    auto& docs = documents();
    // stan zamknietych zakladek nie jest juz potrzebny
    std::erase_if(docs, [&](const auto& kv) {
        const auto& open = ctx.documents.scripts;
        return std::find(open.begin(), open.end(), UUID(kv.first)) == open.end();
    });

    const UUID id = ctx.documents.activeScript;
    scene::Entity script = ctx.scene.findById(id);
    if (!script || !script.has<scene::ScriptComponent>()) return;
    ScriptDocument& doc = docs[id.value()];
    auto& component = script.get<scene::ScriptComponent>();

    // Tekst zmieniony poza edytorem (cofanie sceny, wczytanie) -> przeladowanie.
    if (!doc.loaded || component.source != doc.synced) {
        doc.editor.setText(component.source);
        doc.synced = component.source;
        doc.loaded = true;
        doc.syntaxDirty = true;
        doc.editor.focus();
    }
    if (ctx.documents.gotoLine > 0) {
        doc.editor.gotoLine(ctx.documents.gotoLine);
        ctx.documents.gotoLine = 0;
    }

    ImGui::SetNextWindowPos(ImVec2(rect.x, rect.y));
    ImGui::SetNextWindowSize(ImVec2(rect.width, rect.height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                       ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::Begin("##ScriptDocument", nullptr, flags);
    ImGui::PopStyleVar(3);

    // --- pasek nad kodem ---
    ImGui::SetCursorPos(ImVec2(8.0f, 4.0f));
    const scene::Entity parent = script.parent();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("self =");
    ImGui::SameLine(0, 4);
    if (parent) {
        if (ImGui::SmallButton(parent.name().c_str())) {
            ctx.select(parent);
            ctx.showScene();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pokaż obiekt w scenie");
    } else {
        ImGui::TextDisabled("nil (skrypt sceny)");
    }
    ImGui::SameLine(0, 16);
    if (ImGui::Checkbox("Włączony", &component.enabled)) ctx.dirty = true;
    if (ImGui::IsItemActivated()) ctx.beginEdit();
    ImGui::SameLine(0, 16);
    if (ImGui::SmallButton("Dokumentacja (F1)")) ctx.openDocs();
    if (ctx.playing) {
        ImGui::SameLine(0, 16);
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Gra trwa - kod tylko do odczytu (Stop, aby edytować)");
    }

    // --- sprawdzanie skladni (po chwili bez pisania) i bledy wykonania ---
    if (doc.syntaxDirty && ImGui::GetTime() - doc.changedAt > 0.3) {
        doc.syntax = scripting::checkSyntax(doc.editor.text());
        doc.syntaxDirty = false;
    }
    scanRuntimeErrors(ctx, doc, EditorContext::scriptChunkName(script));
    std::vector<CodeEditor::Marker> markers;
    if (doc.syntax) markers.push_back({doc.syntax->line, "<- " + doc.syntax->message, true});
    if (doc.runtime) markers.push_back(*doc.runtime);
    doc.editor.setMarkers(std::move(markers));
    doc.editor.setReadOnly(ctx.playing);

    // --- kod ---
    const float statusH = ImGui::GetFrameHeight();
    ImGui::SetCursorPos(ImVec2(0.0f, ImGui::GetFrameHeight() + 8.0f));
    const CodeEditor::Result result = doc.editor.draw(("##code" + std::to_string(id.value())).c_str(), ImVec2(0.0f, -statusH));
    if (result.changed) {
        if (!doc.editing) {
            ctx.beginEdit(); // migawka sceny sprzed zmiany kodu (cofanie w edytorze sceny)
            doc.editing = true;
        }
        component.source = doc.editor.text();
        doc.synced = component.source;
        ctx.dirty = true;
        doc.syntaxDirty = true;
        doc.changedAt = ImGui::GetTime();
        doc.runtime.reset();
    }
    if (!result.focused) doc.editing = false;
    if (result.docsRequested) ctx.openDocs(result.docsRequest);

    // --- pasek stanu ---
    ImGui::SetCursorPos(ImVec2(8.0f, ImGui::GetWindowHeight() - statusH + 2.0f));
    if (doc.syntax) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 110, 100, 255));
        const std::string label = "Błąd składni, linia " + std::to_string(doc.syntax->line) + ": " + doc.syntax->message;
        if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImGui::CalcTextSize(label.c_str())))
            doc.editor.gotoLine(doc.syntax->line);
        ImGui::PopStyleColor();
    } else if (doc.runtime) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 150, 90, 255));
        const std::string label = "Błąd wykonania, linia " + std::to_string(doc.runtime->line);
        if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImGui::CalcTextSize(label.c_str())))
            doc.editor.gotoLine(doc.runtime->line);
        ImGui::PopStyleColor();
    } else {
        ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f), "Składnia OK");
    }
    ImGui::SameLine(0, 24);
    ImGui::TextDisabled("Ln %d, Kol %d  |  %d linii  |  Lua 5.4", doc.editor.cursorLine(), doc.editor.cursorColumn(),
                       doc.editor.lineCount());
    ImGui::SameLine(0, 24);
    ImGui::TextDisabled("Ctrl+Spacja podpowiedzi  ·  Ctrl+klik / F1 dokumentacja  ·  Ctrl+/ komentarz  ·  Ctrl+D duplikuj");
    ImGui::End();
}

} // namespace kaput::editor
