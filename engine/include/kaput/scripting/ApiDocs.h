#pragma once

// Baza wiedzy o Kaput Lua API: opis kazdej funkcji/pola (dokumentacja w edytorze) oraz analiza kodu dla
// podpowiedzi (autouzupelnianie, sygnatury, Ctrl+klik). Zrodlo prawdy dla dokumentacji w Kaput Studio -
// pelny opis tekstowy: docs/SCRIPTING.md, definicje typow dla VS Code: docs/api/kaput.lua.
// Test `apiDocs` sprawdza, ze wszystko, co tu opisane, istnieje w ScriptEngine (i odwrotnie dla modulow).

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kaput::scripting {

enum class ApiKind : unsigned char {
    Module,   // tabela z funkcjami (scene, input, math...)
    Function, // wywolanie przez kropke: scene.find(...)
    Method,   // wywolanie przez dwukropek: obj:destroy()
    Field,    // pole (obj.position)
    Constant, // stala (vec3.up, math.pi)
    Event,    // nazwa zdarzenia dla :on("...")
    Keyword,  // slowo kluczowe Lua (tylko w podpowiedziach)
};

struct ApiEntry {
    std::string_view owner;     // "" = globalne; inaczej typ: "scene", "Object", "vec3", "vec3lib"...
    std::string_view name;
    ApiKind kind = ApiKind::Function;
    std::string_view type;      // typ wartosci przy dostepie przez '.' (pola, moduly, np. "vec3lib" dla vec3)
    std::string_view returns;   // typ wyniku wywolania ("" = nic / nieznany)
    std::string_view signature; // np. "scene.find(path: string) -> Object?"
    std::string_view summary;   // jedno zdanie
    std::string_view details;   // dluzszy opis i przyklad (moze byc pusty)
};

// Grupa w dokumentacji (typ albo modul).
struct ApiType {
    std::string_view id;      // "Object", "vec3lib"...
    std::string_view title;   // "Obiekt (Part, Folder, Script)"
    std::string_view summary;
};

[[nodiscard]] std::span<const ApiEntry> apiEntries();
[[nodiscard]] std::span<const ApiType> apiTypes();
[[nodiscard]] const ApiType* findApiType(std::string_view id);
// Czlonek typu ("" = globalne). Dla ':' szuka metod, dla '.' pozostalych; sep = 0 - dowolny.
[[nodiscard]] const ApiEntry* findApiMember(std::string_view owner, std::string_view name, char sep = 0);
// Identyfikator wpisu do linkow: "scene.find", "Object:destroy", "vec3.up", "wait".
[[nodiscard]] std::string apiId(const ApiEntry& entry);
[[nodiscard]] const ApiEntry* findApi(std::string_view id);
// Czy funkcja przyjmuje argumenty (do wstawiania "()" przy podpowiedzi).
[[nodiscard]] bool apiHasParams(const ApiEntry& entry);

// ---- analiza kodu (tekst = caly dokument, pozycje = offsety bajtowe) ----

struct CompletionItem {
    std::string label;             // co wstawic
    ApiKind kind = ApiKind::Field;
    const ApiEntry* entry = nullptr; // nullptr = identyfikator z dokumentu
};

struct Completion {
    std::size_t replaceFrom = 0; // poczatek wpisanego prefiksu (podmieniany przy akceptacji)
    bool inString = false;       // podpowiedz wewnatrz "..." (nazwy zdarzen, klawiszy)
    std::vector<CompletionItem> items;
};

// Podpowiedzi dla kursora. explicitRequest = Ctrl+Spacja (pokaz takze przy pustym prefiksie).
[[nodiscard]] Completion completeAt(std::string_view text, std::size_t cursor, bool explicitRequest = false);

// Wpis API pod pozycja (Ctrl+klik, dymek po najechaniu): identyfikator albo nazwa zdarzenia w "...".
struct ApiSpan {
    const ApiEntry* entry = nullptr;
    std::size_t begin = 0, end = 0; // zakres slowa w tekscie
};
[[nodiscard]] std::optional<ApiSpan> resolveAt(std::string_view text, std::size_t offset);

// Funkcja, w ktorej nawiasach stoi kursor, i numer argumentu (od 0) - podpowiedz sygnatury.
struct CallInfo {
    const ApiEntry* entry = nullptr;
    int argument = 0;
};
[[nodiscard]] std::optional<CallInfo> callAt(std::string_view text, std::size_t cursor);

// Typ wyrazenia zaczynajacego sie w tekscie (np. "scene.find('a'):child('b')" -> "Object"); "" = nieznany.
// Uwzglednia zmienne lokalne zadeklarowane przed pozycja `at`.
[[nodiscard]] std::string expressionType(std::string_view text, std::string_view expression, std::size_t at);

// ---- shadery materialow (GLSL, docs/SHADERS.md) ----
// Wpisy dokumentacji shaderow (wlasciciele "glsl", "Surface", "Vertex", "frame") sa w apiEntries()/apiTypes()
// razem z Lua - panel dokumentacji pokazuje oba jezyki; podpowiedzi Lua ich nie widza.
[[nodiscard]] std::span<const ApiEntry> shaderApiEntries();
[[nodiscard]] std::span<const ApiType> shaderApiTypes();
[[nodiscard]] Completion completeShaderAt(std::string_view text, std::size_t cursor, bool explicitRequest = false);
[[nodiscard]] std::optional<ApiSpan> resolveShaderAt(std::string_view text, std::size_t offset);
[[nodiscard]] std::optional<CallInfo> callShaderAt(std::string_view text, std::size_t cursor);

} // namespace kaput::scripting
