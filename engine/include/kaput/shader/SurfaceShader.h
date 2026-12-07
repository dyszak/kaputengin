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

enum class ParamType { Float, Int, Bool, Vec2, Vec3, Vec4, Color };

[[nodiscard]] const char* paramTypeName(ParamType type); // jak w kodzie: "float", "color"...
[[nodiscard]] int paramComponents(ParamType type);       // 1..4

struct ParamInfo {
    std::string name;
    ParamType type = ParamType::Float;
    glm::vec4 defaultValue{0.0f};
    std::string comment;     // komentarz z konca linii (podpowiedz w Wlasciwosciach)
    int line = 0;
    std::uint32_t offset = 0; // std140
};

struct SurfaceInfo {
    std::vector<ParamInfo> params;
    std::uint32_t uniformSize = 0; // rozmiar bloku parametrow (0 = brak parametrow)
    bool hasSurface = false;
    bool hasVertex = false;
    std::vector<CompileMessage> errors; // bledy w liniach `uniform`

    [[nodiscard]] const ParamInfo* find(std::string_view name) const;
};

[[nodiscard]] SurfaceInfo parseSurfaceShader(std::string_view source);
[[nodiscard]] std::string generateSurfaceShader(std::string_view source, const SurfaceInfo& info, Stage stage);

struct CompiledSurface {
    SurfaceInfo info;
    std::vector<std::uint32_t> vertex;
    std::vector<std::uint32_t> fragment;
    std::vector<CompileMessage> errors;
    [[nodiscard]] bool ok() const { return errors.empty() && !vertex.empty() && !fragment.empty(); }
};

// Parsowanie + generowanie + kompilacja obu etapow (kilka-kilkanascie ms - wywoluj w tle).
[[nodiscard]] CompiledSurface compileSurfaceShader(std::string_view source);

// Dane bloku parametrow (std140): wartosci z `values` (po nazwie) albo domyslne z kodu.
[[nodiscard]] std::vector<std::byte> packParams(const SurfaceInfo& info, const std::map<std::string, glm::vec4>& values);

// Kod nowego materialu (szablon w edytorze).
[[nodiscard]] std::string_view defaultMaterialSource();

} // namespace kaput::shader
