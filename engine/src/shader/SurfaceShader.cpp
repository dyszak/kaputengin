#include "kaput/shader/SurfaceShader.h"

#include "embedded/cluster.glsl.h"
#include "embedded/cluster_pixel.glsl.h"
#include "embedded/cluster_resolve.glsl.h"
#include "embedded/cluster_wind.glsl.h"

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
                               {"color", ParamType::Color}, {"sampler2D", ParamType::Texture}};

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

// Pozycja "<ret> <name>(" (poczatek typu zwracanego) albo npos.
std::size_t findFunction(std::string_view src, std::string_view name, std::string_view ret = "void") {
    for (std::size_t at = src.find(name); at != std::string_view::npos; at = src.find(name, at + 1)) {
        if (at > 0 && isIdent(src[at - 1])) continue;
        std::size_t p = at + name.size();
        if (p < src.size() && isIdent(src[p])) continue;
        while (p < src.size() && std::isspace(static_cast<unsigned char>(src[p]))) ++p;
        if (p >= src.size() || src[p] != '(') continue;
        std::size_t q = at;
        while (q > 0 && std::isspace(static_cast<unsigned char>(src[q - 1]))) --q;
        const std::size_t n = ret.size();
        if (q >= n && src.substr(q - n, n) == ret && (q == n || !isIdent(src[q - n - 1]))) return q - n;
    }
    return std::string_view::npos;
}

// Zastepuje definicje funkcji spacjami (z zachowaniem konca linii - numery linii sie nie zmieniaja).
void blankFunction(std::string& src, std::string_view name, std::string_view ret = "void") {
    const std::size_t start = findFunction(src, name, ret);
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

// Licznik petli: warunki for/while w kodzie uzytkownika dostaja "&& kaputLoop()" - petla bez konca
// konczy sie po KAPUT_LOOP_BUDGET iteracjach zamiast zawiesic GPU (TDR).
int kaputLoopBudget = KAPUT_LOOP_BUDGET;
bool kaputLoop() { return --kaputLoopBudget >= 0; }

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

// Tekstura rzutowana z trzech osi (bez UV): dobra na Party o dowolnym rozmiarze. p = pozycja, n = normalna.
vec4 triplanar(sampler2D tex, vec3 p, vec3 n) {
    vec3 w = pow(abs(n), vec3(4.0));
    w /= (w.x + w.y + w.z);
    return texture(tex, p.zy) * w.x + texture(tex, p.xz) * w.y + texture(tex, p.xy) * w.z;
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
    vec2 uv;       // wspolrzedne tekstury (0..1 na scianie prymitywu)
    vec2 tiledUv;  // UV w metrach: rzut na sciane Partu z jego rozmiarem - tekstura sie powtarza, nie rozciaga
    vec3 size;     // rozmiar Partu w metrach
    vec3 localNormal; // normalna w przestrzeni obiektu
    float roughness; // chropowatosc 0 (lustro) - 1 (mat), domyslnie 0.8
    float metallic;  // 0 = dielektryk (plastik, drewno), 1 = metal (kolor odbicia = albedo)
};
struct Vertex {
    vec3 position; // przestrzen obiektu (-0.5..0.5)
    vec3 normal;
    vec2 uv;
};
)GLSL";

