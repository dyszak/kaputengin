#include "kaput/scripting/ScriptEngine.h"

#include "kaput/core/Log.h"
#include "kaput/physics/PhysicsWorld.h"
#include "kaput/shader/SurfaceShader.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

// Lua jest kompilowana jako C++ (zob. cmake/Dependencies.cmake) - bez extern "C".
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

namespace kaput::scripting {

using scene::Entity;
using Clock = std::chrono::steady_clock;

namespace {

// Nazwy metatablic (rejestr Lua).
constexpr const char* kVec3 = "kaput.vec3";
constexpr const char* kQuat = "kaput.quat";
constexpr const char* kColor = "kaput.color";
constexpr const char* kObject = "kaput.Object";
constexpr const char* kAttrs = "kaput.attrs";
constexpr const char* kConnection = "kaput.Connection";
constexpr const char* kPlayer = "kaput.player";

constexpr auto kTimeBudget = std::chrono::seconds(1);
constexpr double kDefaultRayDistance = 1000.0;

struct WaitingThread {
    int ref;
    double wakeTime;
    double startTime;
};

enum class EventKind : std::uint8_t { Update, Touch, TouchEnd, Destroy, Timer };

struct Connection {
    int id = 0;
    int fnRef = LUA_NOREF;
    bool active = true;
    EventKind kind = EventKind::Update;
    std::uint64_t target = 0; // UUID obiektu (Touch, TouchEnd, Destroy)
    double next = 0.0;        // Timer: czas nastepnego wywolania
    double interval = 0.0;    // Timer: 0 = jednorazowy (delay)
};

} // namespace

struct ScriptEngine::Impl {
    scene::Scene& scene;
    lua_State* L = nullptr;
    double time = 0.0;
    double dt = 0.0;
    std::uint64_t frame = 0;
    std::vector<WaitingThread> waiting;
    std::vector<Connection> connections;
    int nextConnectionId = 1;
    int timeTableRef = LUA_NOREF;
    physics::PhysicsWorld* physics = nullptr;
    UUID playerObject{0};
    UUID playerBody{0};
    InputQuery input;
    ScriptStats stats;
    std::string lastError;
    Clock::time_point deadline{};

    explicit Impl(scene::Scene& s) : scene(s) {}

    // Wznawia watek; zwraca false przy bledzie. Watek jest trzymany w rejestrze pod `ref`.
    bool resume(lua_State* co, int ref, int nargs, lua_State* from);
    // Uruchamia funkcje ze szczytu stosu L (z nargs argumentami nad nia) w nowym watku.
    bool spawn(lua_State* from, int nargs);

    Connection* findConnection(int id) {
        for (Connection& c : connections)
            if (c.id == id && c.active) return &c;
        return nullptr;
    }
    void deactivate(Connection& c) {
        if (!c.active) return;
        c.active = false;
        luaL_unref(L, LUA_REGISTRYINDEX, c.fnRef);
        c.fnRef = LUA_NOREF;
    }
};

namespace {

ScriptEngine::Impl& impl(lua_State* L) { return **static_cast<ScriptEngine::Impl**>(lua_getextraspace(L)); }

std::string formatNumber(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4g", v);
    return buf;
}

// =============================================================================
// vec3
// =============================================================================

void pushVec3(lua_State* L, const glm::dvec3& v) {
    auto* p = static_cast<glm::dvec3*>(lua_newuserdatauv(L, sizeof(glm::dvec3), 0));
    *p = v;
    luaL_setmetatable(L, kVec3);
}
glm::dvec3* testVec3(lua_State* L, int idx) { return static_cast<glm::dvec3*>(luaL_testudata(L, idx, kVec3)); }
glm::dvec3 checkVec3(lua_State* L, int idx) { return *static_cast<glm::dvec3*>(luaL_checkudata(L, idx, kVec3)); }

glm::dvec3 safeNormalize(const glm::dvec3& v) {
    const double len = glm::length(v);
    return len > 1e-12 ? v / len : glm::dvec3(0.0);
}

int vecCall(lua_State* L) { // vec3(x, y, z) / vec3(s) / vec3()
    if (lua_gettop(L) == 2) {
        const double s = luaL_checknumber(L, 2);
        pushVec3(L, glm::dvec3(s));
    } else {
        pushVec3(L, {luaL_optnumber(L, 2, 0.0), luaL_optnumber(L, 3, 0.0), luaL_optnumber(L, 4, 0.0)});
    }
    return 1;
}
int vecDot(lua_State* L) {
    lua_pushnumber(L, glm::dot(checkVec3(L, 1), checkVec3(L, 2)));
    return 1;
}
int vecCross(lua_State* L) {
    pushVec3(L, glm::cross(checkVec3(L, 1), checkVec3(L, 2)));
    return 1;
}
int vecLerp(lua_State* L) {
    const glm::dvec3 a = checkVec3(L, 1), b = checkVec3(L, 2);
    pushVec3(L, a + (b - a) * luaL_checknumber(L, 3));
    return 1;
}
int vecDistance(lua_State* L) {
    lua_pushnumber(L, glm::distance(checkVec3(L, 1), checkVec3(L, 2)));
    return 1;
}
int vecAngle(lua_State* L) { // kat w stopniach
    const glm::dvec3 a = safeNormalize(checkVec3(L, 1)), b = safeNormalize(checkVec3(L, 2));
    lua_pushnumber(L, glm::degrees(std::acos(std::clamp(glm::dot(a, b), -1.0, 1.0))));
    return 1;
}
int vecWith(lua_State* L) { // v:with{y = 0}
    glm::dvec3 v = checkVec3(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    if (lua_getfield(L, 2, "x") != LUA_TNIL) v.x = luaL_checknumber(L, -1);
    if (lua_getfield(L, 2, "y") != LUA_TNIL) v.y = luaL_checknumber(L, -1);
    if (lua_getfield(L, 2, "z") != LUA_TNIL) v.z = luaL_checknumber(L, -1);
    lua_pop(L, 3);
    pushVec3(L, v);
    return 1;
}

int vecIndex(lua_State* L) {
    const glm::dvec3 v = checkVec3(L, 1);
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "x") lua_pushnumber(L, v.x);
    else if (key == "y") lua_pushnumber(L, v.y);
    else if (key == "z") lua_pushnumber(L, v.z);
    else if (key == "length") lua_pushnumber(L, glm::length(v));
    else if (key == "lengthSquared") lua_pushnumber(L, glm::dot(v, v));
    else if (key == "normalized") pushVec3(L, safeNormalize(v));
    else if (key == "dot") lua_pushcfunction(L, vecDot);
    else if (key == "cross") lua_pushcfunction(L, vecCross);
    else if (key == "lerp") lua_pushcfunction(L, vecLerp);
    else if (key == "distance") lua_pushcfunction(L, vecDistance);
    else if (key == "angle") lua_pushcfunction(L, vecAngle);
    else if (key == "with") lua_pushcfunction(L, vecWith);
    else return luaL_error(L, "vec3 nie ma pola '%s'", key.data());
    return 1;
}
int vecAdd(lua_State* L) {
    pushVec3(L, checkVec3(L, 1) + checkVec3(L, 2));
    return 1;
}
int vecSub(lua_State* L) {
    pushVec3(L, checkVec3(L, 1) - checkVec3(L, 2));
    return 1;
}
int vecMul(lua_State* L) {
    const glm::dvec3* a = testVec3(L, 1);
    const glm::dvec3* b = testVec3(L, 2);
    if (a && b) pushVec3(L, *a * *b);
    else if (a) pushVec3(L, *a * luaL_checknumber(L, 2));
    else pushVec3(L, luaL_checknumber(L, 1) * checkVec3(L, 2));
    return 1;
}
int vecDiv(lua_State* L) {
    const glm::dvec3 a = checkVec3(L, 1);
    if (const glm::dvec3* b = testVec3(L, 2)) pushVec3(L, a / *b);
    else pushVec3(L, a / luaL_checknumber(L, 2));
    return 1;
}
int vecUnm(lua_State* L) {
    pushVec3(L, -checkVec3(L, 1));
    return 1;
}
int vecEq(lua_State* L) {
    lua_pushboolean(L, checkVec3(L, 1) == checkVec3(L, 2));
    return 1;
}
int vecToString(lua_State* L) {
    const glm::dvec3 v = checkVec3(L, 1);
    const std::string s = "vec3(" + formatNumber(v.x) + ", " + formatNumber(v.y) + ", " + formatNumber(v.z) + ")";
    lua_pushstring(L, s.c_str());
    return 1;
}

// =============================================================================
// quat (obrot) - "przod" obiektu to -Z, gora +Y
// =============================================================================

void pushQuat(lua_State* L, const glm::dquat& q) {
    auto* p = static_cast<glm::dquat*>(lua_newuserdatauv(L, sizeof(glm::dquat), 0));
    *p = q;
    luaL_setmetatable(L, kQuat);
}
glm::dquat checkQuat(lua_State* L, int idx) { return *static_cast<glm::dquat*>(luaL_checkudata(L, idx, kQuat)); }

glm::dquat lookRotation(const glm::dvec3& forward, glm::dvec3 up) {
    const glm::dvec3 f = safeNormalize(forward);
    if (glm::length(f) < 0.5) return glm::dquat(1.0, 0.0, 0.0, 0.0);
    if (std::abs(glm::dot(f, safeNormalize(up))) > 0.999) up = std::abs(f.y) < 0.9 ? glm::dvec3(0, 1, 0) : glm::dvec3(0, 0, 1);
    return glm::quatLookAtRH(f, safeNormalize(up));
}

int quatEuler(lua_State* L) { // quat.euler(x, y, z) w stopniach
    pushQuat(L, glm::dquat(glm::radians(glm::dvec3(luaL_optnumber(L, 1, 0.0), luaL_optnumber(L, 2, 0.0),
                                                   luaL_optnumber(L, 3, 0.0)))));
    return 1;
}
int quatAxis(lua_State* L) { // quat.axis(os, stopnie)
    const glm::dvec3 axis = safeNormalize(checkVec3(L, 1));
    if (glm::length(axis) < 0.5) return luaL_error(L, "quat.axis: os nie moze byc zerowa");
    pushQuat(L, glm::angleAxis(glm::radians(luaL_checknumber(L, 2)), axis));
    return 1;
}
int quatLookAt(lua_State* L) { // quat.lookAt(kierunek, gora?)
    const glm::dvec3* up = testVec3(L, 2);
    pushQuat(L, lookRotation(checkVec3(L, 1), up ? *up : glm::dvec3(0, 1, 0)));
    return 1;
}
int quatInverse(lua_State* L) {
    pushQuat(L, glm::inverse(checkQuat(L, 1)));
    return 1;
}
int quatSlerp(lua_State* L) {
    pushQuat(L, glm::slerp(checkQuat(L, 1), checkQuat(L, 2), luaL_checknumber(L, 3)));
    return 1;
}
int quatIndex(lua_State* L) {
    const glm::dquat q = checkQuat(L, 1);
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "euler") pushVec3(L, glm::degrees(glm::eulerAngles(q)));
    else if (key == "forward") pushVec3(L, q * glm::dvec3(0, 0, -1));
    else if (key == "up") pushVec3(L, q * glm::dvec3(0, 1, 0));
    else if (key == "right") pushVec3(L, q * glm::dvec3(1, 0, 0));
    else if (key == "inverse") lua_pushcfunction(L, quatInverse);
    else if (key == "slerp") lua_pushcfunction(L, quatSlerp);
    else return luaL_error(L, "quat nie ma pola '%s'", key.data());
    return 1;
}
int quatMul(lua_State* L) { // q * q -> quat, q * v -> vec3
    const glm::dquat a = checkQuat(L, 1);
    if (const glm::dvec3* v = testVec3(L, 2)) pushVec3(L, a * *v);
    else pushQuat(L, glm::normalize(a * checkQuat(L, 2)));
    return 1;
}
int quatEq(lua_State* L) {
    lua_pushboolean(L, checkQuat(L, 1) == checkQuat(L, 2));
    return 1;
}
int quatToString(lua_State* L) {
    const glm::dvec3 e = glm::degrees(glm::eulerAngles(checkQuat(L, 1)));
    const std::string s =
        "quat.euler(" + formatNumber(e.x) + ", " + formatNumber(e.y) + ", " + formatNumber(e.z) + ")";
    lua_pushstring(L, s.c_str());
    return 1;
}

// =============================================================================
// color (RGB 0-1)
// =============================================================================

void pushColor(lua_State* L, const glm::vec3& c) {
    auto* p = static_cast<glm::vec3*>(lua_newuserdatauv(L, sizeof(glm::vec3), 0));
    *p = c;
    luaL_setmetatable(L, kColor);
}

bool parseHex(std::string_view s, glm::vec3& out) {
    if (!s.empty() && s.front() == '#') s.remove_prefix(1);
    if (s.size() != 6) return false;
    unsigned v = 0;
    for (char ch : s) {
        const int d = std::isdigit(static_cast<unsigned char>(ch)) ? ch - '0'
                      : (ch >= 'a' && ch <= 'f')                   ? ch - 'a' + 10
                      : (ch >= 'A' && ch <= 'F')                   ? ch - 'A' + 10
                                                                   : -1;
        if (d < 0) return false;
        v = v * 16u + static_cast<unsigned>(d);
    }
    out = glm::vec3(static_cast<float>((v >> 16) & 0xFF), static_cast<float>((v >> 8) & 0xFF),
                    static_cast<float>(v & 0xFF)) /
          255.0f;
    return true;
}

std::string toHex(const glm::vec3& c) {
    const auto byte = [](float f) { return static_cast<unsigned>(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f)); };
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", byte(c.r), byte(c.g), byte(c.b));
    return buf;
}

