#pragma once

// Leksyka Lua 5.4 dla narzedzi edytora (kolorowanie skladni, podpowiedzi) i szybkie sprawdzanie skladni.
// Bez stanu globalnego, bez GPU - testowane w tests/.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kaput::scripting {

enum class TokenKind : std::uint8_t {
    Whitespace,
    Identifier,
    Keyword,  // and, end, function, local, nil, true ...
    Number,
    String,   // "..." '...' [[...]] (takze niedomkniete)
    Comment,  // -- ... i --[[ ... ]]
    Operator, // + - * / == ~= .. # itd.
    Punct,    // ( ) { } [ ] , ; . :
};

struct Token {
    std::uint32_t begin = 0;  // offset w linii (bajty UTF-8)
    std::uint32_t length = 0;
    TokenKind kind = TokenKind::Whitespace;
};

// Stan przechodzacy miedzy liniami: otwarty dlugi komentarz / dlugi string ([[ ]], [==[ ]==]).
struct LexState {
    std::int16_t longLevel = -1; // -1 = brak; inaczej liczba znakow '=' w nawiasie
    bool longComment = false;

    friend bool operator==(const LexState&, const LexState&) = default;
};

// Dzieli jedna linie (bez '\n') na tokeny; aktualizuje stan dla nastepnej linii.
void tokenizeLine(std::string_view line, LexState& state, std::vector<Token>& out);

[[nodiscard]] bool isLuaKeyword(std::string_view word);

// GLSL (shadery materialow): te same rodzaje tokenow; Keyword = slowa kluczowe i typy (vec3, float...),
// String = linia preprocesora (#define...), komentarze // i /* */ (LexState.longComment miedzy liniami).
void tokenizeGlslLine(std::string_view line, LexState& state, std::vector<Token>& out);
[[nodiscard]] bool isGlslKeyword(std::string_view word);
[[nodiscard]] inline bool isIdentStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
[[nodiscard]] inline bool isIdentChar(char c) { return isIdentStart(c) || (c >= '0' && c <= '9'); }

struct SyntaxError {
    int line = 0; // 1..n
    std::string message;
};

// Kompiluje kod (bez wykonywania). nullopt = skladnia poprawna.
[[nodiscard]] std::optional<SyntaxError> checkSyntax(std::string_view code);

} // namespace kaput::scripting
