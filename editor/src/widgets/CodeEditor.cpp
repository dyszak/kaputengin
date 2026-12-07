#include "widgets/CodeEditor.h"

#include <kaput/ui/ImGuiLayer.h>

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace kaput::editor {
namespace {

using scripting::ApiKind;
using scripting::TokenKind;

constexpr int kTab = 4;
constexpr std::size_t kMaxUndo = 300;

// Kolory (ciemny motyw w stylu VS Code).
constexpr ImU32 kColText = IM_COL32(212, 212, 212, 255);
constexpr ImU32 kColKeyword = IM_COL32(197, 134, 192, 255);
constexpr ImU32 kColConstant = IM_COL32(86, 156, 214, 255);
constexpr ImU32 kColNumber = IM_COL32(181, 206, 168, 255);
constexpr ImU32 kColString = IM_COL32(206, 145, 120, 255);
constexpr ImU32 kColComment = IM_COL32(106, 153, 85, 255);
constexpr ImU32 kColFunction = IM_COL32(220, 220, 170, 255);
constexpr ImU32 kColApi = IM_COL32(78, 201, 176, 255);
constexpr ImU32 kColMember = IM_COL32(156, 220, 254, 255);
constexpr ImU32 kColPunct = IM_COL32(170, 170, 170, 255);
constexpr ImU32 kColLineNumber = IM_COL32(110, 118, 129, 255);
constexpr ImU32 kColLineNumberActive = IM_COL32(200, 200, 200, 255);
constexpr ImU32 kColCurrentLine = IM_COL32(255, 255, 255, 12);
constexpr ImU32 kColSelection = IM_COL32(38, 79, 120, 255);
constexpr ImU32 kColCursor = IM_COL32(230, 230, 230, 255);
constexpr ImU32 kColError = IM_COL32(240, 80, 70, 255);
constexpr ImU32 kColErrorLine = IM_COL32(240, 80, 70, 40);
constexpr ImU32 kColBracket = IM_COL32(255, 255, 255, 40);
constexpr ImU32 kColLink = IM_COL32(78, 160, 255, 255);

bool isContinuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

const std::unordered_set<std::string_view>& apiGlobals(CodeEditor::Language language = CodeEditor::Language::Lua) {
    static const std::unordered_set<std::string_view> lua = [] {
        std::unordered_set<std::string_view> set;
        for (const scripting::ApiEntry& e : scripting::apiEntries())
            if (e.owner.empty() && e.kind != ApiKind::Event) set.insert(e.name);
        return set;
    }();
    // GLSL: zmienne i typy silnika (time, Surface, frame...) - funkcje koloruje wywolanie "nazwa("
    static const std::unordered_set<std::string_view> glsl = [] {
        std::unordered_set<std::string_view> set;
        for (const scripting::ApiEntry& e : scripting::shaderApiEntries())
            if (e.owner == "glsl" && (e.kind == ApiKind::Constant || e.kind == ApiKind::Module)) set.insert(e.name);
        return set;
    }();
    return language == CodeEditor::Language::Glsl ? glsl : lua;
}

void tokenize(CodeEditor::Language language, std::string_view line, scripting::LexState& state,
              std::vector<scripting::Token>& out) {
    if (language == CodeEditor::Language::Glsl) scripting::tokenizeGlslLine(line, state, out);
    else scripting::tokenizeLine(line, state, out);
}

std::string encodeUtf8(unsigned c) {
    std::string out;
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    return out;
}

std::string expandTabs(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\t') out.append(kTab, ' ');
        else if (c != '\r') out += c;
    }
    return out;
}

int leadingSpaces(std::string_view s) {
    int n = 0;
    while (n < static_cast<int>(s.size()) && s[static_cast<std::size_t>(n)] == ' ') ++n;
    return n;
}

std::string_view trimRight(std::string_view s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

bool endsWithWord(std::string_view s, std::string_view word) {
    if (s.size() < word.size() || s.substr(s.size() - word.size()) != word) return false;
    return s.size() == word.size() || !scripting::isIdentChar(s[s.size() - word.size() - 1]);
}

bool startsWithWord(std::string_view s, std::string_view word) {
    if (s.rfind(word, 0) != 0) return false;
    return s.size() == word.size() || !scripting::isIdentChar(s[word.size()]);
}

// Linia bez komentarza i bez zawartosci stringow (do analizy wciec).
std::string codeOnly(std::string_view line, CodeEditor::Language language) {
    scripting::LexState st;
    std::vector<scripting::Token> tokens;
    tokenize(language, line, st, tokens);
    std::string out;
    for (const auto& t : tokens) {
        if (t.kind == TokenKind::Comment) break;
        if (t.kind == TokenKind::String) out += "\"\"";
        else out += line.substr(t.begin, t.length);
    }
    return out;
}

// Czy linia otwiera blok (then, do, function(...), repeat, else, {, ( ).
enum class Opener { None, Block, Repeat, Bracket };
Opener lineOpener(std::string_view code) {
    const std::string_view s = trimRight(code);
    if (s.empty()) return Opener::None;
    if (endsWithWord(s, "then") || endsWithWord(s, "do") || endsWithWord(s, "else")) return Opener::Block;
    if (endsWithWord(s, "repeat")) return Opener::Repeat;
    if (s.back() == '{' || s.back() == '(' || s.back() == '[') return Opener::Bracket;
    // function ...(...) na koncu linii
    if (s.back() == ')') {
        const std::size_t f = s.rfind("function");
        if (f != std::string_view::npos) {
            const std::size_t open = s.find('(', f);
            if (open != std::string_view::npos) {
                int depth = 0;
                for (std::size_t i = open; i < s.size(); ++i) {
                    if (s[i] == '(') ++depth;
                    else if (s[i] == ')' && --depth == 0) return i + 1 == s.size() ? Opener::Block : Opener::None;
                }
            }
        }
    }
    return Opener::None;
}

const char* kindIcon(ApiKind kind, bool fromApi) {
    if (!fromApi) return kind == ApiKind::Keyword ? "k" : "a";
    switch (kind) {
    case ApiKind::Module: return "M";
    case ApiKind::Function: return "f";
    case ApiKind::Method: return "m";
    case ApiKind::Field: return "p";
    case ApiKind::Constant: return "c";
    case ApiKind::Event: return "e";
    case ApiKind::Keyword: return "k";
    }
    return "?";
}

ImU32 kindColor(ApiKind kind, bool fromApi) {
    if (!fromApi) return kind == ApiKind::Keyword ? kColKeyword : kColPunct;
    switch (kind) {
    case ApiKind::Module: return kColApi;
    case ApiKind::Function:
    case ApiKind::Method: return kColFunction;
    case ApiKind::Field: return kColMember;
    case ApiKind::Constant: return kColConstant;
    case ApiKind::Event: return kColString;
    case ApiKind::Keyword: return kColKeyword;
    }
    return kColText;
}

} // namespace

// Wspolne dla edytora i panelu dokumentacji: sygnatura z wyroznionym argumentem.
void drawSignature(std::string_view sig, int highlightArg) {
    const std::size_t open = sig.find('(');
    if (open == std::string_view::npos || highlightArg < 0) {
        ImGui::TextUnformatted(sig.data(), sig.data() + sig.size());
        return;
    }
    // Podzial argumentow na najwyzszym poziomie nawiasow.
    std::vector<std::pair<std::size_t, std::size_t>> args;
    int depth = 0;
    std::size_t argStart = open + 1;
    for (std::size_t i = open; i < sig.size(); ++i) {
        const char c = sig[i];
        if (c == '(' || c == '{' || c == '[') ++depth;
        else if (c == ')' || c == '}' || c == ']') {
            if (--depth == 0) {
                args.emplace_back(argStart, i);
                break;
            }
        } else if (c == ',' && depth == 1) {
            args.emplace_back(argStart, i);
            argStart = i + 1;
        }
    }
    if (highlightArg >= static_cast<int>(args.size())) {
        ImGui::TextUnformatted(sig.data(), sig.data() + sig.size());
        return;
    }
    const auto [a, b] = args[static_cast<std::size_t>(highlightArg)];
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::TextUnformatted(sig.data(), sig.data() + a);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 210, 90, 255));
    ImGui::TextUnformatted(sig.data() + a, sig.data() + b);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextUnformatted(sig.data() + b, sig.data() + sig.size());
    ImGui::PopStyleVar();
}