// Kolor z wartosci color albo tekstu "#rrggbb".
glm::vec3 checkColor(lua_State* L, int idx) {
    if (lua_type(L, idx) == LUA_TSTRING) {
        glm::vec3 c;
        if (!parseHex(lua_tostring(L, idx), c)) luaL_error(L, "niepoprawny kolor '%s' (oczekiwano \"#rrggbb\")", lua_tostring(L, idx));
        return c;
    }
    return *static_cast<glm::vec3*>(luaL_checkudata(L, idx, kColor));
}

int colorCall(lua_State* L) { // color(r, g, b) 0-1
    pushColor(L, {static_cast<float>(luaL_optnumber(L, 2, 0.0)), static_cast<float>(luaL_optnumber(L, 3, 0.0)),
                  static_cast<float>(luaL_optnumber(L, 4, 0.0))});
    return 1;
}
int colorRgb(lua_State* L) { // color.rgb(255, 128, 0)
    pushColor(L, glm::vec3(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)),
                           static_cast<float>(luaL_checknumber(L, 3))) /
                     255.0f);
    return 1;
}
int colorHex(lua_State* L) {
    glm::vec3 c;
    if (!parseHex(luaL_checkstring(L, 1), c)) return luaL_error(L, "color.hex: oczekiwano \"#rrggbb\"");
    pushColor(L, c);
    return 1;
}
int colorHsv(lua_State* L) { // color.hsv(h 0-360, s 0-1, v 0-1)
    const double h = std::fmod(std::fmod(luaL_checknumber(L, 1), 360.0) + 360.0, 360.0) / 60.0;
    const double s = std::clamp(luaL_optnumber(L, 2, 1.0), 0.0, 1.0);
    const double v = std::clamp(luaL_optnumber(L, 3, 1.0), 0.0, 1.0);
    const double c = v * s, x = c * (1.0 - std::abs(std::fmod(h, 2.0) - 1.0)), m = v - c;
    glm::dvec3 rgb;
    switch (static_cast<int>(h)) {
    case 0: rgb = {c, x, 0}; break;
    case 1: rgb = {x, c, 0}; break;
    case 2: rgb = {0, c, x}; break;
    case 3: rgb = {0, x, c}; break;
    case 4: rgb = {x, 0, c}; break;
    default: rgb = {c, 0, x}; break;
    }
    pushColor(L, glm::vec3(rgb + m));
    return 1;
}
int colorLerp(lua_State* L) {
    const glm::vec3 a = checkColor(L, 1), b = checkColor(L, 2);
    pushColor(L, a + (b - a) * static_cast<float>(luaL_checknumber(L, 3)));
    return 1;
}
int colorIndex(lua_State* L) {
    const glm::vec3 c = checkColor(L, 1);
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "r") lua_pushnumber(L, c.r);
    else if (key == "g") lua_pushnumber(L, c.g);
    else if (key == "b") lua_pushnumber(L, c.b);
    else if (key == "hex") lua_pushstring(L, toHex(c).c_str());
    else if (key == "lerp") lua_pushcfunction(L, colorLerp);
    else return luaL_error(L, "color nie ma pola '%s'", key.data());
    return 1;
}
int colorEq(lua_State* L) {
    lua_pushboolean(L, checkColor(L, 1) == checkColor(L, 2));
    return 1;
}
int colorToString(lua_State* L) {
    lua_pushstring(L, ("color.hex(\"" + toHex(checkColor(L, 1)) + "\")").c_str());
    return 1;
}

// =============================================================================
// Object (obiekt sceny) - userdata trzyma tylko UUID: obiekt moze zniknac, a skrypt nadal miec odwolanie.
// =============================================================================

void pushObject(lua_State* L, Entity e) {
    if (!e.valid()) {
        lua_pushnil(L);
        return;
    }
    auto* p = static_cast<std::uint64_t*>(lua_newuserdatauv(L, sizeof(std::uint64_t), 0));
    *p = e.id().value();
    luaL_setmetatable(L, kObject);
}

std::uint64_t checkObjectId(lua_State* L, int idx) {
    return *static_cast<std::uint64_t*>(luaL_checkudata(L, idx, kObject));
}

Entity checkObject(lua_State* L, int idx) {
    Entity e = impl(L).scene.findById(UUID(checkObjectId(L, idx)));
    if (!e) luaL_error(L, "obiekt zostal usuniety (sprawdzaj obj.alive)");
    return e;
}

const char* classOf(Entity e) { return scene::className(e.objectClass()); }

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

std::string shapeName(geometry::PrimitiveShape shape) { return lower(geometry::primitiveName(shape)); }

