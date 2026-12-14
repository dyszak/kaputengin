#pragma once

// Shadery "powierzchniowe" materialow (docs/SHADERS.md). Uzytkownik pisze tylko:
//
//   uniform float Speed = 1.0;            // parametr -> pole w Wlasciwosciach, mat:setParam w Lua
//   uniform color Glow = color(1, 0.4, 0);
//   void surface(inout Surface s) { s.emissive = Glow * (sin(time * Speed) * 0.5 + 0.5); }
//   void vertex(inout Vertex v) { ... }   // opcjonalnie: deformacja w przestrzeni obiektu
//
// a generator wstawia ten kod do szablonu (wejscia wierzcholka, set 0 = frame, push constants,
// oswietlenie i mgla silnika), zamienia linie `uniform` na blok UBO set 1 (std140) i kompiluje.
// Numery linii w bledach odpowiadaja kodowi uzytkownika.

#include "kaput/shader/ShaderCompiler.h"

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace kaput::shader {

enum class ParamType { Float, Int, Bool, Vec2, Vec3, Vec4, Color, Texture };

inline constexpr int kMaxTextures = 8;          // tekstur (sampler2D) na material: set 1, binding 1..8
inline constexpr int kLoopBudget = 8192;        // iteracji petli na wywolanie shadera (ochrona przed TDR)

[[nodiscard]] const char* paramTypeName(ParamType type); // jak w kodzie: "float", "color"...
[[nodiscard]] int paramComponents(ParamType type);       // 1..4 (tekstura: 0 - nie ma jej w bloku UBO)

struct ParamInfo {
    std::string name;
    ParamType type = ParamType::Float;
    glm::vec4 defaultValue{0.0f};
    std::string defaultTexture; // sampler2D: sciezka z kodu ("" = biala tekstura)
    int binding = 0;            // sampler2D: binding w set 1 (1..kMaxTextures)
    std::string comment;     // komentarz z konca linii (podpowiedz w Wlasciwosciach)
    int line = 0;
    std::uint32_t offset = 0; // std140
};

struct SurfaceInfo {
    std::vector<ParamInfo> params;
    std::uint32_t uniformSize = 0; // rozmiar bloku parametrow (0 = brak parametrow)
    bool hasSurface = false;
    bool hasVertex = false;
    bool hasFragment = false;        // vec4 fragment(Surface s) - pelna kontrola koloru (bez oswietlenia silnika)
    int textureCount = 0;
    std::vector<CompileMessage> errors; // bledy w liniach `uniform`

    [[nodiscard]] const ParamInfo* find(std::string_view name) const;
};

[[nodiscard]] SurfaceInfo parseSurfaceShader(std::string_view source);
[[nodiscard]] std::string generateSurfaceShader(std::string_view source, const SurfaceInfo& info, Stage stage);
// Wariant klastrowy (1.8b): fragment cieniujacy piksele bufora widocznosci z tym materialem (wejscia Surface
// odtworzone z trojkata klastra; push constants = ClusterRenderer ResolvePush, set 1 jak wyzej).
[[nodiscard]] std::string generateClusterSurfaceShader(std::string_view source, const SurfaceInfo& info);

struct CompiledSurface {
    SurfaceInfo info;
    std::vector<std::uint32_t> vertex;
    std::vector<std::uint32_t> fragment;
    std::vector<std::uint32_t> clusterFragment; // wariant klastrowy; pusty: material z vertex() albo blad ponizej
    std::vector<CompileMessage> errors;
    std::vector<CompileMessage> clusterErrors;  // bledy wariantu klastrowego (blad szablonu - Party klasycznie)
    [[nodiscard]] bool ok() const { return errors.empty() && !vertex.empty() && !fragment.empty(); }
};

// Parsowanie + generowanie + kompilacja obu etapow (kilka-kilkanascie ms - wywoluj w tle).
[[nodiscard]] CompiledSurface compileSurfaceShader(std::string_view source);

// Wstawia licznik iteracji do warunkow petli for/while (kod uzytkownika; numery linii bez zmian).
[[nodiscard]] std::string guardLoops(std::string_view code);

// Dane bloku parametrow (std140): wartosci z `values` (po nazwie) albo domyslne z kodu.
// `overrides` (np. wartosci ustawione na Parcie) maja pierwszenstwo przed `values` (wartosci materialu).
[[nodiscard]] std::vector<std::byte> packParams(const SurfaceInfo& info, const std::map<std::string, glm::vec4>& values,
                                                const std::map<std::string, glm::vec4>* overrides = nullptr);

// Kod nowego materialu (szablon w edytorze).
[[nodiscard]] std::string_view defaultMaterialSource();

} // namespace kaput::shader