void drawHighlightedCode(std::string_view code, bool glsl) {
    const CodeEditor::Language language = glsl ? CodeEditor::Language::Glsl : CodeEditor::Language::Lua;
    ImGui::PushFont(ImGuiLayer::monoFont());
    const float lineH = ImGui::GetTextLineHeightWithSpacing();
    const float charW = ImGui::CalcTextSize("M").x;
    scripting::LexState state;
    std::vector<scripting::Token> tokens;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& globals = apiGlobals(language);
    std::size_t pos = 0;
    int lines = 0;
    float maxW = 0.0f;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    while (pos <= code.size()) {
        std::size_t nl = code.find('\n', pos);
        if (nl == std::string_view::npos) nl = code.size();
        const std::string_view line = code.substr(pos, nl - pos);
        tokenize(language, line, state, tokens);
        float x = start.x;
        const float y = start.y + static_cast<float>(lines) * lineH;
        for (const auto& t : tokens) {
            const std::string_view w = line.substr(t.begin, t.length);
            ImU32 col = kColText;
            if (t.kind == TokenKind::Keyword) col = (w == "nil" || w == "true" || w == "false") ? kColConstant : kColKeyword;
            else if (t.kind == TokenKind::Number) col = kColNumber;
            else if (t.kind == TokenKind::String) col = kColString;
            else if (t.kind == TokenKind::Comment) col = kColComment;
            else if (t.kind == TokenKind::Operator || t.kind == TokenKind::Punct) col = kColPunct;
            else if (t.kind == TokenKind::Identifier) {
                const bool member = t.begin > 0 && (line[t.begin - 1] == '.' || line[t.begin - 1] == ':');
                const std::size_t n = t.begin + t.length;
                if (n < line.size() && (line[n] == '(' || line[n] == '{' || line[n] == '"')) col = kColFunction;
                else if (member) col = kColMember;
                else if (!glsl && (w == "self" || w == "script")) col = kColConstant;
                else if (globals.contains(w)) col = kColApi;
            }
            int chars = 0;
            for (char c : w) chars += isContinuation(c) ? 0 : 1;
            if (t.kind != TokenKind::Whitespace) dl->AddText(ImVec2(x, y), col, w.data(), w.data() + w.size());
            x += static_cast<float>(chars) * charW;
        }
        maxW = std::max(maxW, x - start.x);
        ++lines;
        pos = nl + 1;
    }
    ImGui::Dummy(ImVec2(maxW, static_cast<float>(lines) * lineH));
    ImGui::PopFont();
}

CodeEditor::CodeEditor() { m_lines.emplace_back(); }

void CodeEditor::setText(std::string_view text) {
    m_lines.clear();
    std::size_t pos = 0;
    while (true) {
        const std::size_t nl = text.find('\n', pos);
        m_lines.push_back(expandTabs(text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos)));
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    m_cursor = clamp(m_cursor);
    m_anchor = m_cursor;
    m_undo.clear();
    m_redo.clear();
    m_completionOpen = false;
    ++m_version;
    m_textValid = false;
    m_tokensValid = false;
}

const std::string& CodeEditor::text() const {
    if (!m_textValid) {
        m_text.clear();
        m_lineOffsets.clear();
        for (std::size_t i = 0; i < m_lines.size(); ++i) {
            m_lineOffsets.push_back(m_text.size());
            m_text += m_lines[i];
            if (i + 1 < m_lines.size()) m_text += '\n';
        }
        m_textValid = true;
    }
    return m_text;
}

void CodeEditor::gotoLine(int line) {
    m_cursor = clamp({line - 1, 0});
    m_cursor.col = leadingSpaces(m_lines[static_cast<std::size_t>(m_cursor.line)]);
    m_anchor = m_cursor;
    m_scrollToCursor = true;
    m_focusRequest = true;
}

int CodeEditor::cursorColumn() const { return visualCol(m_cursor.line, m_cursor.col) + 1; }

// ------------------------------------------------------------------ pozycje

std::pair<CodeEditor::Pos, CodeEditor::Pos> CodeEditor::selection() const {
    const bool before = m_anchor.line < m_cursor.line || (m_anchor.line == m_cursor.line && m_anchor.col < m_cursor.col);
    return before ? std::pair{m_anchor, m_cursor} : std::pair{m_cursor, m_anchor};
}

std::string CodeEditor::selectedText() const {
    const auto [a, b] = selection();
    return text().substr(offsetOf(a), offsetOf(b) - offsetOf(a));
}

std::size_t CodeEditor::offsetOf(Pos p) const {
    (void)text(); // odswieza m_lineOffsets
    p = clamp(p);
    return m_lineOffsets[static_cast<std::size_t>(p.line)] + static_cast<std::size_t>(p.col);
}

CodeEditor::Pos CodeEditor::posOf(std::size_t offset) const {
    (void)text();
    const auto it = std::upper_bound(m_lineOffsets.begin(), m_lineOffsets.end(), offset);
    const int line = static_cast<int>(std::distance(m_lineOffsets.begin(), it)) - 1;
    return clamp({std::max(line, 0), static_cast<int>(offset - m_lineOffsets[static_cast<std::size_t>(std::max(line, 0))])});
}

char CodeEditor::charAt(Pos p) const {
    const std::string& l = m_lines[static_cast<std::size_t>(p.line)];
    return p.col < static_cast<int>(l.size()) ? l[static_cast<std::size_t>(p.col)] : '\0';
}

char CodeEditor::charBefore(Pos p) const {
    const std::string& l = m_lines[static_cast<std::size_t>(p.line)];
    return p.col > 0 && p.col <= static_cast<int>(l.size()) ? l[static_cast<std::size_t>(p.col - 1)] : '\0';
}

CodeEditor::Pos CodeEditor::clamp(Pos p) const {
    p.line = std::clamp(p.line, 0, static_cast<int>(m_lines.size()) - 1);
    const std::string& l = m_lines[static_cast<std::size_t>(p.line)];
    p.col = std::clamp(p.col, 0, static_cast<int>(l.size()));
    while (p.col > 0 && p.col < static_cast<int>(l.size()) && isContinuation(l[static_cast<std::size_t>(p.col)])) --p.col;
    return p;
}

int CodeEditor::visualCol(int line, int col) const {
    const std::string& l = m_lines[static_cast<std::size_t>(line)];
    int v = 0;
    for (int i = 0; i < col && i < static_cast<int>(l.size()); ++i)
        if (!isContinuation(l[static_cast<std::size_t>(i)])) ++v;
    return v;
}

int CodeEditor::byteCol(int line, int visual) const {
    const std::string& l = m_lines[static_cast<std::size_t>(line)];
    int v = 0;
    int i = 0;
    while (i < static_cast<int>(l.size())) {
        if (!isContinuation(l[static_cast<std::size_t>(i)])) {
            if (v == visual) return i;
            ++v;
        }
        ++i;
    }
    return static_cast<int>(l.size());
}

// ------------------------------------------------------------------ edycja

void CodeEditor::pushUndo(bool typing) {
    const double now = ImGui::GetTime();
    if (typing && m_lastEditTyping && now - m_lastTypeTime < 1.0 && !m_undo.empty()) {
        m_lastTypeTime = now;
        return; // scalanie pisania w jeden krok cofania
    }
    m_undo.push_back({m_lines, m_cursor, m_anchor});
    if (m_undo.size() > kMaxUndo) m_undo.erase(m_undo.begin());
    m_redo.clear();
    m_lastEditTyping = typing;
    m_lastTypeTime = now;
}

void CodeEditor::undo() {
    if (m_undo.empty()) return;
    m_redo.push_back({m_lines, m_cursor, m_anchor});
    Snapshot s = std::move(m_undo.back());
    m_undo.pop_back();
    m_lines = std::move(s.lines);
    m_cursor = clamp(s.cursor);
    m_anchor = clamp(s.anchor);
    m_lastEditTyping = false;
    touched();
}

