#include "kaput/scripting/LuaLexer.h"

#include "lauxlib.h"
#include "lua.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace kaput::scripting {
namespace {

constexpr std::array<std::string_view, 22> kKeywords = {
    "and",   "break", "do",  "else", "elseif", "end",    "false", "for",  "function", "goto",  "if",
    "in",    "local", "nil", "not",  "or",     "repeat", "return", "then", "true",     "until", "while"};

// Szuka zamkniecia "]=*]" o danym poziomie od pozycji `from`. Zwraca pozycje za zamknieciem albo npos.
std::size_t findLongClose(std::string_view line, std::size_t from, int level) {
    for (std::size_t i = from; i < line.size(); ++i) {
        if (line[i] != ']') continue;
        std::size_t j = i + 1;
        int eq = 0;
        while (j < line.size() && line[j] == '=') {
            ++eq;
            ++j;
        }
        if (eq == level && j < line.size() && line[j] == ']') return j + 1;
    }
    return std::string_view::npos;
}

// "[" "="* "[" od pozycji i -> poziom albo -1.
int longOpenLevel(std::string_view line, std::size_t i) {
    if (i >= line.size() || line[i] != '[') return -1;
    std::size_t j = i + 1;
    int eq = 0;
    while (j < line.size() && line[j] == '=') {
        ++eq;
        ++j;
    }
    return (j < line.size() && line[j] == '[') ? eq : -1;
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isHexDigit(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

} // namespace

bool isLuaKeyword(std::string_view word) {
    return std::find(kKeywords.begin(), kKeywords.end(), word) != kKeywords.end();
}

void tokenizeLine(std::string_view line, LexState& state, std::vector<Token>& out) {
    out.clear();
    auto push = [&](std::size_t begin, std::size_t end, TokenKind kind) {
        if (end > begin)
            out.push_back({static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end - begin), kind});
    };

    std::size_t i = 0;
    // Kontynuacja dlugiego komentarza / stringu z poprzedniej linii.
    if (state.longLevel >= 0) {
        const std::size_t close = findLongClose(line, 0, state.longLevel);
        const TokenKind kind = state.longComment ? TokenKind::Comment : TokenKind::String;
        if (close == std::string_view::npos) {
            push(0, line.size(), kind);
            return;
        }
        push(0, close, kind);
        state = {};
        i = close;
    }

    while (i < line.size()) {
        const char c = line[i];
        const std::size_t start = i;
        if (c == ' ' || c == '\t' || c == '\r') {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
            push(start, i, TokenKind::Whitespace);
        } else if (c == '-' && i + 1 < line.size() && line[i + 1] == '-') {
            const int level = longOpenLevel(line, i + 2);
            if (level >= 0) {
                const std::size_t close = findLongClose(line, i + 4 + static_cast<std::size_t>(level), level);
                if (close == std::string_view::npos) {
                    push(start, line.size(), TokenKind::Comment);
                    state.longLevel = static_cast<std::int16_t>(level);
                    state.longComment = true;
                    return;
                }
                i = close;
            } else {
                i = line.size();
            }
            push(start, i, TokenKind::Comment);
        } else if (c == '[' && longOpenLevel(line, i) >= 0) {
            const int level = longOpenLevel(line, i);
            const std::size_t close = findLongClose(line, i + 2 + static_cast<std::size_t>(level), level);
            if (close == std::string_view::npos) {
                push(start, line.size(), TokenKind::String);
                state.longLevel = static_cast<std::int16_t>(level);
                state.longComment = false;
                return;
            }
            i = close;
            push(start, i, TokenKind::String);
        } else if (c == '"' || c == '\'') {
            ++i;
            while (i < line.size() && line[i] != c) {
                if (line[i] == '\\' && i + 1 < line.size()) ++i;
                ++i;
            }
            if (i < line.size()) ++i; // zamykajacy cudzyslow
            push(start, i, TokenKind::String);
        } else if (isDigit(c) || (c == '.' && i + 1 < line.size() && isDigit(line[i + 1]))) {
            if (c == '0' && i + 1 < line.size() && (line[i + 1] == 'x' || line[i + 1] == 'X')) {
                i += 2;
                while (i < line.size() && (isHexDigit(line[i]) || line[i] == '.')) ++i;
            } else {
                while (i < line.size() && (isDigit(line[i]) || line[i] == '.')) ++i;
                if (i < line.size() && (line[i] == 'e' || line[i] == 'E')) {
                    ++i;
                    if (i < line.size() && (line[i] == '+' || line[i] == '-')) ++i;
                    while (i < line.size() && isDigit(line[i])) ++i;
                }
            }
            push(start, i, TokenKind::Number);
        } else if (isIdentStart(c)) {
            while (i < line.size() && isIdentChar(line[i])) ++i;
            push(start, i, isLuaKeyword(line.substr(start, i - start)) ? TokenKind::Keyword : TokenKind::Identifier);
        } else if (c == '(' || c == ')' || c == '{' || c == '}' || c == '[' || c == ']' || c == ',' || c == ';' ||
                   c == ':' || (c == '.' && !(i + 1 < line.size() && line[i + 1] == '.'))) {
            ++i;
            if (c == ':' && i < line.size() && line[i] == ':') ++i; // ::etykieta::
            push(start, i, TokenKind::Punct);
        } else if (static_cast<unsigned char>(c) >= 0x80) {
            // Znaki spoza ASCII (np. polskie litery poza komentarzem) - jeden znak UTF-8.
            ++i;
            while (i < line.size() && (static_cast<unsigned char>(line[i]) & 0xC0) == 0x80) ++i;
            push(start, i, TokenKind::Identifier);
        } else {
            // Operatory 1-3 znakowe: == ~= <= >= // .. ... << >>
            ++i;
            if (i < line.size()) {
                const char n = line[i];
                if ((n == '=' && (c == '=' || c == '~' || c == '<' || c == '>')) || (c == '/' && n == '/') ||
                    (c == '<' && n == '<') || (c == '>' && n == '>') || (c == '.' && n == '.')) {
                    ++i;
                    if (c == '.' && i < line.size() && line[i] == '.') ++i;
                }
            }
            push(start, i, TokenKind::Operator);
        }
    }
}

std::optional<SyntaxError> checkSyntax(std::string_view code) {
    lua_State* L = luaL_newstate();
    if (!L) return SyntaxError{0, "brak pamieci"};
    std::optional<SyntaxError> result;
    if (luaL_loadbuffer(L, code.data(), code.size(), "=kod") != LUA_OK) {
        // Komunikat: "kod:12: unexpected symbol near 'x'"
        std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "blad skladni";
        SyntaxError error;
        if (msg.rfind("kod:", 0) == 0) {
            char* end = nullptr;
            error.line = static_cast<int>(std::strtol(msg.c_str() + 4, &end, 10));
            if (end && *end == ':') msg = std::string(end + 1);
            if (!msg.empty() && msg.front() == ' ') msg.erase(0, 1);
        }
        error.message = std::move(msg);
        result = std::move(error);
    }
    lua_close(L);
    return result;
}

} // namespace kaput::scripting