// Tylko w shaderze fragmentow (pochodne ekranowe): normalne z map wysokosci i map normalnych, bez tangentow.
// Wywoluj poza if-ami zaleznymi od piksela (pochodne wymagaja jednolitego przeplywu sterowania).
constexpr std::string_view kFragmentLibrary = R"GLSL(
// Normalna z wysokosci (m) liczonej w pikselu, np. z jasnosci tekstury albo szumu (bump mapping).
vec3 bumpNormal(vec3 normal, vec3 position, float height) {
    vec3 dpdx = dFdx(position), dpdy = dFdy(position);
    float dhdx = dFdx(height), dhdy = dFdy(height);
    vec3 r1 = cross(dpdy, normal), r2 = cross(normal, dpdx);
    float det = dot(dpdx, r1);
    vec3 grad = sign(det) * (dhdx * r1 + dhdy * r2);
    return normalize(abs(det) * normal - grad);
}
// Normalna z mapy normalnych (przestrzen stycznej, xyz w -1..1) - baza styczna z pochodnych pozycji i UV.
vec3 perturbNormal(vec3 normal, vec3 position, vec2 uv, vec3 tangentNormal) {
    vec3 dp1 = dFdx(position), dp2 = dFdy(position);
    vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, normal), dp1perp = cross(normal, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float scale = inversesqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    return normalize(mat3(t * scale, b * scale, normal) * tangentNormal);
}
// Mapa normalnych (tekstura RGB jak z Blendera/Substance, OpenGL: zielony = w gore). strength 0 = plasko.
// Brak tekstury (biala 1x1) = bez zmian.
vec3 normalMap(sampler2D tex, vec2 uv, vec3 normal, vec3 position, float strength) {
    vec3 m = texture(tex, uv).rgb;
    if (all(greaterThan(m, vec3(0.99)))) return normal;
    m = m * 2.0 - 1.0;
    m.xy *= strength;
    return perturbNormal(normal, position, uv, normalize(m));
}
)GLSL";

std::string commonHeader(const SurfaceInfo& info, bool cluster = false) {
    std::string out = "#version 450\n";
    if (cluster)
        out += "#extension GL_EXT_buffer_reference : require\n#extension GL_EXT_buffer_reference_uvec2 : require\n";
    out += "#define KAPUT_LOOP_BUDGET " + std::to_string(kLoopBudget) + "\n";
    out += frameGlsl();
    if (cluster) { // push constants cieniowania z bufora widocznosci (ClusterRenderer: ResolvePush)
        out += "\n";
        out += kClusterGlsl;
        out += "\n";
        out += kClusterResolveGlsl;
        out += "\n";
    } else {
        out += "\nlayout(push_constant) uniform Push {\n    mat4 model;\n    vec4 color;\n} pc;\n";
    }
    auto members = [&](const char* indent) {
        std::string m;
        for (const ParamInfo& p : info.params) {
            if (p.type == ParamType::Texture) continue;
            m += indent;
            m += p.type == ParamType::Color ? "vec3" : paramTypeName(p.type);
            m += " " + p.name + ";\n";
        }
        return m;
    };
    if (!info.params.empty() && !cluster) {
        out += "layout(set = 1, binding = 0, std140) uniform MaterialParams {\n";
        out += members("    ");
        out += "};\n";
    } else if (info.uniformSize > 0) {
        // Wariant klastrowy (1.8d): parametry jako zmienne globalne, w main() z bloku instancji (wartosci tylko
        // dla Partu) albo z bloku materialu - ten sam uklad std140 (struktura).
        out += "struct KaputParams {\n" + members("    ") + "};\n";
        out += "layout(set = 1, binding = 0, std140) uniform MaterialParams { KaputParams kaputMaterialParams; };\n";
        out += "layout(buffer_reference, std140, buffer_reference_align = 16) readonly buffer KaputParamBlock "
               "{ KaputParams p; };\n";
        out += members("");
    }
    for (const ParamInfo& p : info.params)
        if (p.type == ParamType::Texture)
            out += "layout(set = 1, binding = " + std::to_string(p.binding) + ") uniform sampler2D " + p.name + ";\n";
    out += kLibrary;
    return out;
}

// Kod uzytkownika dla jednego etapu: bez linii uniform, bez funkcji drugiego etapu, z licznikiem petli.
std::string userCode(std::string_view source, const SurfaceInfo& info, Stage stage) {
    std::string code(source);
    for (const ParamInfo& p : info.params) blankLine(code, p.line);
    if (stage == Stage::Vertex) {
        blankFunction(code, "surface");
        blankFunction(code, "fragment", "vec4");
    } else {
        blankFunction(code, "vertex");
    }
    return guardLoops(code);
}