void CodeEditor::redo() {
    if (m_redo.empty()) return;
    m_undo.push_back({m_lines, m_cursor, m_anchor});
    Snapshot s = std::move(m_redo.back());
    m_redo.pop_back();
    m_lines = std::move(s.lines);
    m_cursor = clamp(s.cursor);
    m_anchor = clamp(s.anchor);
    m_lastEditTyping = false;
    touched();
}

void CodeEditor::touched() {
    ++m_version;
    m_textValid = false;
    m_tokensValid = false;
    m_changedThisFrame = true;
    m_scrollToCursor = true;
    m_preferredCol = -1;
    // edycja usuwa znaczniki bledow wykonania (moga juz nie dotyczyc tej linii)
    std::erase_if(m_markers, [](const Marker& m) { return !m.syntax; });
}

void CodeEditor::erase(Pos from, Pos to) {
    auto& lines = m_lines;
    const auto fl = static_cast<std::size_t>(from.line);
    const auto tl = static_cast<std::size_t>(to.line);
    if (fl == tl) {
        lines[fl].erase(static_cast<std::size_t>(from.col), static_cast<std::size_t>(to.col - from.col));
    } else {
        lines[fl] = lines[fl].substr(0, static_cast<std::size_t>(from.col)) + lines[tl].substr(static_cast<std::size_t>(to.col));
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(fl) + 1, lines.begin() + static_cast<std::ptrdiff_t>(tl) + 1);
    }
    m_cursor = m_anchor = from;
}

void CodeEditor::deleteSelection() {
    if (!hasSelection()) return;
    const auto [a, b] = selection();
    erase(a, b);
}

void CodeEditor::insertText(std::string_view raw) {
    deleteSelection();
    const std::string s = expandTabs(raw);
    auto& line = m_lines[static_cast<std::size_t>(m_cursor.line)];
    const std::string tail = line.substr(static_cast<std::size_t>(m_cursor.col));
    line.erase(static_cast<std::size_t>(m_cursor.col));
    std::size_t pos = 0;
    int lineIdx = m_cursor.line;
    while (true) {
        const std::size_t nl = s.find('\n', pos);
        const std::string_view part = std::string_view(s).substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        m_lines[static_cast<std::size_t>(lineIdx)] += part;
        if (nl == std::string::npos) break;
        m_lines.insert(m_lines.begin() + lineIdx + 1, std::string());
        ++lineIdx;
        pos = nl + 1;
    }
    m_cursor = {lineIdx, static_cast<int>(m_lines[static_cast<std::size_t>(lineIdx)].size())};
    m_lines[static_cast<std::size_t>(lineIdx)] += tail;
    m_anchor = m_cursor;
}

void CodeEditor::typeChar(unsigned codepoint) {
    if (m_readOnly) return;
    const char c = codepoint < 0x80 ? static_cast<char>(codepoint) : '\0';
    const char next = charAt(m_cursor);

    // Pominiecie zamykajacego znaku, ktory juz stoi za kursorem.
    if (!hasSelection() && (c == ')' || c == ']' || c == '}' || c == '"' || c == '\'') && next == c) {
        m_cursor.col += 1;
        m_anchor = m_cursor;
        m_scrollToCursor = true;
        return;
    }
    pushUndo(c != '\0' && scripting::isIdentChar(c));

    // Zaznaczenie + nawias/cudzyslow = objecie zaznaczenia.
    const char close = c == '(' ? ')' : c == '[' ? ']' : c == '{' ? '}' : (c == '"' || c == '\'') ? c : '\0';
    if (close && hasSelection() && m_cursor.line == m_anchor.line) {
        const std::string inner = selectedText();
        insertText(std::string(1, c) + inner + close);
        touched();
        return;
    }
    const bool nextFree = next == '\0' || next == ' ' || next == ')' || next == ']' || next == '}' || next == ',';
    const char prev = charBefore(m_cursor);
    const bool quoteOk = (c != '"' && c != '\'') || !scripting::isIdentChar(prev);
    if (close && nextFree && quoteOk) {
        insertText(std::string(1, c) + close);
        m_cursor.col -= 1;
        m_anchor = m_cursor;
    } else {
        insertText(encodeUtf8(codepoint));
    }
    touched();

    // Podpowiedzi: po literze, kropce, dwukropku albo cudzyslowie (nazwy zdarzen/klawiszy).
    if (scripting::isIdentChar(c) || c == '.' || c == ':' || c == '"' || c == '\'') {
        if (c == '.' && charBefore({m_cursor.line, m_cursor.col - 1}) == '.') closeCompletion(); // ".."
        else updateCompletion(false);
    } else {
        closeCompletion();
    }
    // GLSL: "}" na poczatku linii cofa wciecie o poziom.
    if (m_language == Language::Glsl && c == '}') {
        std::string& line = m_lines[static_cast<std::size_t>(m_cursor.line)];
        const int indent = leadingSpaces(line);
        if (std::string_view(line).substr(static_cast<std::size_t>(indent)).rfind('}', 0) == 0 &&
            m_cursor.col == indent + 1 && indent >= kTab) {
            line.erase(0, static_cast<std::size_t>(kTab));
            m_cursor.col -= kTab;
            m_anchor = m_cursor;
            m_textValid = false;
            m_tokensValid = false;
        }
    }
    // "end" po wpisaniu: wyrownanie do bloku (np. "    end" -> poziom "if").
    if (m_language == Language::Lua && scripting::isIdentChar(c)) {
        std::string& line = m_lines[static_cast<std::size_t>(m_cursor.line)];
        const std::string_view trimmed = std::string_view(line).substr(static_cast<std::size_t>(leadingSpaces(line)));
        if ((trimmed == "end" || trimmed == "else" || trimmed == "elseif" || trimmed == "until") &&
            m_cursor.col == static_cast<int>(line.size()) && m_cursor.line > 0) {
            // szukamy linii otwierajacej blok o mniejszym wcieciu
            const int indent = leadingSpaces(line);
            for (int l = m_cursor.line - 1; l >= 0; --l) {
                const std::string& prevLine = m_lines[static_cast<std::size_t>(l)];
                if (trimRight(prevLine).empty()) continue;
                const int pi = leadingSpaces(prevLine);
                if (pi < indent) {
                    const Opener o = lineOpener(codeOnly(prevLine, m_language));
                    if (o == Opener::Block || o == Opener::Repeat) {
                        line.erase(0, static_cast<std::size_t>(indent - pi));
                        m_cursor.col -= indent - pi;
                        m_anchor = m_cursor;
                        m_textValid = false;
                        m_tokensValid = false;
                    }
                    break;
                }
                if (pi == indent) break;
            }
        }
    }
}

