#include "kaput/shader/SurfaceShader.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <set>

namespace kaput::shader {
namespace {

constexpr int kTemplateLine = 10000; // bledy w liniach >= tej wartosci pochodza z szablonu (main)

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

bool isIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool isIdent(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

bool isIdentifier(std::string_view s) {
    if (s.empty() || !isIdentStart(s.front())) return false;
    return std::all_of(s.begin(), s.end(), isIdent);
}

bool parseNumber(std::string_view s, float& out) {
    s = trim(s);
    if (s.empty()) return false;
    std::string tmp(s);
    if (!tmp.empty() && (tmp.back() == 'f' || tmp.back() == 'F')) tmp.pop_back();
    char* end = nullptr;
    out = std::strtof(tmp.c_str(), &end);
    return end && *end == '\0' && end != tmp.c_str();
}

struct TypeName {
    std::string_view name;
    ParamType type;
};
constexpr TypeName kTypes[] = {{"float", ParamType::Float}, {"int", ParamType::Int},   {"bool", ParamType::Bool},
                               {"vec2", ParamType::Vec2},   {"vec3", ParamType::Vec3}, {"vec4", ParamType::Vec4},
                               {"color", ParamType::Color}};

// Wartosc domyslna: liczba, true/false albo vecN(...)/color(...) (jeden argument = wszystkie skladowe).
bool parseDefault(ParamType type, std::string_view expr, glm::vec4& out, std::string& error) {
    expr = trim(expr);
    const int n = paramComponents(type);
    if (type == ParamType::Bool) {
        if (expr == "true" || expr == "1") out = glm::vec4(1.0f, 0, 0, 0);
        else if (expr == "false" || expr == "0") out = glm::vec4(0.0f);
        else return error = "oczekiwano true albo false", false;
        return true;
    }
    if (n == 1) {
        float v = 0.0f;
        if (!parseNumber(expr, v)) return error = "oczekiwano liczby", false;
        out = glm::vec4(type == ParamType::Int ? std::trunc(v) : v, 0, 0, 0);
        return true;
    }
    const std::size_t open = expr.find('(');
    if (open == std::string_view::npos || expr.back() != ')')
        return error = std::string("oczekiwano ") + paramTypeName(type) + "(...)", false;
    const std::string_view ctor = trim(expr.substr(0, open));
    if (ctor != paramTypeName(type) && !(type == ParamType::Color && ctor == "vec3"))
        return error = std::string("oczekiwano ") + paramTypeName(type) + "(...)", false;
    std::vector<float> values;
    std::string_view args = expr.substr(open + 1, expr.size() - open - 2);
    while (true) {
        const std::size_t comma = args.find(',');
        float v = 0.0f;
        if (!parseNumber(args.substr(0, comma), v)) return error = "argumenty musza byc liczbami", false;
        values.push_back(v);
        if (comma == std::string_view::npos) break;
        args.remove_prefix(comma + 1);
    }
    if (values.size() == 1) values.assign(static_cast<std::size_t>(n), values[0]);
    if (static_cast<int>(values.size()) != n)
        return error = std::string(paramTypeName(type)) + " ma " + std::to_string(n) + " skladowe", false;
    out = glm::vec4(0.0f);
    for (int i = 0; i < n; ++i) out[i] = values[static_cast<std::size_t>(i)];
    return true;
}

// Pozycja "void <name>(" (poczatek "void") albo npos.
std::size_t findFunction(std::string_view src, std::string_view name) {
    for (std::size_t at = src.find(name); at != std::string_view::npos; at = src.find(name, at + 1)) {
        if (at > 0 && isIdent(src[at - 1])) continue;
        std::size_t p = at + name.size();
        if (p < src.size() && isIdent(src[p])) continue;
        while (p < src.size() && std::isspace(static_cast<unsigned char>(src[p]))) ++p;
        if (p >= src.size() || src[p] != '(') continue;
        std::size_t q = at;
        while (q > 0 && std::isspace(static_cast<unsigned char>(src[q - 1]))) --q;
        if (q >= 4 && src.substr(q - 4, 4) == "void" && (q == 4 || !isIdent(src[q - 5]))) return q - 4;
    }
    return std::string_view::npos;
}

// Zastepuje definicje funkcji spacjami (z zachowaniem konca linii - numery linii sie nie zmieniaja).
void blankFunction(std::string& src, std::string_view name) {
    const std::size_t start = findFunction(src, name);
    if (start == std::string::npos) return;
    const std::size_t open = src.find('{', start);
    if (open == std::string::npos) return;
    int depth = 0;
    std::size_t end = open;
    for (; end < src.size(); ++end) {
        if (src[end] == '{') ++depth;
        else if (src[end] == '}' && --depth == 0) break;
    }
    if (end >= src.size()) return;
    for (std::size_t i = start; i <= end; ++i)
        if (src[i] != '\n') src[i] = ' ';
}

void blankLine(std::string& src, int line) {
    std::size_t pos = 0;
    for (int l = 1; l < line && pos != std::string::npos; ++l) {
        pos = src.find('\n', pos);
        if (pos != std::string::npos) ++pos;
    }
    if (pos == std::string::npos) return;
    for (std::size_t i = pos; i < src.size() && src[i] != '\n'; ++i) src[i] = ' ';
}

constexpr std::string_view kLibrary = R"GLSL(
// --- biblioteka Kaput dla shaderow (docs/SHADERS.md) ---
float time;      // sekundy od startu (frame.time.x)
float deltaTime; // czas klatki (frame.time.y)

float hash(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}
float noise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash(i), hash(i + vec3(1, 0, 0)), u.x),
                   mix(hash(i + vec3(0, 1, 0)), hash(i + vec3(1, 1, 0)), u.x), u.y),
               mix(mix(hash(i + vec3(0, 0, 1)), hash(i + vec3(1, 0, 1)), u.x),
                   mix(hash(i + vec3(0, 1, 1)), hash(i + vec3(1, 1, 1)), u.x), u.y), u.z);
}
float noise(vec2 p) { return noise(vec3(p, 0.0)); }
float fbm(vec3 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 5; ++i) {
        v += a * noise(p);
        p = p * 2.03 + vec3(17.1, 3.7, 9.2);
        a *= 0.5;
    }
    return v;
}
float remap(float v, float inMin, float inMax, float outMin, float outMax) {
    return outMin + (v - inMin) / (inMax - inMin) * (outMax - outMin);
}
vec3 hsv(float h, float s, float v) {
    vec3 k = clamp(abs(mod(h * 6.0 + vec3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0);
    return v * mix(vec3(1.0), k, s);
}

struct Surface {
    vec3 albedo;   // kolor bazowy (na starcie: kolor Partu)
    float alpha;   // przezroczystosc 0-1 (dziala, gdy material jest przezroczysty)
    vec3 emissive; // swiatlo wlasne - dodawane po oswietleniu
    vec3 normal;   // normalna w swiecie (znormalizowana)
    vec3 position; // pozycja wzgledem kamery/floating origin (dokladna)
    vec3 worldPos; // pozycja w swiecie (float - daleko od 0 traci dokladnosc)
    vec3 localPos; // pozycja w przestrzeni obiektu (-0.5..0.5)
    vec3 viewDir;  // kierunek od powierzchni do kamery
};
struct Vertex {
    vec3 position; // przestrzen obiektu (-0.5..0.5)
    vec3 normal;
};
)GLSL";

std::string commonHeader(const SurfaceInfo& info) {
    std::string out = "#version 450\n";
    out += frameGlsl();
    out += "\nlayout(push_constant) uniform Push {\n    mat4 model;\n    vec4 color;\n} pc;\n";
    if (!info.params.empty()) {
        out += "layout(set = 1, binding = 0, std140) uniform MaterialParams {\n";
        for (const ParamInfo& p : info.params) {
            const char* glslType = p.type == ParamType::Color ? "vec3" : paramTypeName(p.type);
            out += "    ";
            out += glslType;
            out += " " + p.name + ";\n";
        }
        out += "};\n";
    }
    out += kLibrary;
    return out;
}

std::string userCode(std::string_view source, const SurfaceInfo& info, std::string_view removeFunction) {
    std::string code(source);
    for (const ParamInfo& p : info.params) blankLine(code, p.line);
    blankFunction(code, removeFunction);
    return code;
}

} // namespace