geometry::PrimitiveShape checkShape(lua_State* L, int idx) {
    const std::string name = lower(luaL_checkstring(L, idx));
    for (int i = 0; i < static_cast<int>(geometry::PrimitiveShape::Count); ++i) {
        const auto shape = static_cast<geometry::PrimitiveShape>(i);
        if (shapeName(shape) == name) return shape;
    }
    luaL_error(L, "nieznany ksztalt '%s' (block, sphere, cylinder, wedge, plane)", name.c_str());
    return geometry::PrimitiveShape::Block;
}

scene::PartComponent& requirePart(lua_State* L, Entity e, std::string_view key) {
    if (!e.has<scene::PartComponent>())
        luaL_error(L, "pole '%s' maja tylko Party (%s '%s' to %s)", key.data(), classOf(e), e.name().c_str(), classOf(e));
    return e.get<scene::PartComponent>();
}

scene::LightComponent& requireLight(lua_State* L, Entity e, std::string_view key) {
    if (!e.has<scene::LightComponent>())
        luaL_error(L, "pole '%s' maja tylko swiatla (%s '%s' to %s)", key.data(), classOf(e), e.name().c_str(), classOf(e));
    return e.get<scene::LightComponent>();
}

scene::LightType checkLightType(lua_State* L, int idx) {
    const std::string name = lower(luaL_checkstring(L, idx));
    if (name == "point") return scene::LightType::Point;
    if (name == "spot") return scene::LightType::Spot;
    luaL_error(L, "nieznany rodzaj swiatla '%s' (point, spot)", name.c_str());
    return scene::LightType::Point;
}

scene::MaterialComponent& requireMaterial(lua_State* L, Entity e, std::string_view key) {
    if (!e.has<scene::MaterialComponent>())
        luaL_error(L, "'%s' maja tylko materialy (%s '%s' to %s)", key.data(), classOf(e), e.name().c_str(), classOf(e));
    return e.get<scene::MaterialComponent>();
}

glm::dquat worldRotation(const glm::dmat4& world) {
    const glm::dmat3 m(glm::normalize(glm::dvec3(world[0])), glm::normalize(glm::dvec3(world[1])),
                       glm::normalize(glm::dvec3(world[2])));
    return glm::normalize(glm::quat_cast(m));
}

void setWorldPose(scene::Scene& scene, Entity e, const glm::dvec3& position, const glm::dquat& rotation) {
    const glm::dmat4 world = scene.worldMatrix(e);
    const glm::dvec3 scale(glm::length(glm::dvec3(world[0])), glm::length(glm::dvec3(world[1])),
                           glm::length(glm::dvec3(world[2])));
    scene.setWorldMatrix(e, glm::translate(glm::dmat4(1.0), position) * glm::mat4_cast(rotation) *
                                glm::scale(glm::dmat4(1.0), scale));
}

// --- atrybuty (obj.attrs) ---

void pushAttrs(lua_State* L, UUID id) {
    auto* p = static_cast<std::uint64_t*>(lua_newuserdatauv(L, sizeof(std::uint64_t), 0));
    *p = id.value();
    luaL_setmetatable(L, kAttrs);
}

Entity checkAttrsOwner(lua_State* L, int idx) {
    Entity e = impl(L).scene.findById(UUID(*static_cast<std::uint64_t*>(luaL_checkudata(L, idx, kAttrs))));
    if (!e) luaL_error(L, "obiekt zostal usuniety");
    return e;
}

void pushAttribute(lua_State* L, const scene::AttributeValue& value) {
    std::visit(
        [L](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, double>) lua_pushnumber(L, v);
            else if constexpr (std::is_same_v<T, bool>) lua_pushboolean(L, v);
            else if constexpr (std::is_same_v<T, std::string>) lua_pushlstring(L, v.data(), v.size());
            else if constexpr (std::is_same_v<T, glm::dvec3>) pushVec3(L, v);
            else pushColor(L, v.rgb);
        },
        value);
}