// Indeks pasujacego nawiasu zamykajacego (pomija komentarze) albo npos.
std::size_t matchParen(std::string_view s, std::size_t open) {
    int depth = 0;
    for (std::size_t i = open; i < s.size(); ++i) {
        if (s.compare(i, 2, "//") == 0) {
            i = s.find('\n', i);
            if (i == std::string_view::npos) return i;
        } else if (s.compare(i, 2, "/*") == 0) {
            i = s.find("*/", i + 2);
            if (i == std::string_view::npos) return i;
            ++i;
        } else if (s[i] == '(') {
            ++depth;
        } else if (s[i] == ')' && --depth == 0) {
            return i;
        }
    }
    return std::string_view::npos;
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
    case ParamType::Texture: return 0;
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
                 "' (float, int, bool, vec2, vec3, vec4, color, sampler2D)");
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
        if (p.type == ParamType::Texture) {
            // uniform sampler2D Nazwa = "assets/textures/plik.png";
            if (!value.empty()) {
                if (value.size() < 2 || value.front() != '"' || value.back() != '"') {
                    fail("parametr '" + p.name + "': oczekiwano sciezki w cudzyslowie, np. \"assets/textures/cegla.png\"");
                    continue;
                }
                p.defaultTexture = std::string(value.substr(1, value.size() - 2));
            }
            if (info.textureCount >= kMaxTextures) {
                fail("za duzo tekstur (najwyzej " + std::to_string(kMaxTextures) + " na material)");
                continue;
            }
            p.binding = 1 + info.textureCount++;
            names.insert(p.name);
            info.params.push_back(std::move(p));
            continue;
        }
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
    info.hasFragment = findFunction(source, "fragment", "vec4") != std::string_view::npos;
    return info;
}

std::string guardLoops(std::string_view code) {
    std::string out;
    out.reserve(code.size() + 64);
    std::size_t i = 0;
    while (i < code.size()) {
        if (code.compare(i, 2, "//") == 0) { // komentarz do konca linii
            const std::size_t end = std::min(code.find('\n', i), code.size());
            out.append(code.substr(i, end - i));
            i = end;
            continue;
        }
        if (code.compare(i, 2, "/*") == 0) {
            const std::size_t close = code.find("*/", i + 2);
            const std::size_t end = close == std::string_view::npos ? code.size() : close + 2;
            out.append(code.substr(i, end - i));
            i = end;
            continue;
        }
        if (!isIdentStart(code[i])) {
            out += code[i++];
            continue;
        }
        std::size_t j = i;
        while (j < code.size() && isIdent(code[j])) ++j;
        const std::string_view word = code.substr(i, j - i);
        out.append(word);
        const bool isFor = word == "for", isWhile = word == "while";
        std::size_t k = j;
        while (k < code.size() && std::isspace(static_cast<unsigned char>(code[k]))) ++k;
        const std::size_t close = (isFor || isWhile) && k < code.size() && code[k] == '(' ? matchParen(code, k)
                                                                                          : std::string_view::npos;
        if (close == std::string_view::npos) {
            i = j;
            continue;
        }
        out.append(code.substr(j, k + 1 - j)); // odstep i '('
        const std::string_view inner = code.substr(k + 1, close - k - 1);
        if (isWhile) {
            out += "(";
            out.append(inner);
            out += ") && kaputLoop()";
        } else {
            // for (init; warunek; krok) - podmieniamy tylko warunek (srednik na najwyzszym poziomie nawiasow)
            std::size_t s1 = std::string_view::npos, s2 = std::string_view::npos;
            int depth = 0;
            for (std::size_t c = 0; c < inner.size(); ++c) {
                if (inner[c] == '(') ++depth;
                else if (inner[c] == ')') --depth;
                else if (inner[c] == ';' && depth == 0) {
                    if (s1 == std::string_view::npos) s1 = c;
                    else if (s2 == std::string_view::npos) s2 = c;
                }
            }
            if (s2 == std::string_view::npos) {
                out.append(inner); // niepoprawne for - niech kompilator zglosi blad
            } else {
                const std::string_view cond = inner.substr(s1 + 1, s2 - s1 - 1);
                out.append(inner.substr(0, s1 + 1));
                if (trim(cond).empty()) out += " kaputLoop()";
                else {
                    out += "(";
                    out.append(cond);
                    out += ") && kaputLoop()";
                }
                out.append(inner.substr(s2));
            }
        }
        out += ")";
        i = close + 1;
    }
    return out;
}