const char* paramTypeName(ParamType type) {
    for (const TypeName& t : kTypes)
        if (t.type == type) return t.name.data();
    return "float";
}

int paramComponents(ParamType type) {
    switch (type) {
    case ParamType::Vec2: return 2;
    case ParamType::Vec3:
    case ParamType::Color: return 3;
    case ParamType::Vec4: return 4;
    default: return 1;
    }
}

const ParamInfo* SurfaceInfo::find(std::string_view name) const {
    for (const ParamInfo& p : params)
        if (p.name == name) return &p;
    return nullptr;
}

SurfaceInfo parseSurfaceShader(std::string_view source) {
    SurfaceInfo info;
    std::set<std::string, std::less<>> names;
    std::uint32_t offset = 0;
    int lineNo = 0;
    std::size_t pos = 0;
    while (pos <= source.size()) {
        std::size_t nl = source.find('\n', pos);
        if (nl == std::string_view::npos) nl = source.size();
        std::string_view line = source.substr(pos, nl - pos);
        ++lineNo;
        pos = nl + 1;

        std::string_view code = trim(line);
        if (code.rfind("uniform", 0) != 0 || code.size() < 8 || !std::isspace(static_cast<unsigned char>(code[7])))
            continue;
        std::string comment;
        if (const std::size_t c = code.find("//"); c != std::string_view::npos) {
            comment = std::string(trim(code.substr(c + 2)));
            code = trim(code.substr(0, c));
        }
        auto fail = [&](std::string message) { info.errors.push_back({lineNo, std::move(message)}); };
        if (code.empty() || code.back() != ';') {
            fail("brak ';' na koncu linii uniform");
            continue;
        }
        code = trim(code.substr(7, code.size() - 8)); // bez "uniform" i ";"
        std::string_view value;
        if (const std::size_t eq = code.find('='); eq != std::string_view::npos) {
            value = trim(code.substr(eq + 1));
            code = trim(code.substr(0, eq));
        }
        const std::size_t space = code.find_first_of(" \t");
        if (space == std::string_view::npos) {
            fail("oczekiwano: uniform <typ> <nazwa> = <wartosc>;");
            continue;
        }
        const std::string_view typeName = trim(code.substr(0, space));
        const std::string_view name = trim(code.substr(space));
        const TypeName* type = nullptr;
        for (const TypeName& t : kTypes)
            if (t.name == typeName) type = &t;
        if (!type) {
            fail("nieobslugiwany typ parametru '" + std::string(typeName) +
                 "' (float, int, bool, vec2, vec3, vec4, color)");
            continue;
        }
        if (!isIdentifier(name)) {
            fail("niepoprawna nazwa parametru '" + std::string(name) + "' (jeden parametr na linie)");
            continue;
        }
        if (names.contains(name)) {
            fail("parametr '" + std::string(name) + "' juz istnieje");
            continue;
        }
        ParamInfo p;
        p.name = std::string(name);
        p.type = type->type;
        p.comment = std::move(comment);
        p.line = lineNo;
        if (p.type == ParamType::Color) p.defaultValue = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f);
        if (!value.empty()) {
            std::string error;
            if (!parseDefault(p.type, value, p.defaultValue, error)) {
                fail("parametr '" + p.name + "': " + error);
                continue;
            }
        }
        // std140: skalary 4 B, vec2 8 B, vec3/vec4 wyrownane do 16 B
        const int n = paramComponents(p.type);
        const std::uint32_t align = n == 1 ? 4u : n == 2 ? 8u : 16u;
        offset = (offset + align - 1) / align * align;
        p.offset = offset;
        offset += static_cast<std::uint32_t>(n) * 4u;
        names.insert(p.name);
        info.params.push_back(std::move(p));
    }
    info.uniformSize = info.params.empty() ? 0u : (offset + 15u) / 16u * 16u;
    info.hasSurface = findFunction(source, "surface") != std::string_view::npos;
    info.hasVertex = findFunction(source, "vertex") != std::string_view::npos;
    return info;
}

