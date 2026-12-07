#include "kaput/shader/ShaderCompiler.h"

#include "embedded/frame.glsl.h"

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <SPIRV/GlslangToSpv.h>

#include <cctype>
#include <cstdlib>
#include <mutex>
#include <sstream>

namespace kaput::shader {
namespace {

void ensureInitialized() {
    static std::once_flag once;
    std::call_once(once, [] {
        glslang::InitializeProcess();
        std::atexit([] { glslang::FinalizeProcess(); });
    });
}

// Linie dziennika glslang: "ERROR: 0:12: 'foo' : undeclared identifier".
void parseLog(const char* log, std::vector<CompileMessage>& out) {
    std::istringstream in(log ? log : "");
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("ERROR: ", 0) != 0) continue;
        std::string_view rest = std::string_view(line).substr(7);
        if (rest.find("compilation errors") != std::string_view::npos ||
            rest.find("No code generated") != std::string_view::npos)
            continue;
        CompileMessage msg;
        // "<zrodlo>:<linia>: tresc"
        const std::size_t c1 = rest.find(':');
        if (c1 != std::string_view::npos) {
            std::size_t p = c1 + 1;
            int number = 0;
            bool digits = false;
            while (p < rest.size() && std::isdigit(static_cast<unsigned char>(rest[p]))) {
                number = number * 10 + (rest[p++] - '0');
                digits = true;
            }
            if (digits && p < rest.size() && rest[p] == ':') {
                msg.line = number;
                rest = rest.substr(p + 1);
            }
        }
        while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
        msg.message = std::string(rest);
        out.push_back(std::move(msg));
    }
}

} // namespace

std::string_view frameGlsl() { return kFrameGlsl; }

CompileResult compileGlsl(Stage stage, std::string_view source) {
    ensureInitialized();
    CompileResult result;
    const EShLanguage lang = stage == Stage::Vertex ? EShLangVertex : EShLangFragment;

    // Znaki spoza ASCII (np. polskie litery w komentarzach) -> spacje; dlugosc i linie bez zmian.
    std::string ascii(source);
    for (char& c : ascii)
        if (static_cast<unsigned char>(c) >= 0x80) c = ' ';

    glslang::TShader shader(lang);
    const char* text = ascii.data();
    const int length = static_cast<int>(ascii.size());
    shader.setStringsWithLengths(&text, &length, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_3);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_6);

    const auto messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 450, false, messages)) {
        parseLog(shader.getInfoLog(), result.errors);
        if (result.errors.empty()) result.errors.push_back({0, "blad kompilacji shadera"});
        return result;
    }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(messages)) {
        parseLog(program.getInfoLog(), result.errors);
        if (result.errors.empty()) result.errors.push_back({0, std::string("blad linkowania: ") + program.getInfoLog()});
        return result;
    }
    glslang::SpvOptions options;
    options.disableOptimizer = true;
    glslang::GlslangToSpv(*program.getIntermediate(lang), result.spirv, &options);
    if (result.spirv.empty()) result.errors.push_back({0, "brak SPIR-V"});
    return result;
}

} // namespace kaput::shader