int attrsIndex(lua_State* L) {
    Entity e = checkAttrsOwner(L, 1);
    const char* key = luaL_checkstring(L, 2);
    if (e.has<scene::AttributesComponent>()) {
        const auto& values = e.get<scene::AttributesComponent>().values;
        if (const auto it = values.find(key); it != values.end()) {
            pushAttribute(L, it->second);
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int attrsNewIndex(lua_State* L) {
    Entity e = checkAttrsOwner(L, 1);
    const std::string key = luaL_checkstring(L, 2);
    std::optional<scene::AttributeValue> value;
    switch (lua_type(L, 3)) {
    case LUA_TNIL: break;
    case LUA_TNUMBER: value = lua_tonumber(L, 3); break;
    case LUA_TBOOLEAN: value = static_cast<bool>(lua_toboolean(L, 3)); break;
    case LUA_TSTRING: value = std::string(lua_tostring(L, 3)); break;
    default:
        if (const glm::dvec3* v = testVec3(L, 3)) value = *v;
        else if (luaL_testudata(L, 3, kColor)) value = scene::AttributeColor{checkColor(L, 3)};
        else return luaL_error(L, "atrybut '%s': dozwolone number, boolean, string, vec3, color", key.c_str());
    }
    if (!value) {
        if (e.has<scene::AttributesComponent>()) e.get<scene::AttributesComponent>().values.erase(key);
        return 0;
    }
    if (!e.has<scene::AttributesComponent>()) e.add<scene::AttributesComponent>();
    e.get<scene::AttributesComponent>().values[key] = std::move(*value);
    return 0;
}

int attrsPairs(lua_State* L) { // for name, value in pairs(obj.attrs)
    Entity e = checkAttrsOwner(L, 1);
    lua_getglobal(L, "next");
    lua_newtable(L);
    if (e.has<scene::AttributesComponent>()) {
        for (const auto& [name, value] : e.get<scene::AttributesComponent>().values) {
            pushAttribute(L, value);
            lua_setfield(L, -2, name.c_str());
        }
    }
    lua_pushnil(L);
    return 3;
}

// --- Connection ---

void pushConnection(lua_State* L, int id) {
    auto* p = static_cast<int*>(lua_newuserdatauv(L, sizeof(int), 0));
    *p = id;
    luaL_setmetatable(L, kConnection);
}

// Dodaje polaczenie dla funkcji z indeksu fnIdx i zostawia Connection na stosie.
Connection& connect(lua_State* L, int fnIdx, EventKind kind, std::uint64_t target) {
    luaL_checktype(L, fnIdx, LUA_TFUNCTION);
    ScriptEngine::Impl& self = impl(L);
    lua_pushvalue(L, fnIdx);
    Connection c;
    c.id = self.nextConnectionId++;
    c.fnRef = luaL_ref(L, LUA_REGISTRYINDEX);
    c.kind = kind;
    c.target = target;
    self.connections.push_back(c);
    pushConnection(L, c.id);
    return self.connections.back();
}

int connectionOff(lua_State* L) {
    const int id = *static_cast<int*>(luaL_checkudata(L, 1, kConnection));
    if (Connection* c = impl(L).findConnection(id)) impl(L).deactivate(*c);
    return 0;
}

int connectionIndex(lua_State* L) {
    const int id = *static_cast<int*>(luaL_checkudata(L, 1, kConnection));
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "off") lua_pushcfunction(L, connectionOff);
    else if (key == "active") lua_pushboolean(L, impl(L).findConnection(id) != nullptr);
    else return luaL_error(L, "Connection nie ma pola '%s'", key.data());
    return 1;
}

EventKind checkObjectEvent(lua_State* L, int idx) {
    const std::string_view name = luaL_checkstring(L, idx);
    if (name == "touch") return EventKind::Touch;
    if (name == "touchEnd") return EventKind::TouchEnd;
    if (name == "destroy") return EventKind::Destroy;
    luaL_error(L, "nieznane zdarzenie '%s' (touch, touchEnd, destroy)", name.data());
    return EventKind::Touch;
}

// --- pola obiektu ---

int getField(lua_State* L, Entity e, std::string_view key) {
    scene::Scene& scene = impl(L).scene;
    physics::PhysicsWorld* physics = impl(L).physics;
    if (key == "name") lua_pushstring(L, e.name().c_str());
    else if (key == "parent") pushObject(L, e.parent());
    else if (key == "position") pushVec3(L, glm::dvec3(scene.worldMatrix(e)[3]));
    else if (key == "rotation") pushQuat(L, worldRotation(scene.worldMatrix(e)));
    else if (key == "localPosition") pushVec3(L, e.transform().position);
    else if (key == "localRotation") pushQuat(L, e.transform().rotation);
    else if (key == "size") pushVec3(L, e.transform().scale);
    else if (key == "attrs") pushAttrs(L, e.id());
    else if (key == "color" && e.has<scene::LightComponent>()) pushColor(L, e.get<scene::LightComponent>().color);
    else if (key == "brightness") lua_pushnumber(L, requireLight(L, e, key).brightness);
    else if (key == "range") lua_pushnumber(L, requireLight(L, e, key).range);
    else if (key == "angle") lua_pushnumber(L, requireLight(L, e, key).angle);
    else if (key == "lightType") lua_pushstring(L, requireLight(L, e, key).type == scene::LightType::Spot ? "spot" : "point");
    else if (key == "enabled" && e.has<scene::LightComponent>()) lua_pushboolean(L, e.get<scene::LightComponent>().enabled);
    else if (key == "color") pushColor(L, requirePart(L, e, key).color);
    else if (key == "shape") lua_pushstring(L, shapeName(requirePart(L, e, key).shape).c_str());
    else if (key == "anchored") lua_pushboolean(L, requirePart(L, e, key).anchored);
    else if (key == "collide") lua_pushboolean(L, requirePart(L, e, key).canCollide);
    else if (key == "drawDistance") lua_pushnumber(L, requirePart(L, e, key).drawDistance);
    else if (key == "velocity") { requirePart(L, e, key); pushVec3(L, physics ? physics->linearVelocity(e.id()) : glm::dvec3(0.0)); }
    else if (key == "angularVelocity") { requirePart(L, e, key); pushVec3(L, physics ? physics->angularVelocity(e.id()) : glm::dvec3(0.0)); }
    else if (key == "mass") { requirePart(L, e, key); lua_pushnumber(L, physics ? physics->mass(e.id()) : 0.0); }
    else if (key == "enabled" && e.has<scene::ScriptComponent>()) lua_pushboolean(L, e.get<scene::ScriptComponent>().enabled);
    else if (key == "material") pushObject(L, scene.findById(requirePart(L, e, key).material));
    else if (key == "source" && e.has<scene::MaterialComponent>()) lua_pushstring(L, e.get<scene::MaterialComponent>().source.c_str());
    else if (key == "transparent" && e.has<scene::MaterialComponent>()) lua_pushboolean(L, e.get<scene::MaterialComponent>().transparent);
    else if (key == "doubleSided" && e.has<scene::MaterialComponent>()) lua_pushboolean(L, e.get<scene::MaterialComponent>().doubleSided);
    else return 0;
    return 1;
}

bool setField(lua_State* L, Entity e, std::string_view key, int idx) {
    scene::Scene& scene = impl(L).scene;
    physics::PhysicsWorld* physics = impl(L).physics;
    if (key == "name") {
        e.name() = luaL_checkstring(L, idx);
    } else if (key == "parent") {
        const Entity parent = lua_isnil(L, idx) ? Entity{} : checkObject(L, idx);
        if (!scene.setParent(e, parent)) luaL_error(L, "nie mozna ustawic rodzica (cykl w hierarchii)");
    } else if (key == "position") {
        glm::dmat4 world = scene.worldMatrix(e);
        world[3] = glm::dvec4(checkVec3(L, idx), 1.0);
        scene.setWorldMatrix(e, world);
    } else if (key == "rotation") {
        setWorldPose(scene, e, glm::dvec3(scene.worldMatrix(e)[3]), checkQuat(L, idx));
    } else if (key == "localPosition") {
        e.transform().position = checkVec3(L, idx);
    } else if (key == "localRotation") {
        e.transform().rotation = checkQuat(L, idx);
    } else if (key == "size") {
        e.transform().scale = glm::max(checkVec3(L, idx), glm::dvec3(0.001));
    } else if (key == "color" && e.has<scene::LightComponent>()) {
        const glm::vec3 c = checkColor(L, idx);
        e.get<scene::LightComponent>().color = c;
    } else if (key == "brightness") {
        const double v = luaL_checknumber(L, idx);
        requireLight(L, e, key).brightness = static_cast<float>(std::max(v, 0.0));
    } else if (key == "range") {
        const double v = luaL_checknumber(L, idx);
        requireLight(L, e, key).range = static_cast<float>(std::max(v, 0.0));
    } else if (key == "angle") {
        const double v = luaL_checknumber(L, idx);
        requireLight(L, e, key).angle = static_cast<float>(std::clamp(v, 1.0, 179.0));
    } else if (key == "lightType") {
        const scene::LightType type = checkLightType(L, idx);
        requireLight(L, e, key).type = type;
    } else if (key == "enabled" && e.has<scene::LightComponent>()) {
        e.get<scene::LightComponent>().enabled = lua_toboolean(L, idx);
    } else if (key == "color") {
        const glm::vec3 c = checkColor(L, idx);
        requirePart(L, e, key).color = c;
    } else if (key == "shape") {
        const geometry::PrimitiveShape shape = checkShape(L, idx);
        requirePart(L, e, key).shape = shape;
    } else if (key == "anchored") {
        requirePart(L, e, key).anchored = lua_toboolean(L, idx);
    } else if (key == "collide") {
        requirePart(L, e, key).canCollide = lua_toboolean(L, idx);
    } else if (key == "drawDistance") {
        requirePart(L, e, key).drawDistance = std::max(0.0f, static_cast<float>(luaL_checknumber(L, idx)));
    } else if (key == "velocity") {
        requirePart(L, e, key);
        if (physics) physics->setLinearVelocity(e.id(), checkVec3(L, idx));
    } else if (key == "angularVelocity") {
        requirePart(L, e, key);
        if (physics) physics->setAngularVelocity(e.id(), checkVec3(L, idx));
    } else if (key == "enabled" && e.has<scene::ScriptComponent>()) {
        e.get<scene::ScriptComponent>().enabled = lua_toboolean(L, idx);
    } else if (key == "material") {
        UUID material{0};
        if (!lua_isnil(L, idx)) {
            const Entity m = checkObject(L, idx);
            requireMaterial(L, m, "material");
            material = m.id();
        }
        requirePart(L, e, key).material = material;
    } else if (key == "source" && e.has<scene::MaterialComponent>()) {
        e.get<scene::MaterialComponent>().source = luaL_checkstring(L, idx);
    } else if (key == "transparent" && e.has<scene::MaterialComponent>()) {
        e.get<scene::MaterialComponent>().transparent = lua_toboolean(L, idx);
    } else if (key == "doubleSided" && e.has<scene::MaterialComponent>()) {
        e.get<scene::MaterialComponent>().doubleSided = lua_toboolean(L, idx);
    } else {
        return false;
    }
    return true;
}

// Ustawia pola z tabeli { name = ..., position = ... } (rodzic najpierw - position jest w swiecie).
void applyProps(lua_State* L, Entity e, int tableIdx) {
    if (lua_isnoneornil(L, tableIdx)) return;
    luaL_checktype(L, tableIdx, LUA_TTABLE);
    const int t = lua_absindex(L, tableIdx);
    if (lua_getfield(L, t, "parent") != LUA_TNIL) setField(L, e, "parent", lua_gettop(L));
    lua_pop(L, 1);
    lua_pushnil(L);
    while (lua_next(L, t) != 0) {
        if (lua_type(L, -2) != LUA_TSTRING) luaL_error(L, "klucze wlasciwosci musza byc tekstem");
        const std::string_view key = lua_tostring(L, -2);
        if (key == "attrs") {
            luaL_checktype(L, -1, LUA_TTABLE);
            pushAttrs(L, e.id());
            lua_pushnil(L);
            while (lua_next(L, -3) != 0) { // attrs[k] = v
                lua_pushvalue(L, -2);
                lua_insert(L, -2);
                lua_settable(L, -4);
            }
            lua_pop(L, 1);
        } else if (key != "parent" && !setField(L, e, key, lua_gettop(L))) {
            luaL_error(L, "%s nie ma pola '%s'", classOf(e), key.data());
        }
        lua_pop(L, 1);
    }
}

// --- metody obiektu ---

int objDestroy(lua_State* L) {
    Entity e = checkObject(L, 1);
    impl(L).scene.destroyEntity(e);
    return 0;
}

int objClone(lua_State* L) {
    Entity copy = impl(L).scene.duplicate(checkObject(L, 1));
    applyProps(L, copy, 2);
    pushObject(L, copy);
    return 1;
}

const std::vector<entt::entity>& childrenOf(lua_State* L, Entity e) {
    return e.valid() ? e.children() : impl(L).scene.roots();
}

Entity childByName(lua_State* L, Entity e, std::string_view name) {
    for (entt::entity child : childrenOf(L, e)) {
        Entity c = impl(L).scene.wrap(child);
        if (c.name() == name) return c;
    }
    return {};
}

// "Domek/Sciana" wzgledem `from` (pusty = korzen sceny).
Entity findPath(lua_State* L, Entity from, std::string_view path) {
    Entity current = from;
    bool first = true;
    while (!path.empty()) {
        const std::size_t slash = path.find('/');
        const std::string_view part = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view() : path.substr(slash + 1);
        if (part.empty()) continue;
        current = childByName(L, first ? from : current, part);
        first = false;
        if (!current) return {};
    }
    return current;
}

int objChild(lua_State* L) {
    pushObject(L, childByName(L, checkObject(L, 1), luaL_checkstring(L, 2)));
    return 1;
}

int objFind(lua_State* L) {
    pushObject(L, findPath(L, checkObject(L, 1), luaL_checkstring(L, 2)));
    return 1;
}

void pushList(lua_State* L, const std::vector<Entity>& list) {
    lua_createtable(L, static_cast<int>(list.size()), 0);
    int i = 1;
    for (Entity e : list) {
        pushObject(L, e);
        lua_rawseti(L, -2, i++);
    }
}

void collectDescendants(lua_State* L, Entity e, std::vector<Entity>& out) {
    for (entt::entity child : childrenOf(L, e)) {
        Entity c = impl(L).scene.wrap(child);
        out.push_back(c);
        collectDescendants(L, c, out);
    }
}

int objChildren(lua_State* L) {
    std::vector<Entity> list;
    for (entt::entity child : checkObject(L, 1).children()) list.push_back(impl(L).scene.wrap(child));
    pushList(L, list);
    return 1;
}

int objDescendants(lua_State* L) {
    std::vector<Entity> list;
    collectDescendants(L, checkObject(L, 1), list);
    pushList(L, list);
    return 1;
}

int objIsA(lua_State* L) {
    Entity e = checkObject(L, 1);
    const std::string_view cls = luaL_checkstring(L, 2);
    lua_pushboolean(L, cls == "Object" || cls == classOf(e));
    return 1;
}

int objIsDescendantOf(lua_State* L) {
    Entity e = checkObject(L, 1);
    Entity ancestor = checkObject(L, 2);
    lua_pushboolean(L, impl(L).scene.isAncestorOf(ancestor, e));
    return 1;
}

int objApplyImpulse(lua_State* L) {
    Entity e = checkObject(L, 1);
    const glm::dvec3 impulse = checkVec3(L, 2);
    if (impl(L).physics) impl(L).physics->applyImpulse(e.id(), impulse);
    return 0;
}

int objApplyAngularImpulse(lua_State* L) {
    Entity e = checkObject(L, 1);
    const glm::dvec3 impulse = checkVec3(L, 2);
    if (impl(L).physics) impl(L).physics->applyAngularImpulse(e.id(), impulse);
    return 0;
}

int objLookAt(lua_State* L) { // obj:lookAt(punkt | obiekt, gora?)
    Entity e = checkObject(L, 1);
    scene::Scene& scene = impl(L).scene;
    const glm::dvec3 position(scene.worldMatrix(e)[3]);
    const glm::dvec3 target = luaL_testudata(L, 2, kObject) ? glm::dvec3(scene.worldMatrix(checkObject(L, 2))[3])
                                                             : checkVec3(L, 2);
    const glm::dvec3* up = testVec3(L, 3);
    setWorldPose(scene, e, position, lookRotation(target - position, up ? *up : glm::dvec3(0, 1, 0)));
    return 0;
}

int objTranslate(lua_State* L) {
    Entity e = checkObject(L, 1);
    scene::Scene& scene = impl(L).scene;
    glm::dmat4 world = scene.worldMatrix(e);
    world[3] += glm::dvec4(checkVec3(L, 2), 0.0);
    scene.setWorldMatrix(e, world);
    return 0;
}

int objRotate(lua_State* L) { // obj:rotate(os, stopnie) - wokol osi swiata, w miejscu
    Entity e = checkObject(L, 1);
    const glm::dvec3 axis = safeNormalize(checkVec3(L, 2));
    if (glm::length(axis) < 0.5) return luaL_error(L, "rotate: os nie moze byc zerowa");
    scene::Scene& scene = impl(L).scene;
    const glm::dmat4 world = scene.worldMatrix(e);
    setWorldPose(scene, e, glm::dvec3(world[3]),
                 glm::normalize(glm::angleAxis(glm::radians(luaL_checknumber(L, 3)), axis) * worldRotation(world)));
    return 0;
}

int objOn(lua_State* L) {
    Entity e = checkObject(L, 1);
    const EventKind kind = checkObjectEvent(L, 2);
    connect(L, 3, kind, e.id().value());
    return 1;
}

// Parametry materialu (linie `uniform` w kodzie shadera): material:setParam("Speed", 2), material:param("Speed").
// Na Parcie z materialem: part:setParam("Speed", 5) - wartosc tylko dla tego Partu (nil = jak w materiale).
struct ParamTarget {
    scene::MaterialComponent* material = nullptr;
    scene::PartComponent* part = nullptr; // != nullptr: wartosc per Part
    shader::SurfaceInfo info;
    const shader::ParamInfo* param = nullptr;
};

ParamTarget checkParam(lua_State* L, Entity e, const std::string& name, const char* method) {
    ParamTarget t;
    if (e.has<scene::MaterialComponent>()) {
        t.material = &e.get<scene::MaterialComponent>();
    } else if (e.has<scene::PartComponent>()) {
        t.part = &e.get<scene::PartComponent>();
        Entity m = impl(L).scene.findById(t.part->material);
        if (!m || !m.has<scene::MaterialComponent>())
            luaL_error(L, "%s: Part '%s' nie ma materialu (part.material)", method, e.name().c_str());
        t.material = &m.get<scene::MaterialComponent>();
    } else {
        luaL_error(L, "%s: tylko Material albo Part z materialem (%s '%s')", method, classOf(e), e.name().c_str());
    }
    t.info = shader::parseSurfaceShader(t.material->source);
    t.param = t.info.find(name);
    if (!t.param) {
        std::string names;
        for (const shader::ParamInfo& q : t.info.params) names += (names.empty() ? "" : ", ") + q.name;
        luaL_error(L, "material nie ma parametru '%s' (%s)", name.c_str(), names.empty() ? "brak parametrow" : names.c_str());
    }
    return t;
}

int objSetParam(lua_State* L) {
    Entity e = checkObject(L, 1);
    const std::string name = luaL_checkstring(L, 2);
    ParamTarget t = checkParam(L, e, name, "setParam");
    const shader::ParamInfo& p = *t.param;
    if (p.type == shader::ParamType::Texture) {
        if (t.part) luaL_error(L, "setParam: tekstury ustawia sie na materiale, nie na Parcie");
        if (lua_isnil(L, 3)) t.material->textures.erase(name);
        else t.material->textures[name] = luaL_checkstring(L, 3);
        return 0;
    }
    if (t.part && lua_isnil(L, 3)) { // nil = wartosc z materialu
        t.part->materialParams.erase(name);
        return 0;
    }
    glm::vec4 v(0.0f);
    switch (p.type) {
    case shader::ParamType::Bool: v.x = lua_toboolean(L, 3) ? 1.0f : 0.0f; break;
    case shader::ParamType::Float:
    case shader::ParamType::Int: v.x = static_cast<float>(luaL_checknumber(L, 3)); break;
    case shader::ParamType::Color: v = glm::vec4(checkColor(L, 3), 0.0f); break;
    case shader::ParamType::Vec3: v = glm::vec4(glm::vec3(checkVec3(L, 3)), 0.0f); break;
    case shader::ParamType::Vec2:
    case shader::ParamType::Vec4: {
        luaL_checktype(L, 3, LUA_TTABLE); // {x, y[, z, w]}
        for (int i = 0; i < shader::paramComponents(p.type); ++i) {
            lua_rawgeti(L, 3, i + 1);
            v[i] = static_cast<float>(luaL_checknumber(L, -1));
            lua_pop(L, 1);
        }
        break;
    }
    case shader::ParamType::Texture: break;
    }
    if (t.part) t.part->materialParams[name] = v;
    else t.material->params[name] = v;
    return 0;
}

int objParam(lua_State* L) {
    Entity e = checkObject(L, 1);
    const std::string name = luaL_checkstring(L, 2);
    const ParamTarget t = checkParam(L, e, name, "param");
    const shader::ParamInfo& p = *t.param;
    if (p.type == shader::ParamType::Texture) {
        const auto it = t.material->textures.find(name);
        lua_pushstring(L, (it != t.material->textures.end() ? it->second : p.defaultTexture).c_str());
        return 1;
    }
    glm::vec4 v = p.defaultValue;
    if (const auto it = t.material->params.find(name); it != t.material->params.end()) v = it->second;
    if (t.part)
        if (const auto it = t.part->materialParams.find(name); it != t.part->materialParams.end()) v = it->second;
    switch (p.type) {
    case shader::ParamType::Bool: lua_pushboolean(L, v.x != 0.0f); break;
    case shader::ParamType::Float: lua_pushnumber(L, v.x); break;
    case shader::ParamType::Int: lua_pushinteger(L, static_cast<lua_Integer>(std::lround(v.x))); break;
    case shader::ParamType::Color: pushColor(L, glm::vec3(v)); break;
    case shader::ParamType::Vec3: pushVec3(L, glm::dvec3(glm::vec3(v))); break;
    case shader::ParamType::Vec2:
    case shader::ParamType::Vec4: {
        const int n = shader::paramComponents(p.type);
        lua_createtable(L, n, 0);
        for (int i = 0; i < n; ++i) {
            lua_pushnumber(L, v[i]);
            lua_rawseti(L, -2, i + 1);
        }
        break;
    }
    case shader::ParamType::Texture: break;
    }
    return 1;
}

const std::unordered_map<std::string_view, lua_CFunction>& objectMethods() {
    static const std::unordered_map<std::string_view, lua_CFunction> methods = {
        {"destroy", objDestroy},
        {"clone", objClone},
        {"child", objChild},
        {"find", objFind},
        {"children", objChildren},
        {"descendants", objDescendants},
        {"isA", objIsA},
        {"isDescendantOf", objIsDescendantOf},
        {"applyImpulse", objApplyImpulse},
        {"applyAngularImpulse", objApplyAngularImpulse},
        {"lookAt", objLookAt},
        {"translate", objTranslate},
        {"rotate", objRotate},
        {"on", objOn},
        {"setParam", objSetParam},
        {"param", objParam},
    };
    return methods;
}

int objIndex(lua_State* L) {
    const std::uint64_t id = checkObjectId(L, 1);
    const std::string_view key = luaL_checkstring(L, 2);
    const auto& methods = objectMethods();
    if (auto it = methods.find(key); it != methods.end()) {
        lua_pushcfunction(L, it->second);
        return 1;
    }
    // Pola dostepne takze po usunieciu obiektu.
    if (key == "alive") {
        lua_pushboolean(L, impl(L).scene.findById(UUID(id)).valid());
        return 1;
    }
    if (key == "id") {
        char buf[20];
        std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(id));
        lua_pushstring(L, buf);
        return 1;
    }
    Entity e = checkObject(L, 1);
    if (key == "class") {
        lua_pushstring(L, classOf(e));
        return 1;
    }
    if (getField(L, e, key)) return 1;
    return luaL_error(L, "%s '%s' nie ma pola '%s'", classOf(e), e.name().c_str(), key.data());
}

int objNewIndex(lua_State* L) {
    Entity e = checkObject(L, 1);
    const std::string_view key = luaL_checkstring(L, 2);
    if (!setField(L, e, key, 3)) {
        return luaL_error(L, "%s '%s': nie mozna ustawic pola '%s'", classOf(e), e.name().c_str(), key.data());
    }
    return 0;
}

int objEq(lua_State* L) {
    lua_pushboolean(L, checkObjectId(L, 1) == checkObjectId(L, 2));
    return 1;
}

int objToString(lua_State* L) {
    Entity e = impl(L).scene.findById(UUID(checkObjectId(L, 1)));
    const std::string s = e ? std::string(classOf(e)) + "(" + e.name() + ")" : std::string("Object(usuniety)");
    lua_pushstring(L, s.c_str());
    return 1;
}

// =============================================================================
// scene
// =============================================================================

int sceneFind(lua_State* L) {
    pushObject(L, findPath(L, Entity{}, luaL_checkstring(L, 1)));
    return 1;
}

int sceneFindAll(lua_State* L) { // wszystkie obiekty o danej nazwie
    const std::string_view name = luaL_checkstring(L, 1);
    std::vector<Entity> all, matching;
    collectDescendants(L, Entity{}, all);
    for (Entity e : all)
        if (e.name() == name) matching.push_back(e);
    pushList(L, matching);
    return 1;
}

int sceneChildren(lua_State* L) {
    std::vector<Entity> list;
    for (entt::entity root : impl(L).scene.roots()) list.push_back(impl(L).scene.wrap(root));
    pushList(L, list);
    return 1;
}

int sceneCreate(lua_State* L) { // scene.create("Part" | "Folder" | "Material" | "Light", { wlasciwosci })
    const std::string_view cls = luaL_checkstring(L, 1);
    scene::Scene& scene = impl(L).scene;
    Entity e;
    if (cls == "Part") {
        e = scene.createPart("Part", geometry::PrimitiveShape::Block);
        e.transform().scale = glm::dvec3(2.0);
        e.get<scene::PartComponent>().anchored = false; // nowy Part podlega fizyce
    } else if (cls == "Folder") {
        e = scene.createEntity("Folder");
    } else if (cls == "Material") {
        e = scene.createMaterial("Material", std::string(shader::defaultMaterialSource()));
    } else if (cls == "Light") {
        // Reflektor ({ lightType = "spot" }) od razu swieci w dol, jak wstawiony w edytorze.
        scene::LightType type = scene::LightType::Point;
        if (lua_istable(L, 2)) {
            if (lua_getfield(L, 2, "lightType") == LUA_TSTRING) type = checkLightType(L, -1);
            lua_pop(L, 1);
        }
        e = scene.createLight("Light", type);
    } else {
        return luaL_error(L, "scene.create: nieznana klasa '%s' (Part, Folder, Material, Light)", cls.data());
    }
    applyProps(L, e, 2);
    pushObject(L, e);
    return 1;
}

int sceneRaycast(lua_State* L) { // scene.raycast(skad, kierunek, zasieg?, pomin?)
    const glm::dvec3 origin = checkVec3(L, 1);
    const glm::dvec3 direction = safeNormalize(checkVec3(L, 2));
    const double maxDistance = luaL_optnumber(L, 3, kDefaultRayDistance);
    if (glm::length(direction) < 0.5) return luaL_error(L, "scene.raycast: kierunek nie moze byc zerowy");

    std::vector<UUID> ignore;
    if (luaL_testudata(L, 4, kObject)) {
        ignore.emplace_back(checkObjectId(L, 4));
    } else if (lua_istable(L, 4)) {
        const auto n = luaL_len(L, 4);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_geti(L, 4, i);
            ignore.emplace_back(checkObjectId(L, -1));
            lua_pop(L, 1);
        }
    }

    std::optional<physics::RayHit> hit;
    if (impl(L).physics) {
        hit = impl(L).physics->raycast(origin, direction, maxDistance, ignore);
    } else if (auto sceneHit = impl(L).scene.raycast(Ray{origin, direction});
               sceneHit && sceneHit->distance <= maxDistance &&
               std::find(ignore.begin(), ignore.end(), sceneHit->entity.id()) == ignore.end()) {
        hit = physics::RayHit{sceneHit->entity.id(), origin + direction * sceneHit->distance, -direction,
                              sceneHit->distance};
    }
    if (!hit) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 5);
    pushObject(L, impl(L).scene.findById(hit->part));
    lua_setfield(L, -2, "object");
    lua_pushboolean(L, !hit->part.valid());
    lua_setfield(L, -2, "terrain");
    pushVec3(L, hit->position);
    lua_setfield(L, -2, "position");
    pushVec3(L, hit->normal);
    lua_setfield(L, -2, "normal");
    lua_pushnumber(L, hit->distance);
    lua_setfield(L, -2, "distance");
    return 1;
}

