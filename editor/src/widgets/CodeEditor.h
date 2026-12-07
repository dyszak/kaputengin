#pragma once

// Edytor kodu (Lua i GLSL) dla Kaput Studio (Dear ImGui): kolorowanie skladni, podpowiedzi API (autouzupelnianie),
// podpowiedz sygnatury w nawiasach, dymki po najechaniu, Ctrl+klik / F1 -> dokumentacja, automatyczne
// wciecia i "end", pary nawiasow, cofanie, znaczniki bledow. Analiza kodu: kaput/scripting/ApiDocs.h.

#include <kaput/scripting/ApiDocs.h>
#include <kaput/scripting/LuaLexer.h>

#include <imgui.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct ImGuiWindow;

namespace kaput::editor {

// Sygnatura funkcji z wyroznionym argumentem (podpowiedz w edytorze i panel dokumentacji).
void drawSignature(std::string_view signature, int highlightArg = -1);
// Kod Lua (albo GLSL) z kolorowaniem (tylko do odczytu) - przyklady w dokumentacji.
void drawHighlightedCode(std::string_view code, bool glsl = false);

class CodeEditor {
public:
    // Jezyk dokumentu: skrypty Lua albo shadery materialow (GLSL) - kolorowanie, podpowiedzi, dokumentacja.
    enum class Language { Lua, Glsl };

    struct Marker {
        int line = 0; // 1..n
        std::string message;
        bool syntax = true; // true = blad skladni (falka), false = blad wykonania (tlo linii)
    };

    struct Result {
        bool changed = false;     // tekst zmienil sie w tej klatce
        bool focused = false;     // edytor ma fokus klawiatury
        std::string docsRequest;  // Ctrl+klik / F1: id wpisu API (apiId) albo "" (brak prosby)
        bool docsRequested = false;
    };

    CodeEditor();

    void setText(std::string_view text);
    [[nodiscard]] const std::string& text() const; // caly tekst ('\n' miedzy liniami)
    void setReadOnly(bool readOnly) { m_readOnly = readOnly; }
    void setLanguage(Language language);
    [[nodiscard]] Language language() const { return m_language; }
    void setMarkers(std::vector<Marker> markers) { m_markers = std::move(markers); }
    void focus() { m_focusRequest = true; }
    void gotoLine(int line); // 1..n

    [[nodiscard]] int cursorLine() const { return m_cursor.line + 1; }
    [[nodiscard]] int cursorColumn() const;
    [[nodiscard]] int lineCount() const { return static_cast<int>(m_lines.size()); }

    // Rysuje edytor w biezacym oknie (rozmiar jak w BeginChild; 0 = cala dostepna przestrzen).
    Result draw(const char* id, ImVec2 size);

private:
    struct Pos {
        int line = 0;
        int col = 0; // bajty UTF-8
        friend bool operator==(const Pos&, const Pos&) = default;
    };
    struct Snapshot {
        std::vector<std::string> lines;
        Pos cursor, anchor;
    };

    // --- tekst ---
    [[nodiscard]] bool hasSelection() const { return !(m_cursor == m_anchor); }
    [[nodiscard]] std::pair<Pos, Pos> selection() const; // uporzadkowana
    [[nodiscard]] std::string selectedText() const;
    [[nodiscard]] std::size_t offsetOf(Pos p) const;
    [[nodiscard]] Pos posOf(std::size_t offset) const;
    [[nodiscard]] char charAt(Pos p) const;     // znak pod kursorem ('\0' na koncu linii)
    [[nodiscard]] char charBefore(Pos p) const;
    [[nodiscard]] Pos clamp(Pos p) const;
    [[nodiscard]] int visualCol(int line, int col) const; // znaki UTF-8 do kolumny
    [[nodiscard]] int byteCol(int line, int visual) const;

    void pushUndo(bool typing = false);
    void undo();
    void redo();
    void touched(); // tekst zmieniony

    void deleteSelection();
    void insertText(std::string_view text); // zastepuje zaznaczenie
    void erase(Pos from, Pos to);
    void typeChar(unsigned codepoint);
    void newline();
    void backspace();
    void deleteForward();
    void indentLines(bool outdent);
    void toggleComment();
    void duplicateLine();

    void moveCursor(Pos p, bool select);
    Pos wordLeft(Pos p) const;
    Pos wordRight(Pos p) const;
    void selectWord(Pos p);

    // --- podpowiedzi ---
    [[nodiscard]] std::optional<scripting::ApiSpan> resolve(std::size_t offset) const;
    [[nodiscard]] const char* commentPrefix() const { return m_language == Language::Glsl ? "//" : "--"; }
    void updateCompletion(bool explicitRequest);
    void acceptCompletion();
    void closeCompletion() { m_completionOpen = false; }

    // --- rysowanie ---
    void handleKeyboard(Result& result);
    void handleMouse(Result& result, const ImVec2& origin, float textX, bool hovered);
    void retokenize();
    void drawText(ImDrawList* dl, const ImVec2& origin, float textX, int firstLine, int lastLine);
    void drawCompletion(const ImVec2& cursorScreen);
    void drawSignatureHelp(const ImVec2& cursorScreen);
    void drawHover(Result& result, const ImVec2& origin, float textX, bool hovered);
    [[nodiscard]] Pos posFromScreen(const ImVec2& mouse, const ImVec2& origin, float textX) const;

    std::vector<std::string> m_lines;
    mutable std::string m_text;
    mutable bool m_textValid = false;
    mutable std::vector<std::size_t> m_lineOffsets;

    Pos m_cursor, m_anchor;
    int m_preferredCol = -1; // kolumna wizualna dla gora/dol
    bool m_readOnly = false;
    Language m_language = Language::Lua;
    bool m_focusRequest = false;
    bool m_scrollToCursor = false;
    bool m_changedThisFrame = false;
    bool m_dragging = false;
    double m_lastTypeTime = 0.0;
    int m_lastClickLine = -1;

    std::vector<Snapshot> m_undo, m_redo;
    bool m_lastEditTyping = false;

    // kolorowanie: tokeny i stan leksera na poczatku kazdej linii
    std::vector<std::vector<scripting::Token>> m_tokens;
    bool m_tokensValid = false;

    std::vector<Marker> m_markers;

    // podpowiedzi
    bool m_completionOpen = false;
    scripting::Completion m_completion;
    int m_completionSel = 0;
    bool m_completionScroll = false;
    Pos m_completionFrom;

    // podpowiedz sygnatury (cache dla pozycji kursora)
    std::size_t m_sigOffset = static_cast<std::size_t>(-1);
    unsigned m_sigVersion = 0;
    std::optional<scripting::CallInfo> m_signature;

    // dymek / Ctrl+klik
    std::optional<scripting::ApiSpan> m_hoverSpan;
    std::size_t m_hoverOffset = static_cast<std::size_t>(-1);
    double m_hoverSince = 0.0;

    unsigned m_version = 1;
    float m_charW = 7.0f;
    float m_lineH = 16.0f;
    ImGuiWindow* m_window = nullptr;
};

} // namespace kaput::editor