std::string generateSurfaceShader(std::string_view source, const SurfaceInfo& info, Stage stage) {
    std::string out = commonHeader(info);
    if (stage == Stage::Vertex) {
        out += "layout(location = 0) in vec3 aPosition;\n"
               "layout(location = 1) in vec3 aNormal;\n"
               "layout(location = 2) in vec2 aUv;\n"
               "layout(location = 0) out vec3 vPos;\n"
               "layout(location = 1) out vec3 vNormal;\n"
               "layout(location = 2) out vec3 vLocal;\n"
               "layout(location = 3) out vec2 vUv;\n"
               "layout(location = 4) out vec3 vLocalNormal;\n"
               "#define KAPUT_VERTEX 1\n";
        if (info.hasVertex) {
            out += "#line 1\n";
            out += userCode(source, info, Stage::Vertex);
            out += "\n";
        }
        out += "#line " + std::to_string(kTemplateLine) + "\n";
        out += "void main() {\n"
               "    time = frame.time.x;\n"
               "    deltaTime = frame.time.y;\n"
               "    Vertex v;\n"
               "    v.position = aPosition;\n"
               "    v.normal = aNormal;\n"
               "    v.uv = aUv;\n";
        if (info.hasVertex) out += "    vertex(v);\n";
        out += "    vec4 p = pc.model * vec4(v.position, 1.0);\n"
               "    vPos = p.xyz;\n"
               "    vLocal = v.position;\n"
               "    vUv = v.uv;\n"
               "    vLocalNormal = v.normal;\n"
               "    vNormal = transpose(inverse(mat3(pc.model))) * v.normal;\n"
               "    gl_Position = frame.viewProj * p;\n"
               "}\n";
    } else {
        out += "layout(location = 0) in vec3 vPos;\n"
               "layout(location = 1) in vec3 vNormal;\n"
               "layout(location = 2) in vec3 vLocal;\n"
               "layout(location = 3) in vec2 vUv;\n"
               "layout(location = 4) in vec3 vLocalNormal;\n"
               "layout(location = 0) out vec4 outColor;\n"
               "#define KAPUT_FRAGMENT 1\n";
        out += kFragmentLibrary;
        out += "#line 1\n";
        out += userCode(source, info, Stage::Fragment);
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
               "    s.uv = vUv;\n"
               "    s.size = vec3(length(pc.model[0].xyz), length(pc.model[1].xyz), length(pc.model[2].xyz));\n"
               "    s.localNormal = normalize(vLocalNormal);\n"
               "    s.roughness = 0.8;\n"
               "    s.metallic = 0.0;\n"
               "    {\n"
               "        vec3 p = vLocal * s.size;\n"
               "        vec3 n = abs(s.localNormal);\n"
               "        s.tiledUv = (n.x > n.y && n.x > n.z) ? p.zy : (n.y > n.z ? p.xz : p.xy);\n"
               "    }\n";
        if (info.hasSurface) out += "    surface(s);\n";
        if (info.hasFragment) {
            out += "    vec4 result = fragment(s);\n"
                   "    outColor = kaputOutput(result.rgb, clamp(result.a, 0.0, 1.0));\n";
        } else {
            out += "    vec3 c = shade(s.albedo, s.normal, vPos, s.roughness, s.metallic) + s.emissive;\n"
                   "    outColor = kaputOutput(applyFog(c, vPos), clamp(s.alpha, 0.0, 1.0));\n";
        }
        out += "}\n";
    }
    return out;
}

