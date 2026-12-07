#pragma once

// Kompilacja GLSL -> SPIR-V w locie (glslang). Uzywana dla wlasnych shaderow uzytkownika (materialy,
// docs/SHADERS.md); shadery silnika sa kompilowane przy budowaniu. Bez Vulkan - testowalne w tests/.
// Bezpieczne wielowatkowo (kompilacja w JobSystem).

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kaput::shader {

enum class Stage { Vertex, Fragment };

struct CompileMessage {
    int line = 0; // 1..n w kodzie uzytkownika; 0 = bez numeru linii
    std::string message;
};

struct CompileResult {
    std::vector<std::uint32_t> spirv;
    std::vector<CompileMessage> errors;
    [[nodiscard]] bool ok() const { return errors.empty() && !spirv.empty(); }
};

// GLSL 450 dla Vulkan 1.3. Bez #include - wspolne pliki wstawia generator (SurfaceShader).
[[nodiscard]] CompileResult compileGlsl(Stage stage, std::string_view source);

// Wspolny plik shaderow silnika (shaders/common/frame.glsl) - set 0, oswietlenie, mgla.
[[nodiscard]] std::string_view frameGlsl();

} // namespace kaput::shader