int sceneOn(lua_State* L) {
    const std::string_view name = luaL_checkstring(L, 1);
    if (name != "update") return luaL_error(L, "scene.on: nieznane zdarzenie '%s' (update)", name.data());
    connect(L, 2, EventKind::Update, 0);
    return 1;
}

int sceneIndex(lua_State* L) {
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "gravity") {
        pushVec3(L, impl(L).physics ? impl(L).physics->gravity() : impl(L).scene.settings().physics.gravity);
        return 1;
    }
    if (key == "name") {
        lua_pushstring(L, impl(L).scene.settings().name.c_str());
        return 1;
    }
    return luaL_error(L, "scene nie ma pola '%s'", key.data());
}

int sceneNewIndex(lua_State* L) {
    const std::string_view key = luaL_checkstring(L, 2);
    if (key != "gravity") return luaL_error(L, "scene: nie mozna ustawic pola '%s'", key.data());
    const glm::dvec3 g = checkVec3(L, 3);
    if (impl(L).physics) impl(L).physics->setGravity(g);
    return 0;
}

// =============================================================================
// player (tylko w trybie Graj z postacia)
// =============================================================================

int playerOwns(lua_State* L) { // player:owns(obj) - czy obiekt jest czescia postaci
    const ScriptEngine::Impl& self = impl(L);
    Entity e = self.scene.findById(UUID(checkObjectId(L, 2)));
    Entity root = self.scene.findById(self.playerObject);
    lua_pushboolean(L, e && root && (e == root || self.scene.isAncestorOf(root, e)));
    return 1;
}