std::string generateClusterSurfaceShader(std::string_view source, const SurfaceInfo& info) {
    std::string out = commonHeader(info, true);
    out += "layout(location = 0) out vec4 outColor;\n"
           "#define KAPUT_FRAGMENT 1\n"
           "#define KAPUT_CLUSTER 1\n";
    out += kFragmentLibrary;
    out += kClusterWindGlsl;
    out += kClusterPixelGlsl;
    out += "#line 1\n";
    out += userCode(source, info, Stage::Fragment);
    out += "\n#line " + std::to_string(kTemplateLine) + "\n";
    // Jak main() wariantu siatki, ale wejscia z piksela bufora widocznosci; tylko piksele tego materialu.
    out += "void main() {\n"
           "    ClusterPixel px;\n"
           "    if (!clusterResolvePixel(px) || clusterMaterial(px.inst) != pc.material.x) discard;\n";
    if (info.uniformSize > 0) {
        out += "    {\n"
               "        uint block = clusterParamBlock(ClusterInstanceExtras(pc.groups).inst[px.entry.x & kClusterInstanceMask]);\n"
               "        KaputParams kp = block == 0u ? kaputMaterialParams\n"
               "            : KaputParamBlock(clusterAddressOffset(pc.paramBlocks, (block - 1u) * kClusterParamBlockSize)).p;\n";
        for (const ParamInfo& p : info.params)
            if (p.type != ParamType::Texture) out += "        " + p.name + " = kp." + p.name + ";\n";
        out += "    }\n";
    }
    out += "    time = frame.time.x;\n"
           "    deltaTime = frame.time.y;\n"
           "    Surface s;\n"
           "    s.albedo = px.inst.params.xyz;\n"
           "    s.alpha = 1.0;\n"
           "    s.emissive = vec3(0.0);\n"
           "    s.normal = px.normal;\n"
           "    s.position = px.pos;\n"
           "    s.worldPos = px.pos + frame.origin.xyz;\n"
           "    s.localPos = px.local;\n"
           "    s.viewDir = normalize(frame.cameraPos.xyz - px.pos);\n"
           "    s.uv = px.uv;\n"
           "    s.size = clusterScale(px.inst);\n"
           "    s.localNormal = px.localNormal;\n"
           "    s.roughness = 0.8;\n"
           "    s.metallic = 0.0;\n"
           "    {\n"
           "        vec3 p = px.local * s.size;\n"
           "        vec3 n = abs(s.localNormal);\n"
           "        s.tiledUv = (n.x > n.y && n.x > n.z) ? p.zy : (n.y > n.z ? p.xz : p.xy);\n"
           "    }\n";
    if (info.hasSurface) out += "    surface(s);\n";
    if (info.hasFragment) {
        out += "    vec4 result = fragment(s);\n"
               "    outColor = kaputOutput(result.rgb, 1.0);\n";
    } else {
        out += "    vec3 c = shade(s.albedo, s.normal, px.pos, s.roughness, s.metallic) + s.emissive;\n"
               "    outColor = kaputOutput(applyFog(c, px.pos), 1.0);\n";
    }
    out += "    gl_FragDepth = px.depth;\n}\n";
    return out;
}

CompiledSurface compileSurfaceShader(std::string_view source) {
    CompiledSurface result;
    result.info = parseSurfaceShader(source);
    if (!result.info.errors.empty()) {
        result.errors = result.info.errors;
        return result;
    }
    if (!result.info.hasSurface && !result.info.hasFragment) {
        result.errors.push_back({1, "brak funkcji: void surface(inout Surface s) { ... } (albo vec4 fragment(Surface s))"});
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
    // Wariant klastrowy (bez deformacji wierzcholkow - rasteryzacja klastrow nie wykonuje vertex()). Blad tutaj
    // nie blokuje materialu: Party z nim zostaja rysowane klasycznie.
    if (result.errors.empty() && !result.info.hasVertex) {
        CompileResult cluster = compileGlsl(Stage::Fragment, generateClusterSurfaceShader(source, result.info));
        if (cluster.errors.empty())
            result.clusterFragment = std::move(cluster.spirv);
        else
            result.clusterErrors = std::move(cluster.errors);
    }
    return result;
}

std::vector<std::byte> packParams(const SurfaceInfo& info, const std::map<std::string, glm::vec4>& values,
                                  const std::map<std::string, glm::vec4>* overrides) {
    std::vector<std::byte> data(info.uniformSize);
    for (const ParamInfo& p : info.params) {
        if (p.type == ParamType::Texture) continue;
        glm::vec4 v = p.defaultValue;
        if (const auto it = values.find(p.name); it != values.end()) v = it->second;
        if (overrides)
            if (const auto it = overrides->find(p.name); it != overrides->end()) v = it->second;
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