void CodeEditor::newline() {
    if (m_readOnly) return;
    pushUndo();
    deleteSelection();
    const std::string& line = m_lines[static_cast<std::size_t>(m_cursor.line)];
    const std::string before = codeOnly(std::string_view(line).substr(0, static_cast<std::size_t>(m_cursor.col)), m_language);
    const std::string after(trimRight(std::string_view(line).substr(static_cast<std::size_t>(m_cursor.col))));
    const int indent = std::min(leadingSpaces(line), m_cursor.col);
    const Opener opener = lineOpener(before);
    const std::string base(static_cast<std::size_t>(indent), ' ');
    const std::string inner(static_cast<std::size_t>(indent + (opener != Opener::None ? kTab : 0)), ' ');

    // Wcisniety Enter miedzy nawiasami: "{|}" -> blok w trzech liniach.
    const char next = charAt(m_cursor);
    const char prev = charBefore(m_cursor);
    if (opener == Opener::Bracket && ((prev == '{' && next == '}') || (prev == '(' && next == ')') || (prev == '[' && next == ']'))) {
        insertText("\n" + inner + "\n" + base);
        m_cursor = {m_cursor.line - 1, static_cast<int>(inner.size())};
        m_anchor = m_cursor;
        touched();
        return;
    }

    // Automatyczne "end" / "until" dla nowego bloku na koncu linii.
    std::string closing;
    if (m_language == Language::Lua && (opener == Opener::Block || opener == Opener::Repeat) &&
        std::string_view(after).find_first_not_of(" )") == std::string_view::npos) {
        const std::string_view t = trimRight(before);
        const bool elseBranch = endsWithWord(t, "else") || (endsWithWord(t, "then") && t.find("elseif") != std::string_view::npos &&
                                                             startsWithWord(std::string_view(t).substr(static_cast<std::size_t>(leadingSpaces(t))), "elseif"));
        bool needed = !elseBranch;
        if (needed) {
            // Blok jest juz zamkniety, jesli nastepna niepusta linia ma wieksze wciecie albo to "end" na tym poziomie.
            for (int l = m_cursor.line + 1; l < static_cast<int>(m_lines.size()); ++l) {
                const std::string& nl = m_lines[static_cast<std::size_t>(l)];
                if (trimRight(nl).empty()) continue;
                const int ni = leadingSpaces(nl);
                const std::string_view nt = std::string_view(nl).substr(static_cast<std::size_t>(ni));
                if (ni > indent) needed = false;
                if (ni == indent && (startsWithWord(nt, "end") || startsWithWord(nt, "until") || startsWithWord(nt, "else") ||
                                     startsWithWord(nt, "elseif")))
                    needed = false;
                break;
            }
        }
        if (needed) {
            closing = opener == Opener::Repeat ? "until " : "end";
            // niedomkniete "(" w linii, np. scene.on("update", function(dt)  ->  end)
            int open = 0;
            for (char ch : before) {
                if (ch == '(') ++open;
                else if (ch == ')') open = std::max(0, open - 1);
            }
            const int closedAfter = static_cast<int>(std::count(after.begin(), after.end(), ')'));
            const int missing = std::max(0, open - closedAfter);
            closing += std::string(static_cast<std::size_t>(missing), ')');
        }
    }

    // Tekst za kursorem przenosimy bez spacji z przodu.
    Pos endOfLine = {m_cursor.line, static_cast<int>(line.size())};
    std::string rest(std::string_view(line).substr(static_cast<std::size_t>(m_cursor.col)));
    rest.erase(0, std::min(rest.find_first_not_of(' '), rest.size()));
    erase(m_cursor, endOfLine);
    if (!closing.empty()) {
        insertText("\n" + inner + "\n" + base + closing + rest);
        m_cursor = {m_cursor.line - 1, static_cast<int>(inner.size())};
        m_anchor = m_cursor;
    } else {
        insertText("\n" + inner + rest);
        m_cursor.col = static_cast<int>(inner.size());
        m_anchor = m_cursor;
    }
    closeCompletion();
    touched();
}

void CodeEditor::backspace() {
    if (m_readOnly) return;
    if (hasSelection()) {
        pushUndo();
        deleteSelection();
        touched();
        return;
    }
    if (m_cursor.col == 0 && m_cursor.line == 0) return;
    pushUndo();
    if (m_cursor.col == 0) {
        const Pos prevEnd{m_cursor.line - 1, static_cast<int>(m_lines[static_cast<std::size_t>(m_cursor.line - 1)].size())};
        erase(prevEnd, m_cursor);
    } else {
        const std::string& line = m_lines[static_cast<std::size_t>(m_cursor.line)];
        Pos from = m_cursor;
        if (leadingSpaces(line) >= m_cursor.col) {
            // w wcieciu: cofniecie do poprzedniego poziomu
            from.col = ((m_cursor.col - 1) / kTab) * kTab;
        } else {
            --from.col;
            while (from.col > 0 && isContinuation(line[static_cast<std::size_t>(from.col)])) --from.col;
        }
        const char prev = charBefore(m_cursor);
        const char next = charAt(m_cursor);
        Pos to = m_cursor;
        if ((prev == '(' && next == ')') || (prev == '[' && next == ']') || (prev == '{' && next == '}') ||
            ((prev == '"' || prev == '\'') && next == prev))
            to.col += 1; // pusta para nawiasow
        erase(from, to);
    }
    touched();
    if (m_completionOpen) updateCompletion(false);
}

void CodeEditor::deleteForward() {
    if (m_readOnly) return;
    pushUndo();
    if (hasSelection()) {
        deleteSelection();
    } else {
        const std::string& line = m_lines[static_cast<std::size_t>(m_cursor.line)];
        if (m_cursor.col < static_cast<int>(line.size())) {
            Pos to = m_cursor;
            ++to.col;
            while (to.col < static_cast<int>(line.size()) && isContinuation(line[static_cast<std::size_t>(to.col)])) ++to.col;
            erase(m_cursor, to);
        } else if (m_cursor.line + 1 < static_cast<int>(m_lines.size())) {
            erase(m_cursor, {m_cursor.line + 1, 0});
        }
    }
    touched();
}

void CodeEditor::indentLines(bool outdent) {
    if (m_readOnly) return;
    pushUndo();
    const auto [a, b] = selection();
    const int last = (b.col == 0 && b.line > a.line) ? b.line - 1 : b.line;
    for (int l = a.line; l <= last; ++l) {
        std::string& line = m_lines[static_cast<std::size_t>(l)];
        int delta;
        if (outdent) {
            delta = -std::min(leadingSpaces(line), kTab);
            line.erase(0, static_cast<std::size_t>(-delta));
        } else {
            delta = kTab;
            if (!line.empty()) line.insert(0, static_cast<std::size_t>(kTab), ' ');
            else delta = 0;
        }
        if (m_cursor.line == l) m_cursor.col = std::max(0, m_cursor.col + delta);
        if (m_anchor.line == l) m_anchor.col = std::max(0, m_anchor.col + delta);
    }
    touched();
}

void CodeEditor::toggleComment() {
    if (m_readOnly) return;
    pushUndo();
    const auto [a, b] = selection();
    const int last = (b.col == 0 && b.line > a.line) ? b.line - 1 : b.line;
    bool allCommented = true;
    int minIndent = 1 << 30;
    for (int l = a.line; l <= last; ++l) {
        const std::string& line = m_lines[static_cast<std::size_t>(l)];
        if (trimRight(line).empty()) continue;
        minIndent = std::min(minIndent, leadingSpaces(line));
        if (line.compare(static_cast<std::size_t>(leadingSpaces(line)), 2, commentPrefix()) != 0) allCommented = false;
    }
    if (minIndent == 1 << 30) minIndent = 0;
    for (int l = a.line; l <= last; ++l) {
        std::string& line = m_lines[static_cast<std::size_t>(l)];
        if (trimRight(line).empty()) continue;
        int delta;
        if (allCommented) {
            const auto at = static_cast<std::size_t>(leadingSpaces(line));
            const std::size_t n = line.compare(at, 3, std::string(commentPrefix()) + " ") == 0 ? 3 : 2;
            line.erase(at, n);
            delta = -static_cast<int>(n);
        } else {
            line.insert(static_cast<std::size_t>(minIndent), std::string(commentPrefix()) + " ");
            delta = 3;
        }
        if (m_cursor.line == l) m_cursor.col = std::max(0, m_cursor.col + delta);
        if (m_anchor.line == l) m_anchor.col = std::max(0, m_anchor.col + delta);
    }
    m_cursor = clamp(m_cursor);
    m_anchor = clamp(m_anchor);
    touched();
}

void CodeEditor::duplicateLine() {
    if (m_readOnly) return;
    pushUndo();
    const std::string copy = m_lines[static_cast<std::size_t>(m_cursor.line)];
    m_lines.insert(m_lines.begin() + m_cursor.line + 1, copy);
    ++m_cursor.line;
    m_anchor = m_cursor;
    touched();
}

// ------------------------------------------------------------------ kursor

void CodeEditor::moveCursor(Pos p, bool select) {
    m_cursor = clamp(p);
    if (!select) m_anchor = m_cursor;
    m_scrollToCursor = true;
}

CodeEditor::Pos CodeEditor::wordLeft(Pos p) const {
    if (p.col == 0) return p.line > 0 ? Pos{p.line - 1, static_cast<int>(m_lines[static_cast<std::size_t>(p.line - 1)].size())} : p;
    const std::string& l = m_lines[static_cast<std::size_t>(p.line)];
    int c = p.col;
    while (c > 0 && l[static_cast<std::size_t>(c - 1)] == ' ') --c;
    if (c > 0 && scripting::isIdentChar(l[static_cast<std::size_t>(c - 1)])) {
        while (c > 0 && scripting::isIdentChar(l[static_cast<std::size_t>(c - 1)])) --c;
    } else if (c > 0) {
        --c;
    }
    return {p.line, c};
}