int playerTeleport(lua_State* L) {
    const glm::dvec3 pos = checkVec3(L, 2);
    if (impl(L).physics) impl(L).physics->teleportCharacter(pos);
    return 0;
}

int playerOn(lua_State* L) {
    const EventKind kind = checkObjectEvent(L, 2);
    connect(L, 3, kind, impl(L).playerBody.value());
    return 1;
}

int playerIndex(lua_State* L) {
    ScriptEngine::Impl& self = impl(L);
    const std::string_view key = luaL_checkstring(L, 2);
    const auto state = self.physics ? self.physics->character() : std::nullopt;
    const physics::CharacterSettings cs = self.physics ? self.physics->characterSettings() : physics::CharacterSettings{};
    if (key == "object") pushObject(L, self.scene.findById(self.playerObject));
    else if (key == "body") pushObject(L, self.scene.findById(self.playerBody));
    else if (key == "position") pushVec3(L, state ? state->position : glm::dvec3(0.0));
    else if (key == "velocity") pushVec3(L, state ? state->velocity : glm::dvec3(0.0));
    else if (key == "grounded") lua_pushboolean(L, state && state->onGround);
    else if (key == "walkSpeed") lua_pushnumber(L, cs.walkSpeed);
    else if (key == "jumpSpeed") lua_pushnumber(L, cs.jumpSpeed);
    else if (key == "owns") lua_pushcfunction(L, playerOwns);
    else if (key == "teleport") lua_pushcfunction(L, playerTeleport);
    else if (key == "on") lua_pushcfunction(L, playerOn);
    else return luaL_error(L, "player nie ma pola '%s'", key.data());
    return 1;
}

int playerNewIndex(lua_State* L) {
    ScriptEngine::Impl& self = impl(L);
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "position") {
        if (self.physics) self.physics->teleportCharacter(checkVec3(L, 3));
        return 0;
    }
    if (key != "walkSpeed" && key != "jumpSpeed") return luaL_error(L, "player: nie mozna ustawic pola '%s'", key.data());
    const double value = std::max(0.0, luaL_checknumber(L, 3));
    if (!self.physics) return 0;
    physics::CharacterSettings cs = self.physics->characterSettings();
    (key == "walkSpeed" ? cs.walkSpeed : cs.jumpSpeed) = value;
    self.physics->setCharacterSettings(cs);
    return 0;
}