std::string generateSurfaceShader(std::string_view source, const SurfaceInfo& info, Stage stage) {
    std::string out = commonHeader(info);
    if (stage == Stage::Vertex) {
        out += "layout(location = 0) in vec3 aPosition;\n"
               "layout(location = 1) in vec3 aNormal;\n"
               "layout(location = 0) out vec3 vPos;\n"
               "layout(location = 1) out vec3 vNormal;\n"
               "layout(location = 2) out vec3 vLocal;\n"
               "#define KAPUT_VERTEX 1\n";
        if (info.hasVertex) {
            out += "#line 1\n";
            out += userCode(source, info, "surface");
            out += "\n";
        }
        out += "#line " + std::to_string(kTemplateLine) + "\n";
        out += "void main() {\n"
               "    time = frame.time.x;\n"
               "    deltaTime = frame.time.y;\n"
               "    Vertex v;\n"
               "    v.position = aPosition;\n"
               "    v.normal = aNormal;\n";
        if (info.hasVertex) out += "    vertex(v);\n";
        out += "    vec4 p = pc.model * vec4(v.position, 1.0);\n"
               "    vPos = p.xyz;\n"
               "    vLocal = v.position;\n"
               "    vNormal = transpose(inverse(mat3(pc.model))) * v.normal;\n"
               "    gl_Position = frame.viewProj * p;\n"
               "}\n";
    } else {
        out += "layout(location = 0) in vec3 vPos;\n"
               "layout(location = 1) in vec3 vNormal;\n"
               "layout(location = 2) in vec3 vLocal;\n"
               "layout(location = 0) out vec4 outColor;\n"
               "#define KAPUT_FRAGMENT 1\n"
               "#line 1\n";
        out += userCode(source, info, "vertex");
        out += "\n#line " + std::to_string(kTemplateLine) + "\n";
        out += "void main() {\n"
               "    time = frame.time.x;\n"
               "    deltaTime = frame.time.y;\n"
               "    Surface s;\n"
               "    s.albedo = pc.color.rgb;\n"
               "    s.alpha = 1.0;\n"
               "    s.emissive = vec3(0.0);\n"
               "    s.normal = normalize(vNormal);\n"
               "    s.position = vPos;\n"
               "    s.worldPos = vPos + frame.origin.xyz;\n"
               "    s.localPos = vLocal;\n"
               "    s.viewDir = normalize(frame.cameraPos.xyz - vPos);\n"
               "    surface(s);\n"
               "    vec3 c = applyLighting(s.albedo, s.normal) + s.emissive;\n"
               "    outColor = vec4(applyFog(c, vPos), clamp(s.alpha, 0.0, 1.0));\n"
               "}\n";
    }
    return out;
}