CodeEditor::Pos CodeEditor::wordRight(Pos p) const {
    const std::string& l = m_lines[static_cast<std::size_t>(p.line)];
    if (p.col >= static_cast<int>(l.size())) return p.line + 1 < static_cast<int>(m_lines.size()) ? Pos{p.line + 1, 0} : p;
    int c = p.col;
    if (scripting::isIdentChar(l[static_cast<std::size_t>(c)])) {
        while (c < static_cast<int>(l.size()) && scripting::isIdentChar(l[static_cast<std::size_t>(c)])) ++c;
    } else {
        ++c;
    }
    while (c < static_cast<int>(l.size()) && l[static_cast<std::size_t>(c)] == ' ') ++c;
    return {p.line, c};
}

void CodeEditor::selectWord(Pos p) {
    const std::string& l = m_lines[static_cast<std::size_t>(p.line)];
    int a = p.col;
    int b = p.col;
    while (a > 0 && scripting::isIdentChar(l[static_cast<std::size_t>(a - 1)])) --a;
    while (b < static_cast<int>(l.size()) && scripting::isIdentChar(l[static_cast<std::size_t>(b)])) ++b;
    m_anchor = {p.line, a};
    m_cursor = {p.line, b};
}

// ------------------------------------------------------------------ podpowiedzi

std::optional<scripting::ApiSpan> CodeEditor::resolve(std::size_t offset) const {
    return m_language == Language::Glsl ? scripting::resolveShaderAt(text(), offset) : scripting::resolveAt(text(), offset);
}

void CodeEditor::setLanguage(Language language) {
    if (m_language == language) return;
    m_language = language;
    m_tokensValid = false;
    m_sigVersion = 0;
    closeCompletion();
}

void CodeEditor::updateCompletion(bool explicitRequest) {
    const std::size_t offset = offsetOf(m_cursor);
    m_completion = m_language == Language::Glsl ? scripting::completeShaderAt(text(), offset, explicitRequest)
                                                : scripting::completeAt(text(), offset, explicitRequest);
    m_completionOpen = !m_completion.items.empty();
    m_completionSel = 0;
    m_completionScroll = true;
    m_completionFrom = posOf(m_completion.replaceFrom);
}

void CodeEditor::acceptCompletion() {
    if (!m_completionOpen || m_completion.items.empty()) return;
    const scripting::CompletionItem& item = m_completion.items[static_cast<std::size_t>(m_completionSel)];
    pushUndo();
    // zastepujemy wpisany prefiks i reszte slowa za kursorem
    Pos to = m_cursor;
    const std::string& line = m_lines[static_cast<std::size_t>(to.line)];
    while (to.col < static_cast<int>(line.size()) && scripting::isIdentChar(line[static_cast<std::size_t>(to.col)])) ++to.col;
    if (m_completionFrom.line == m_cursor.line && m_completionFrom.col <= m_cursor.col) erase(m_completionFrom, to);
    std::string insert = item.label;
    bool inParens = false;
    if (item.entry && !m_completion.inString &&
        (item.kind == ApiKind::Function || item.kind == ApiKind::Method) && charAt(m_cursor) != '(') {
        if (item.entry->signature.find('{') != std::string_view::npos && item.entry->signature.find('(') == std::string_view::npos) {
            insert += "{}";
        } else {
            insert += "()";
        }
        inParens = scripting::apiHasParams(*item.entry);
    }
    insertText(insert);
    if (inParens) {
        m_cursor.col -= 1;
        m_anchor = m_cursor;
    }
    m_completionOpen = false;
    touched();
    // po wybraniu modulu od razu jego czlonkowie nie sa podpowiadani - dopiero po kropce
}

// ------------------------------------------------------------------ wejscie

void CodeEditor::handleKeyboard(Result& result) {
    ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl && !io.KeyAlt; // AltGr (Ctrl+Alt) = polskie znaki
    const bool shift = io.KeyShift;
    auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); };

    // --- lista podpowiedzi przejmuje strzalki/Enter/Tab/Esc ---
    if (m_completionOpen) {
        const int count = static_cast<int>(m_completion.items.size());
        if (pressed(ImGuiKey_DownArrow)) {
            m_completionSel = (m_completionSel + 1) % count;
            m_completionScroll = true;
            return;
        }
        if (pressed(ImGuiKey_UpArrow)) {
            m_completionSel = (m_completionSel + count - 1) % count;
            m_completionScroll = true;
            return;
        }
        if (pressed(ImGuiKey_PageDown)) {
            m_completionSel = std::min(count - 1, m_completionSel + 8);
            m_completionScroll = true;
            return;
        }
        if (pressed(ImGuiKey_PageUp)) {
            m_completionSel = std::max(0, m_completionSel - 8);
            m_completionScroll = true;
            return;
        }
        if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter) || pressed(ImGuiKey_Tab)) {
            acceptCompletion();
            return;
        }
        if (pressed(ImGuiKey_Escape)) {
            closeCompletion();
            return;
        }
    }

    if (ctrl && pressed(ImGuiKey_Space)) {
        updateCompletion(true);
        return;
    }
    if (pressed(ImGuiKey_F1) || pressed(ImGuiKey_F12)) {
        result.docsRequested = true;
        if (auto span = resolve(offsetOf(m_cursor))) result.docsRequest = scripting::apiId(*span->entry);
        else if (m_signature && m_signature->entry) result.docsRequest = scripting::apiId(*m_signature->entry);
        return;
    }

    // --- ruch kursora ---
    const Pos old = m_cursor;
    bool moved = false;
    auto vertical = [&](int delta) {
        if (m_preferredCol < 0) m_preferredCol = visualCol(m_cursor.line, m_cursor.col);
        const int line = std::clamp(m_cursor.line + delta, 0, static_cast<int>(m_lines.size()) - 1);
        const int pref = m_preferredCol;
        moveCursor({line, byteCol(line, pref)}, shift);
        m_preferredCol = pref;
        moved = true;
    };
    if (pressed(ImGuiKey_UpArrow)) vertical(-1);
    else if (pressed(ImGuiKey_DownArrow)) vertical(1);
    else if (pressed(ImGuiKey_PageUp)) vertical(-std::max(1, static_cast<int>(ImGui::GetWindowHeight() / m_lineH) - 2));
    else if (pressed(ImGuiKey_PageDown)) vertical(std::max(1, static_cast<int>(ImGui::GetWindowHeight() / m_lineH) - 2));
    else if (pressed(ImGuiKey_LeftArrow)) {
        if (hasSelection() && !shift) moveCursor(selection().first, false);
        else if (ctrl) moveCursor(wordLeft(m_cursor), shift);
        else if (m_cursor.col > 0) {
            Pos p = m_cursor;
            --p.col;
            while (p.col > 0 && isContinuation(m_lines[static_cast<std::size_t>(p.line)][static_cast<std::size_t>(p.col)])) --p.col;
            moveCursor(p, shift);
        } else if (m_cursor.line > 0) {
            moveCursor({m_cursor.line - 1, static_cast<int>(m_lines[static_cast<std::size_t>(m_cursor.line - 1)].size())}, shift);
        }
        moved = true;
        m_preferredCol = -1;
    } else if (pressed(ImGuiKey_RightArrow)) {
        if (hasSelection() && !shift) moveCursor(selection().second, false);
        else if (ctrl) moveCursor(wordRight(m_cursor), shift);
        else {
            const std::string& l = m_lines[static_cast<std::size_t>(m_cursor.line)];
            if (m_cursor.col < static_cast<int>(l.size())) {
                Pos p = m_cursor;
                ++p.col;
                while (p.col < static_cast<int>(l.size()) && isContinuation(l[static_cast<std::size_t>(p.col)])) ++p.col;
                moveCursor(p, shift);
            } else if (m_cursor.line + 1 < static_cast<int>(m_lines.size())) {
                moveCursor({m_cursor.line + 1, 0}, shift);
            }
        }
        moved = true;
        m_preferredCol = -1;
    } else if (pressed(ImGuiKey_Home)) {
        if (ctrl) moveCursor({0, 0}, shift);
        else {
            // "inteligentny" Home: najpierw poczatek tekstu, potem poczatek linii
            const int indent = leadingSpaces(m_lines[static_cast<std::size_t>(m_cursor.line)]);
            moveCursor({m_cursor.line, m_cursor.col == indent ? 0 : indent}, shift);
        }
        moved = true;
        m_preferredCol = -1;
    } else if (pressed(ImGuiKey_End)) {
        if (ctrl) moveCursor({static_cast<int>(m_lines.size()) - 1, 1 << 30}, shift);
        else moveCursor({m_cursor.line, 1 << 30}, shift);
        moved = true;
        m_preferredCol = -1;
    }
    if (moved) {
        if (!(m_cursor == old)) closeCompletion();
        return;
    }

    // --- skroty ---
    if (ctrl) {
        if (pressed(ImGuiKey_A)) {
            m_anchor = {0, 0};
            m_cursor = {static_cast<int>(m_lines.size()) - 1, static_cast<int>(m_lines.back().size())};
            return;
        }
        if (pressed(ImGuiKey_C) || pressed(ImGuiKey_Insert)) {
            if (hasSelection()) ImGui::SetClipboardText(selectedText().c_str());
            else ImGui::SetClipboardText((m_lines[static_cast<std::size_t>(m_cursor.line)] + "\n").c_str());
            return;
        }
        if (pressed(ImGuiKey_X) && !m_readOnly) {
            pushUndo();
            if (hasSelection()) {
                ImGui::SetClipboardText(selectedText().c_str());
                deleteSelection();
            } else { // cala linia
                ImGui::SetClipboardText((m_lines[static_cast<std::size_t>(m_cursor.line)] + "\n").c_str());
                if (m_lines.size() > 1) m_lines.erase(m_lines.begin() + m_cursor.line);
                else m_lines[0].clear();
                m_cursor = m_anchor = clamp({m_cursor.line, 0});
            }
            touched();
            return;
        }
        if (pressed(ImGuiKey_V) && !m_readOnly) {
            if (const char* clip = ImGui::GetClipboardText()) {
                pushUndo();
                insertText(clip);
                touched();
            }
            return;
        }
        if (pressed(ImGuiKey_Z)) {
            shift ? redo() : undo();
            closeCompletion();
            return;
        }
        if (pressed(ImGuiKey_Y)) {
            redo();
            closeCompletion();
            return;
        }
        if (pressed(ImGuiKey_Slash)) {
            toggleComment();
            return;
        }
        if (pressed(ImGuiKey_D)) {
            duplicateLine();
            return;
        }
        if (pressed(ImGuiKey_Backspace) && !m_readOnly) {
            pushUndo();
            erase(wordLeft(m_cursor), m_cursor);
            touched();
            return;
        }
        if (pressed(ImGuiKey_Delete) && !m_readOnly) {
            pushUndo();
            erase(m_cursor, wordRight(m_cursor));
            touched();
            return;
        }
        return; // inne skroty z Ctrl nie wpisuja znakow
    }

    if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) {
        newline();
        return;
    }
    if (pressed(ImGuiKey_Backspace)) {
        backspace();
        return;
    }
    if (pressed(ImGuiKey_Delete)) {
        deleteForward();
        closeCompletion();
        return;
    }
    if (pressed(ImGuiKey_Tab)) {
        if (shift || (hasSelection() && m_cursor.line != m_anchor.line)) {
            indentLines(shift);
        } else if (!m_readOnly) {
            pushUndo();
            const int spaces = kTab - visualCol(m_cursor.line, m_cursor.col) % kTab;
            insertText(std::string(static_cast<std::size_t>(spaces), ' '));
            touched();
        }
        return;
    }
    if (pressed(ImGuiKey_Escape)) {
        m_anchor = m_cursor;
        return;
    }

    for (ImWchar ch : io.InputQueueCharacters) {
        if (ch >= 32 && ch != 127) typeChar(ch);
    }
}