// =============================================================================
// globalne: print, log, wait, spawn, delay, every, input
// =============================================================================

std::string joinArgs(lua_State* L) {
    std::string out;
    const int n = lua_gettop(L);
    for (int i = 1; i <= n; ++i) {
        if (i > 1) out += ' ';
        out += luaL_tolstring(L, i, nullptr);
        lua_pop(L, 1);
    }
    return out;
}

int luaPrint(lua_State* L) {
    log::info("[Lua] {}", joinArgs(L));
    return 0;
}
int logWarn(lua_State* L) {
    log::warn("[Lua] {}", joinArgs(L));
    return 0;
}
int logError(lua_State* L) {
    log::error("[Lua] {}", joinArgs(L));
    return 0;
}

int luaWait(lua_State* L) { // wait(s) - s sekund czasu gry; wait() - do nastepnej klatki
    const double seconds = std::max(0.0, luaL_optnumber(L, 1, 0.0));
    if (!lua_isyieldable(L)) return luaL_error(L, "wait() mozna wywolac tylko w skrypcie");
    lua_pushnumber(L, seconds);
    return lua_yield(L, 1);
}

int luaSpawn(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    const int nargs = lua_gettop(L) - 1;
    impl(L).spawn(L, nargs);
    return 0;
}

int luaDelay(lua_State* L) { // delay(s, fn) -> Connection
    const double seconds = std::max(0.0, luaL_checknumber(L, 1));
    Connection& c = connect(L, 2, EventKind::Timer, 0);
    c.next = impl(L).time + seconds;
    return 1;
}

int luaEvery(lua_State* L) { // every(s, fn) -> Connection
    const double seconds = luaL_checknumber(L, 1);
    if (seconds <= 0.0) return luaL_error(L, "every: odstep musi byc > 0");
    Connection& c = connect(L, 2, EventKind::Timer, 0);
    c.interval = seconds;
    c.next = impl(L).time + seconds;
    return 1;
}

unsigned queryKey(lua_State* L, int idx) {
    const std::string key = lower(luaL_checkstring(L, idx));
    const InputQuery& input = impl(L).input;
    return input ? input(key) : 0u;
}
int inputDown(lua_State* L) {
    lua_pushboolean(L, (queryKey(L, 1) & kInputDown) != 0);
    return 1;
}
int inputPressed(lua_State* L) {
    lua_pushboolean(L, (queryKey(L, 1) & kInputPressed) != 0);
    return 1;
}
int inputReleased(lua_State* L) {
    lua_pushboolean(L, (queryKey(L, 1) & kInputReleased) != 0);
    return 1;
}
int inputAxis(lua_State* L) { // input.axis("a", "d") -> -1, 0, 1
    const int negative = (queryKey(L, 1) & kInputDown) ? 1 : 0;
    const int positive = (queryKey(L, 2) & kInputDown) ? 1 : 0;
    lua_pushinteger(L, positive - negative);
    return 1;
}

// Przerywa petle bez wait(): sprawdzane co 10 000 instrukcji.
void budgetHook(lua_State* L, lua_Debug*) {
    if (Clock::now() > impl(L).deadline) luaL_error(L, "skrypt dziala zbyt dlugo bez wait() - przerwano");
}

void registerType(lua_State* L, const char* name, std::initializer_list<luaL_Reg> methods) {
    luaL_newmetatable(L, name);
    for (const luaL_Reg& r : methods) {
        lua_pushcfunction(L, r.func);
        lua_setfield(L, -2, r.name);
    }
    lua_pushstring(L, name);
    lua_setfield(L, -2, "__name");
    lua_pop(L, 1);
}

// Tabela-modul z funkcjami; zostaje na stosie.
void newModule(lua_State* L, std::initializer_list<luaL_Reg> functions) {
    lua_createtable(L, 0, static_cast<int>(functions.size()));
    for (const luaL_Reg& r : functions) {
        lua_pushcfunction(L, r.func);
        lua_setfield(L, -2, r.name);
    }
}

// Metatablica z __call (vec3(...), color(...)) dla modulu na szczycie stosu.
void setCallable(lua_State* L, lua_CFunction call) {
    lua_createtable(L, 0, 1);
    lua_pushcfunction(L, call);
    lua_setfield(L, -2, "__call");
    lua_setmetatable(L, -2);
}

void pushContact(lua_State* L, const physics::Contact& c) {
    lua_createtable(L, 0, 4);
    pushVec3(L, c.position);
    lua_setfield(L, -2, "position");
    pushVec3(L, c.normal);
    lua_setfield(L, -2, "normal");
    lua_pushnumber(L, c.speed);
    lua_setfield(L, -2, "speed");
    lua_pushboolean(L, !c.other.valid());
    lua_setfield(L, -2, "terrain");
}

} // namespace

// --- Impl ----------------------------------------------------------------------

bool ScriptEngine::Impl::resume(lua_State* co, int ref, int nargs, lua_State* from) {
    deadline = Clock::now() + kTimeBudget;
    int nres = 0;
    const int status = lua_resume(co, from, nargs, &nres);
    if (status == LUA_YIELD) {
        // wait(s) zwraca liczbe sekund.
        const double seconds = nres > 0 ? lua_tonumber(co, -1) : 0.0;
        lua_pop(co, nres);
        waiting.push_back({ref, time + seconds, time});
        return true;
    }
    if (status == LUA_OK) {
        lua_pop(co, nres);
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        return true;
    }
    const char* msg = lua_tostring(co, -1);
    lastError = msg ? msg : "nieznany blad";
    log::error("[Lua] {}", lastError);
    ++stats.errors;
    luaL_unref(L, LUA_REGISTRYINDEX, ref);
    return false;
}

bool ScriptEngine::Impl::spawn(lua_State* from, int nargs) {
    // Stos `from`: ... fn arg1..argN
    const int fnIndex = lua_gettop(from) - nargs;
    lua_State* co = lua_newthread(from);
    const int ref = luaL_ref(from, LUA_REGISTRYINDEX); // watek zostaje w rejestrze
    lua_pushvalue(from, fnIndex);
    for (int i = 1; i <= nargs; ++i) lua_pushvalue(from, fnIndex + i);
    lua_xmove(from, co, nargs + 1);
    lua_pop(from, nargs + 1);
    return resume(co, ref, nargs, from == L ? nullptr : from);
}

// --- ScriptEngine ---------------------------------------------------------------

ScriptEngine::ScriptEngine(scene::Scene& scene) : m_impl(std::make_unique<Impl>(scene)) {
    lua_State* L = luaL_newstate();
    if (!L) throw std::runtime_error("Lua: brak pamieci");
    m_impl->L = L;
    *static_cast<Impl**>(lua_getextraspace(L)) = m_impl.get();

    // Piaskownica: tylko bezpieczne biblioteki (bez io, os, package/require, debug).
    const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base},       {LUA_COLIBNAME, luaopen_coroutine},
                             {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string},
                             {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}};
    for (const luaL_Reg& lib : libs) {
        luaL_requiref(L, lib.name, lib.func, 1);
        lua_pop(L, 1);
    }
    for (const char* name : {"dofile", "loadfile"}) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }

    registerType(L, kVec3,
                 {{"__index", vecIndex}, {"__add", vecAdd}, {"__sub", vecSub}, {"__mul", vecMul}, {"__div", vecDiv},
                  {"__unm", vecUnm}, {"__eq", vecEq}, {"__tostring", vecToString}});
    registerType(L, kQuat, {{"__index", quatIndex}, {"__mul", quatMul}, {"__eq", quatEq}, {"__tostring", quatToString}});
    registerType(L, kColor, {{"__index", colorIndex}, {"__eq", colorEq}, {"__tostring", colorToString}});
    registerType(L, kObject,
                 {{"__index", objIndex}, {"__newindex", objNewIndex}, {"__eq", objEq}, {"__tostring", objToString}});
    registerType(L, kAttrs, {{"__index", attrsIndex}, {"__newindex", attrsNewIndex}, {"__pairs", attrsPairs}});
    registerType(L, kConnection, {{"__index", connectionIndex}});
    registerType(L, kPlayer, {{"__index", playerIndex}, {"__newindex", playerNewIndex}});

    lua_register(L, "print", luaPrint);
    lua_register(L, "wait", luaWait);
    lua_register(L, "spawn", luaSpawn);
    lua_register(L, "delay", luaDelay);
    lua_register(L, "every", luaEvery);

    newModule(L, {{"info", luaPrint}, {"warn", logWarn}, {"error", logError}});
    lua_setglobal(L, "log");

    // vec3(x, y, z) + stale kierunkow ("przod" = -Z jak w kamerze).
    lua_newtable(L);
    const std::pair<const char*, glm::dvec3> vecConstants[] = {
        {"zero", glm::dvec3(0)},   {"one", glm::dvec3(1)},     {"up", {0, 1, 0}},      {"down", {0, -1, 0}},
        {"right", {1, 0, 0}},      {"left", {-1, 0, 0}},       {"forward", {0, 0, -1}}, {"back", {0, 0, 1}}};
    for (const auto& [name, v] : vecConstants) {
        pushVec3(L, v);
        lua_setfield(L, -2, name);
    }
    setCallable(L, vecCall);
    lua_setglobal(L, "vec3");

    newModule(L, {{"euler", quatEuler}, {"axis", quatAxis}, {"lookAt", quatLookAt}});
    pushQuat(L, glm::dquat(1.0, 0.0, 0.0, 0.0));
    lua_setfield(L, -2, "identity");
    lua_setglobal(L, "quat");

    newModule(L, {{"rgb", colorRgb}, {"hex", colorHex}, {"hsv", colorHsv}});
    const std::pair<const char*, glm::vec3> colorConstants[] = {
        {"white", {1, 1, 1}},       {"black", {0, 0, 0}},       {"gray", {0.5f, 0.5f, 0.5f}},
        {"red", {0.9f, 0.15f, 0.15f}}, {"green", {0.2f, 0.75f, 0.3f}}, {"blue", {0.2f, 0.45f, 0.95f}},
        {"yellow", {1.0f, 0.85f, 0.15f}}, {"orange", {1.0f, 0.55f, 0.1f}}, {"purple", {0.6f, 0.3f, 0.85f}}};
    for (const auto& [name, c] : colorConstants) {
        pushColor(L, c);
        lua_setfield(L, -2, name);
    }
    setCallable(L, colorCall);
    lua_setglobal(L, "color");

    newModule(L, {{"find", sceneFind},
                  {"findAll", sceneFindAll},
                  {"children", sceneChildren},
                  {"create", sceneCreate},
                  {"raycast", sceneRaycast},
                  {"on", sceneOn}});
    lua_createtable(L, 0, 2);
    lua_pushcfunction(L, sceneIndex);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, sceneNewIndex);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "scene");

    newModule(L, {{"down", inputDown}, {"pressed", inputPressed}, {"released", inputReleased}, {"axis", inputAxis}});
    lua_setglobal(L, "input");

    // time.now / time.delta / time.frame - aktualizowane w update().
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, 0.0);
    lua_setfield(L, -2, "now");
    lua_pushnumber(L, 0.0);
    lua_setfield(L, -2, "delta");
    lua_pushinteger(L, 0);
    lua_setfield(L, -2, "frame");
    lua_pushvalue(L, -1);
    m_impl->timeTableRef = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_setglobal(L, "time");

    lua_sethook(L, budgetHook, LUA_MASKCOUNT, 10000);
}