CompiledSurface compileSurfaceShader(std::string_view source) {
    CompiledSurface result;
    result.info = parseSurfaceShader(source);
    if (!result.info.errors.empty()) {
        result.errors = result.info.errors;
        return result;
    }
    if (!result.info.hasSurface) {
        result.errors.push_back({1, "brak funkcji: void surface(inout Surface s) { ... }"});
        return result;
    }
    auto collect = [&](CompileResult r, std::vector<std::uint32_t>& out) {
        for (CompileMessage& m : r.errors) {
            if (m.line >= kTemplateLine) m.line = 0; // blad poza kodem uzytkownika (np. zla sygnatura)
            result.errors.push_back(std::move(m));
        }
        out = std::move(r.spirv);
    };
    collect(compileGlsl(Stage::Fragment, generateSurfaceShader(source, result.info, Stage::Fragment)), result.fragment);
    if (result.errors.empty())
        collect(compileGlsl(Stage::Vertex, generateSurfaceShader(source, result.info, Stage::Vertex)), result.vertex);
    return result;
}

std::vector<std::byte> packParams(const SurfaceInfo& info, const std::map<std::string, glm::vec4>& values) {
    std::vector<std::byte> data(info.uniformSize);
    for (const ParamInfo& p : info.params) {
        const auto it = values.find(p.name);
        const glm::vec4 v = it != values.end() ? it->second : p.defaultValue;
        std::byte* dst = data.data() + p.offset;
        if (p.type == ParamType::Int || p.type == ParamType::Bool) {
            const auto i = static_cast<std::int32_t>(p.type == ParamType::Bool ? (v.x != 0.0f ? 1 : 0) : std::lround(v.x));
            std::memcpy(dst, &i, sizeof(i));
        } else {
            std::memcpy(dst, &v.x, static_cast<std::size_t>(paramComponents(p.type)) * sizeof(float));
        }
    }
    return data;
}

std::string_view defaultMaterialSource() {
    return R"GLSL(// Material: funkcja surface() ustala wyglad powierzchni, silnik doklada oswietlenie i mgle.
// Parametry (uniform) to pola w panelu Wlasciwosci; z Lua: material:setParam("Speed", 2)
// Dokumentacja: F1 albo Ctrl+klik na nazwie (Surface, time, noise...).
uniform float Speed = 1.0;                    // szybkosc animacji
uniform color Glow = color(1.0, 0.45, 0.1);   // kolor swiecenia

void surface(inout Surface s) {
    float wave = sin(s.localPos.y * 6.0 - time * Speed * 3.0) * 0.5 + 0.5;
    s.emissive = Glow * wave;
}
)GLSL";
}

} // namespace kaput::shader