CodeEditor::Pos CodeEditor::posFromScreen(const ImVec2& mouse, const ImVec2& origin, float textX) const {
    const int line = std::clamp(static_cast<int>(std::floor((mouse.y - origin.y) / m_lineH)), 0,
                                static_cast<int>(m_lines.size()) - 1);
    const int visual = std::max(0, static_cast<int>(std::lround((mouse.x - textX) / m_charW)));
    return {line, byteCol(line, visual)};
}

void CodeEditor::handleMouse(Result& result, const ImVec2& origin, float textX, bool hovered) {
    ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl && !io.KeyAlt;
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const Pos p = posFromScreen(io.MousePos, origin, textX);
        closeCompletion();
        if (ctrl) {
            // Ctrl+klik: dokumentacja funkcji pod mysza
            if (auto span = resolve(offsetOf(p))) {
                result.docsRequested = true;
                result.docsRequest = scripting::apiId(*span->entry);
                return;
            }
        }
        if (io.MousePos.x < textX) { // klik w numer linii = zaznaczenie linii
            m_anchor = {p.line, 0};
            m_cursor = p.line + 1 < static_cast<int>(m_lines.size()) ? Pos{p.line + 1, 0}
                                                                     : Pos{p.line, static_cast<int>(m_lines[static_cast<std::size_t>(p.line)].size())};
            m_dragging = false;
            return;
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            selectWord(p);
            m_dragging = false;
        } else {
            moveCursor(p, io.KeyShift);
            m_dragging = true;
        }
        m_preferredCol = -1;
    }
    if (m_dragging) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            m_cursor = posFromScreen(io.MousePos, origin, textX);
            m_scrollToCursor = true;
        } else {
            m_dragging = false;
        }
    }
}

// ------------------------------------------------------------------ rysowanie

void CodeEditor::retokenize() {
    m_tokens.resize(m_lines.size());
    scripting::LexState state;
    for (std::size_t i = 0; i < m_lines.size(); ++i) tokenize(m_language, m_lines[i], state, m_tokens[i]);
    m_tokensValid = true;
}

void CodeEditor::drawText(ImDrawList* dl, const ImVec2& origin, float textX, int firstLine, int lastLine) {
    ImFont* font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();
    const auto& globals = apiGlobals(m_language);
    const bool glsl = m_language == Language::Glsl;
    for (int l = firstLine; l <= lastLine; ++l) {
        const std::string& line = m_lines[static_cast<std::size_t>(l)];
        const auto& tokens = m_tokens[static_cast<std::size_t>(l)];
        const float y = origin.y + static_cast<float>(l) * m_lineH;
        float x = textX;
        for (std::size_t ti = 0; ti < tokens.size(); ++ti) {
            const scripting::Token& t = tokens[ti];
            const std::string_view word = std::string_view(line).substr(t.begin, t.length);
            ImU32 col = kColText;
            switch (t.kind) {
            case TokenKind::Keyword:
                col = (word == "nil" || word == "true" || word == "false") ? kColConstant : kColKeyword;
                if (glsl && word != "true" && word != "false" && (word.find("vec") != std::string_view::npos ||
                    word.find("mat") != std::string_view::npos || word == "float" || word == "int" ||
                    word == "uint" || word == "bool" || word == "void" || word == "color" || word == "sampler2D"))
                    col = kColApi; // typy
                break;
            case TokenKind::Number: col = kColNumber; break;
            case TokenKind::String: col = kColString; break;
            case TokenKind::Comment: col = kColComment; break;
            case TokenKind::Operator:
            case TokenKind::Punct: col = kColPunct; break;
            case TokenKind::Identifier: {
                const bool member = t.begin > 0 && (line[t.begin - 1] == '.' || line[t.begin - 1] == ':') &&
                                    !(t.begin > 1 && line[t.begin - 2] == '.');
                std::size_t n = t.begin + t.length;
                while (n < line.size() && line[n] == ' ') ++n;
                const bool call = n < line.size() && (line[n] == '(' || line[n] == '"' || line[n] == '{');
                if (call) col = kColFunction;
                else if (member) col = kColMember;
                else if (globals.contains(word)) col = kColApi;
                if (!glsl && !member && (word == "self" || word == "script")) col = kColConstant;
                break;
            }
            case TokenKind::Whitespace: break;
            }
            const int chars = visualCol(l, static_cast<int>(t.begin + t.length)) - visualCol(l, static_cast<int>(t.begin));
            if (t.kind != TokenKind::Whitespace)
                dl->AddText(font, fontSize, ImVec2(x, y), col, word.data(), word.data() + word.size());
            x += static_cast<float>(chars) * m_charW;
        }
    }
}