ScriptEngine::~ScriptEngine() {
    if (m_impl->L) lua_close(m_impl->L);
}

void ScriptEngine::setPhysics(physics::PhysicsWorld* physics) { m_impl->physics = physics; }

void ScriptEngine::setPlayer(UUID object, UUID body) {
    lua_State* L = m_impl->L;
    m_impl->playerObject = object;
    m_impl->playerBody = body;
    if (object.valid()) {
        lua_newuserdatauv(L, 1, 0);
        luaL_setmetatable(L, kPlayer);
    } else {
        lua_pushnil(L);
    }
    lua_setglobal(L, "player");
}

void ScriptEngine::setInput(InputQuery query) { m_impl->input = std::move(query); }

void ScriptEngine::start() {
    // Kopia listy: skrypt moze tworzyc i usuwac obiekty juz w trakcie startu.
    std::vector<UUID> scripts;
    for (auto [handle, script] : m_impl->scene.registry().view<scene::ScriptComponent>().each()) {
        if (script.enabled) scripts.push_back(m_impl->scene.wrap(handle).id());
    }
    for (UUID id : scripts) {
        Entity e = m_impl->scene.findById(id);
        if (!e) continue;
        const Entity parent = e.parent();
        const std::string chunkName = (parent ? parent.name() + "." : std::string()) + e.name();
        const std::string source = e.get<scene::ScriptComponent>().source; // kopia - skrypt moze zmienic scene
        run(source, chunkName, e);
        ++m_impl->stats.scriptsStarted;
    }
}

bool ScriptEngine::run(const std::string& code, const std::string& chunkName, Entity script) {
    lua_State* L = m_impl->L;
    const std::string name = "=" + chunkName;
    if (luaL_loadbuffer(L, code.data(), code.size(), name.c_str()) != LUA_OK) {
        m_impl->lastError = lua_tostring(L, -1);
        log::error("[Lua] {}", m_impl->lastError);
        ++m_impl->stats.errors;
        lua_pop(L, 1);
        return false;
    }

    // Wlasne srodowisko skryptu: zmienne globalne skryptu nie mieszaja sie miedzy skryptami,
    // a odczyt nieznanych nazw trafia do wspolnych globalnych (_G).
    lua_newtable(L);
    if (script.valid()) {
        pushObject(L, script);
        lua_setfield(L, -2, "script");
        pushObject(L, script.parent());
        lua_setfield(L, -2, "self");
    }
    lua_newtable(L);
    lua_pushglobaltable(L);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setupvalue(L, -2, 1); // _ENV funkcji glownej

    return m_impl->spawn(L, 0);
}

void ScriptEngine::fireContacts(const std::vector<physics::Contact>& contacts) {
    if (contacts.empty()) return;
    Impl& s = *m_impl;
    lua_State* L = s.L;
    const std::vector<Connection> connections = s.connections;
    for (const physics::Contact& contact : contacts) {
        const EventKind kind = contact.began ? EventKind::Touch : EventKind::TouchEnd;
        for (const Connection& c : connections) {
            if (c.kind != kind || c.target != contact.part.value()) continue;
            // Wczesniejszy callback mogl odlaczyc polaczenie albo usunac obiekt.
            if (!s.findConnection(c.id) || !s.scene.findById(contact.part)) continue;
            const Entity other = s.scene.findById(contact.other);
            if (contact.other.valid() && !other) continue; // drugi obiekt juz nie istnieje
            lua_rawgeti(L, LUA_REGISTRYINDEX, c.fnRef);
            pushObject(L, other); // nil = teren
            if (contact.began) {
                pushContact(L, contact);
                s.spawn(L, 2);
            } else {
                s.spawn(L, 1);
            }
        }
    }
}

void ScriptEngine::update(double dt) {
    Impl& s = *m_impl;
    lua_State* L = s.L;
    s.time += dt;
    s.dt = dt;
    ++s.frame;

    lua_rawgeti(L, LUA_REGISTRYINDEX, s.timeTableRef);
    lua_pushnumber(L, s.time);
    lua_setfield(L, -2, "now");
    lua_pushnumber(L, dt);
    lua_setfield(L, -2, "delta");
    lua_pushinteger(L, static_cast<lua_Integer>(s.frame));
    lua_setfield(L, -2, "frame");
    lua_pop(L, 1);

    // 1) Wznow watki, ktorych wait() minal.
    std::vector<WaitingThread> ready;
    std::erase_if(s.waiting, [&](const WaitingThread& w) {
        if (w.wakeTime > s.time) return false;
        ready.push_back(w);
        return true;
    });
    for (const WaitingThread& w : ready) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, w.ref);
        lua_State* co = lua_tothread(L, -1);
        lua_pop(L, 1);
        lua_pushnumber(co, s.time - w.startTime); // wait zwraca faktyczny czas czekania
        s.resume(co, w.ref, 1, nullptr);
    }

    // 2) Timery, zdarzenia "destroy" (obiekt zniknal od ostatniej klatki) i "update".
    const std::vector<Connection> connections = s.connections;
    for (const Connection& c : connections) {
        Connection* live = s.findConnection(c.id);
        if (!live) continue;
        switch (c.kind) {
        case EventKind::Timer: {
            if (c.next > s.time) break;
            lua_rawgeti(L, LUA_REGISTRYINDEX, c.fnRef);
            if (c.interval > 0.0) live->next = std::max(c.next + c.interval, s.time);
            else s.deactivate(*live); // fnRef wciaz na stosie, rejestr zwolniony - funkcja zyje do wywolania
            s.spawn(L, 0);
            break;
        }
        case EventKind::Destroy:
            if (s.scene.findById(UUID(c.target))) break;
            lua_rawgeti(L, LUA_REGISTRYINDEX, c.fnRef);
            s.deactivate(*live);
            s.spawn(L, 0);
            break;
        case EventKind::Touch:
        case EventKind::TouchEnd:
            if (!s.scene.findById(UUID(c.target))) s.deactivate(*live);
            break;
        case EventKind::Update:
            lua_rawgeti(L, LUA_REGISTRYINDEX, c.fnRef);
            lua_pushnumber(L, dt);
            s.spawn(L, 1);
            break;
        }
    }
    std::erase_if(s.connections, [](const Connection& c) { return !c.active; });

    s.stats.waitingThreads = s.waiting.size();
    s.stats.updateConnections = static_cast<std::size_t>(std::count_if(
        s.connections.begin(), s.connections.end(), [](const Connection& c) { return c.kind == EventKind::Update; }));
    s.stats.eventConnections = s.connections.size() - s.stats.updateConnections;
}

const ScriptStats& ScriptEngine::stats() const { return m_impl->stats; }
const std::string& ScriptEngine::lastError() const { return m_impl->lastError; }
double ScriptEngine::time() const { return m_impl->time; }

} // namespace kaput::scripting