void CodeEditor::drawCompletion(const ImVec2& cursorScreen) {
    if (!m_completionOpen || m_completion.items.empty()) return;
    const int count = static_cast<int>(m_completion.items.size());
    m_completionSel = std::clamp(m_completionSel, 0, count - 1);
    const int visible = std::min(count, 10);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float listH = static_cast<float>(visible) * ImGui::GetTextLineHeightWithSpacing() + style.WindowPadding.y * 2;

    // Pod kursorem albo nad nim, gdy brakuje miejsca.
    ImVec2 pos(cursorScreen.x - 22.0f, cursorScreen.y + m_lineH + 2.0f);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (pos.y + listH > vp->WorkPos.y + vp->WorkSize.y) pos.y = cursorScreen.y - listH - 2.0f;
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowBgAlpha(0.97f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    if (ImGui::Begin("##kaput_completion", nullptr, flags)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        ImGui::BeginChild("##list", ImVec2(260.0f, static_cast<float>(visible) * ImGui::GetTextLineHeightWithSpacing()),
                          ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
        for (int i = 0; i < count; ++i) {
            const auto& item = m_completion.items[static_cast<std::size_t>(i)];
            ImGui::PushID(i);
            const bool selected = i == m_completionSel;
            const ImVec2 rowPos = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##item", selected, ImGuiSelectableFlags_None, ImVec2(0, 0))) {
                m_completionSel = i;
                acceptCompletion();
                m_focusRequest = true;
            }
            if (selected && m_completionScroll) ImGui::SetScrollHereY();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const bool api = item.entry != nullptr;
            dl->AddText(ImVec2(rowPos.x + 2, rowPos.y), kindColor(item.kind, api), kindIcon(item.kind, api));
            dl->AddText(ImVec2(rowPos.x + 18, rowPos.y), selected ? IM_COL32(255, 255, 255, 255) : kColText,
                        item.label.c_str());
            if (item.entry && !item.entry->type.empty() && item.kind != ApiKind::Module) {
                const std::string type(item.entry->type);
                const float w = ImGui::CalcTextSize(type.c_str()).x;
                dl->AddText(ImVec2(rowPos.x + 250 - w, rowPos.y), kColLineNumber, type.c_str());
            }
            ImGui::PopID();
            if (!m_completionOpen) break; // zaakceptowano klikiem
        }
        m_completionScroll = false;
        ImGui::EndChild();

        // Opis zaznaczonej pozycji obok listy.
        if (m_completionOpen) {
            const auto& item = m_completion.items[static_cast<std::size_t>(m_completionSel)];
            if (item.entry) {
                ImGui::SameLine();
                ImGui::BeginGroup();
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 330.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, kColFunction);
                ImGui::TextUnformatted(item.entry->signature.data(), item.entry->signature.data() + item.entry->signature.size());
                ImGui::PopStyleColor();
                ImGui::Separator();
                ImGui::TextUnformatted(item.entry->summary.data(), item.entry->summary.data() + item.entry->summary.size());
                ImGui::Spacing();
                ImGui::TextDisabled("Enter/Tab - wstaw, F1 - dokumentacja");
                ImGui::PopTextWrapPos();
                ImGui::EndGroup();
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}


void CodeEditor::drawSignatureHelp(const ImVec2& cursorScreen) {
    if (m_completionOpen) return;
    const std::size_t offset = offsetOf(m_cursor);
    if (offset != m_sigOffset || m_version != m_sigVersion) {
        m_sigOffset = offset;
        m_sigVersion = m_version;
        m_signature = m_language == Language::Glsl ? scripting::callShaderAt(text(), offset) : scripting::callAt(text(), offset);
    }
    if (!m_signature || !m_signature->entry) return;
    const scripting::ApiEntry& e = *m_signature->entry;
    const ImVec2 pos(cursorScreen.x - 8.0f, cursorScreen.y - ImGui::GetTextLineHeightWithSpacing() * 2.0f - 10.0f);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowBgAlpha(0.95f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                       ImGuiWindowFlags_NoDocking;
    if (ImGui::Begin("##kaput_signature", nullptr, flags)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        drawSignature(e.signature, m_signature->argument);
        ImGui::TextDisabled("%.*s", static_cast<int>(e.summary.size()), e.summary.data());
    }
    ImGui::End();
}

void CodeEditor::drawHover(Result& result, const ImVec2& origin, float textX, bool hovered) {
    (void)result;
    m_hoverSpan.reset();
    if (!hovered || m_dragging) return;
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MousePos.x < textX) return;
    const Pos p = posFromScreen(io.MousePos, origin, textX);
    // mysz musi byc nad tekstem (nie za koncem linii)
    if (io.MousePos.x > textX + static_cast<float>(visualCol(p.line, static_cast<int>(m_lines[static_cast<std::size_t>(p.line)].size()))) * m_charW)
        return;
    const Pos exact{p.line, byteCol(p.line, std::max(0, static_cast<int>((io.MousePos.x - textX) / m_charW)))};
    const std::size_t offset = offsetOf(exact);
    if (offset != m_hoverOffset) {
        m_hoverOffset = offset;
        m_hoverSince = ImGui::GetTime();
    }
    m_hoverSpan = resolve(offset);
    if (!m_hoverSpan) return;

    const bool ctrl = io.KeyCtrl && !io.KeyAlt;
    const Pos a = posOf(m_hoverSpan->begin);
    const Pos b = posOf(m_hoverSpan->end);
    if (ctrl) {
        // link: podkreslenie + kursor reki
        const float y = origin.y + static_cast<float>(a.line + 1) * m_lineH - 2.0f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(textX + static_cast<float>(visualCol(a.line, a.col)) * m_charW, y),
                                            ImVec2(textX + static_cast<float>(visualCol(b.line, b.col)) * m_charW, y),
                                            kColLink, 1.0f);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (ImGui::GetTime() - m_hoverSince > 0.45 || ctrl) {
        const scripting::ApiEntry& e = *m_hoverSpan->entry;
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, kColFunction);
        ImGui::TextUnformatted(e.signature.data(), e.signature.data() + e.signature.size());
        ImGui::PopStyleColor();
        ImGui::TextUnformatted(e.summary.data(), e.summary.data() + e.summary.size());
        ImGui::TextDisabled("Ctrl+klik - dokumentacja");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

CodeEditor::Result CodeEditor::draw(const char* id, ImVec2 size) {
    Result result;
    m_changedThisFrame = false;
    if (!m_tokensValid) retokenize();

    ImGui::PushFont(ImGuiLayer::monoFont());
    m_charW = ImGui::CalcTextSize("M").x;
    m_lineH = std::floor(ImGui::GetTextLineHeight() * 1.25f);

    const float gutterW = static_cast<float>(std::to_string(m_lines.size()).size() + 3) * m_charW;
    float maxCols = 0.0f;
    for (int l = 0; l < static_cast<int>(m_lines.size()); ++l)
        maxCols = std::max(maxCols, static_cast<float>(visualCol(l, static_cast<int>(m_lines[static_cast<std::size_t>(l)].size()))));

    if (m_focusRequest && m_window) {
        ImGui::FocusWindow(m_window);
        m_focusRequest = false;
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(30, 30, 30, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild(id, size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleVar();
    m_window = ImGui::GetCurrentWindow();
    const bool focused = ImGui::IsWindowFocused();
    const bool hovered = ImGui::IsWindowHovered() && !ImGui::IsAnyItemActive();
    result.focused = focused;

    const ImVec2 origin = ImGui::GetCursorScreenPos(); // uwzglednia przewiniecie
    const float textX = origin.x + gutterW + m_charW;
    ImGui::Dummy(ImVec2(gutterW + (maxCols + 4.0f) * m_charW, static_cast<float>(m_lines.size()) * m_lineH +
                                                               ImGui::GetWindowHeight() * 0.5f));

    if (focused) {
        // Klawiatura nalezy do edytora: skroty edytora sceny i gra ja pomijaja (jak przy polu tekstowym).
        ImGui::GetCurrentContext()->WantTextInputNextFrame = 1;
        handleKeyboard(result);
    }
    handleMouse(result, origin, textX, hovered);
    if (!m_tokensValid) retokenize();

    // Widoczne linie
    const float scrollY = ImGui::GetScrollY();
    const float viewH = ImGui::GetWindowHeight();
    const int firstLine = std::max(0, static_cast<int>(scrollY / m_lineH));
    const int lastLine = std::min(static_cast<int>(m_lines.size()) - 1, static_cast<int>((scrollY + viewH) / m_lineH) + 1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 winPos = ImGui::GetWindowPos();
    const float winW = ImGui::GetWindowWidth();

    // tlo biezacej linii i znaczniki bledow wykonania
    const float curY = origin.y + static_cast<float>(m_cursor.line) * m_lineH;
    if (focused && !hasSelection())
        dl->AddRectFilled(ImVec2(winPos.x, curY), ImVec2(winPos.x + winW, curY + m_lineH), kColCurrentLine);
    for (const Marker& m : m_markers) {
        if (m.syntax || m.line < 1 || m.line > static_cast<int>(m_lines.size())) continue;
        const float y = origin.y + static_cast<float>(m.line - 1) * m_lineH;
        dl->AddRectFilled(ImVec2(winPos.x, y), ImVec2(winPos.x + winW, y + m_lineH), kColErrorLine);
    }

    // zaznaczenie
    if (hasSelection()) {
        const auto [a, b] = selection();
        for (int l = std::max(a.line, firstLine); l <= std::min(b.line, lastLine); ++l) {
            const int from = l == a.line ? visualCol(l, a.col) : 0;
            const int to = l == b.line ? visualCol(l, b.col)
                                       : visualCol(l, static_cast<int>(m_lines[static_cast<std::size_t>(l)].size())) + 1;
            const float y = origin.y + static_cast<float>(l) * m_lineH;
            dl->AddRectFilled(ImVec2(textX + static_cast<float>(from) * m_charW, y),
                              ImVec2(textX + static_cast<float>(to) * m_charW, y + m_lineH), kColSelection);
        }
    }

    // para nawiasow przy kursorze
    {
        auto matchAt = [&](Pos p) -> std::optional<std::pair<Pos, Pos>> {
            const char c = charAt(p);
            const char* opens = "([{";
            const char* closes = ")]}";
            const char* o = std::strchr(opens, c);
            const char* cl = std::strchr(closes, c);
            if (!c || (!o && !cl)) return std::nullopt;
            const std::string& all = text();
            const std::size_t start = offsetOf(p);
            int depth = 0;
            if (o) {
                const char close = closes[o - opens];
                for (std::size_t i = start; i < all.size() && i < start + 20000; ++i) {
                    if (all[i] == c) ++depth;
                    else if (all[i] == close && --depth == 0) return std::pair{p, posOf(i)};
                }
            } else {
                const char open = opens[cl - closes];
                for (std::size_t i = start + 1; i-- > 0 && start - i < 20000;) {
                    if (all[i] == c) ++depth;
                    else if (all[i] == open && --depth == 0) return std::pair{posOf(i), p};
                }
            }
            return std::nullopt;
        };
        auto match = matchAt(m_cursor);
        if (!match && m_cursor.col > 0) match = matchAt({m_cursor.line, m_cursor.col - 1});
        if (match && focused) {
            for (const Pos& p : {match->first, match->second}) {
                const float x = textX + static_cast<float>(visualCol(p.line, p.col)) * m_charW;
                const float y = origin.y + static_cast<float>(p.line) * m_lineH;
                dl->AddRectFilled(ImVec2(x, y), ImVec2(x + m_charW, y + m_lineH), kColBracket);
            }
        }
    }

    drawText(dl, ImVec2(origin.x, origin.y + (m_lineH - ImGui::GetTextLineHeight()) * 0.5f), textX, firstLine, lastLine);

    // falka pod linia z bledem skladni
    for (const Marker& m : m_markers) {
        if (!m.syntax || m.line < 1 || m.line > static_cast<int>(m_lines.size())) continue;
        const int l = m.line - 1;
        const std::string& line = m_lines[static_cast<std::size_t>(l)];
        const float x0 = textX + static_cast<float>(leadingSpaces(line)) * m_charW;
        const float x1 = std::max(x0 + 3.0f * m_charW, textX + static_cast<float>(visualCol(l, static_cast<int>(line.size()))) * m_charW);
        const float y = origin.y + static_cast<float>(l + 1) * m_lineH - 2.0f;
        for (float x = x0; x < x1; x += 4.0f) {
            dl->AddLine(ImVec2(x, y), ImVec2(x + 2.0f, y - 2.0f), kColError);
            dl->AddLine(ImVec2(x + 2.0f, y - 2.0f), ImVec2(x + 4.0f, y), kColError);
        }
    }

    // numery linii (przyklejone do lewej krawedzi przy przewijaniu w poziomie)
    const float gutterX = winPos.x;
    dl->AddRectFilled(ImVec2(gutterX, winPos.y), ImVec2(gutterX + gutterW, winPos.y + viewH), IM_COL32(30, 30, 30, 255));
    for (int l = firstLine; l <= lastLine; ++l) {
        const std::string num = std::to_string(l + 1);
        const float y = origin.y + static_cast<float>(l) * m_lineH + (m_lineH - ImGui::GetTextLineHeight()) * 0.5f;
        bool error = false;
        for (const Marker& m : m_markers) error |= m.line == l + 1;
        dl->AddText(ImVec2(gutterX + gutterW - static_cast<float>(num.size() + 1) * m_charW, y),
                    error ? kColError : (l == m_cursor.line ? kColLineNumberActive : kColLineNumber), num.c_str());
    }
    // komunikat bledu na koncu linii
    for (const Marker& m : m_markers) {
        if (m.line < 1 || m.line > static_cast<int>(m_lines.size()) || m.line - 1 < firstLine || m.line - 1 > lastLine) continue;
        const int l = m.line - 1;
        const float x = textX + static_cast<float>(visualCol(l, static_cast<int>(m_lines[static_cast<std::size_t>(l)].size())) + 3) * m_charW;
        const float y = origin.y + static_cast<float>(l) * m_lineH + (m_lineH - ImGui::GetTextLineHeight()) * 0.5f;
        dl->AddText(ImVec2(x, y), IM_COL32(240, 110, 100, 200), m.message.c_str());
    }

    // kursor
    const ImVec2 cursorScreen(textX + static_cast<float>(visualCol(m_cursor.line, m_cursor.col)) * m_charW, curY);
    if (focused) {
        const bool blinkOn = std::fmod(ImGui::GetTime() - m_lastTypeTime, 1.0) < 0.6 || m_changedThisFrame;
        if (blinkOn) dl->AddRectFilled(cursorScreen, ImVec2(cursorScreen.x + 2.0f, cursorScreen.y + m_lineH), kColCursor);
    }

    // przewiniecie do kursora
    if (m_scrollToCursor) {
        m_scrollToCursor = false;
        // margines 3 linii nad i pod kursorem
        const float margin = 3.0f * m_lineH;
        const float cy = static_cast<float>(m_cursor.line) * m_lineH;
        const float bottom = viewH - ImGui::GetStyle().ScrollbarSize;
        if (cy - margin < scrollY) ImGui::SetScrollY(std::max(0.0f, cy - margin));
        else if (cy + m_lineH + margin > scrollY + bottom) ImGui::SetScrollY(cy + m_lineH + margin - bottom);
        const float cx = gutterW + static_cast<float>(visualCol(m_cursor.line, m_cursor.col)) * m_charW;
        const float scrollX = ImGui::GetScrollX();
        if (cx - gutterW < scrollX) ImGui::SetScrollX(std::max(0.0f, cx - gutterW - 4.0f * m_charW));
        else if (cx + 4.0f * m_charW > scrollX + winW) ImGui::SetScrollX(cx + 4.0f * m_charW - winW);
    }

    drawHover(result, origin, textX, hovered);
    ImGui::EndChild();
    ImGui::PopStyleColor();

    if (focused || m_completionOpen) {
        drawCompletion(cursorScreen);
        if (focused) drawSignatureHelp(cursorScreen);
    }
    if (!focused && !ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow)) closeCompletion();
    ImGui::PopFont();

    result.changed = m_changedThisFrame;
    return result;
}

} // namespace kaput::editor
