#include "kaput/scripting/ScriptEngine.h"

#include "kaput/core/Log.h"
#include "kaput/physics/PhysicsWorld.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <initializer_list>
#include <stdexcept>
#include <string_view>
#include <vector>

// Lua jest kompilowana jako C++ (zob. cmake/Dependencies.cmake) - bez extern "C".
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

namespace kaput::scripting {

using scene::Entity;
using Clock = std::chrono::steady_clock;

namespace {

constexpr const char* kVector3 = "kaput.Vector3";
constexpr const char* kColor3 = "kaput.Color3";
constexpr const char* kInstance = "kaput.Instance";
constexpr const char* kSignal = "kaput.Signal";
constexpr const char* kConnection = "kaput.Connection";

constexpr std::uint64_t kWorkspaceId = 0; // Instance "workspace" (korzen sceny)
constexpr auto kTimeBudget = std::chrono::seconds(1);

struct WaitingThread {
    int ref;
    double wakeTime;
    double startTime;
};

// Zrodlo zdarzenia: RunService.Heartbeat albo part.Touched (target = UUID Partu).
enum class SignalKind : std::uint8_t { Heartbeat, Touched };

struct SignalRef {
    SignalKind kind;
    std::uint64_t target;
};

struct Connection {
    int id;
    int fnRef;
    bool connected = true;
    SignalKind kind = SignalKind::Heartbeat;
    std::uint64_t target = 0;
};

} // namespace

struct ScriptEngine::Impl {
    scene::Scene& scene;
    lua_State* L = nullptr;
    double time = 0.0;
    std::vector<WaitingThread> waiting;
    std::vector<Connection> connections; // Heartbeat + Touched
    int nextConnectionId = 1;
    physics::PhysicsWorld* physics = nullptr;
    ScriptStats stats;
    std::string lastError;
    Clock::time_point deadline{};

    explicit Impl(scene::Scene& s) : scene(s) {}

    // Wznawia watek; zwraca false przy bledzie. Watek jest trzymany w rejestrze pod `ref`.
    bool resume(lua_State* co, int ref, int nargs, lua_State* from);
    // Uruchamia funkcje ze szczytu stosu L (z nargs argumentami nad nia) w nowym watku.
    bool spawn(lua_State* L, int nargs);
    [[nodiscard]] bool isConnected(int id) const {
        return std::any_of(connections.begin(), connections.end(),
                           [&](const Connection& c) { return c.id == id && c.connected; });
    }
};

namespace {

ScriptEngine::Impl& impl(lua_State* L) { return **static_cast<ScriptEngine::Impl**>(lua_getextraspace(L)); }

// --- Vector3 -----------------------------------------------------------------

void pushVector3(lua_State* L, const glm::dvec3& v) {
    auto* p = static_cast<glm::dvec3*>(lua_newuserdatauv(L, sizeof(glm::dvec3), 0));
    *p = v;
    luaL_setmetatable(L, kVector3);
}

glm::dvec3 checkVector3(lua_State* L, int idx) { return *static_cast<glm::dvec3*>(luaL_checkudata(L, idx, kVector3)); }

glm::dvec3* testVector3(lua_State* L, int idx) { return static_cast<glm::dvec3*>(luaL_testudata(L, idx, kVector3)); }

int vecNew(lua_State* L) {
    pushVector3(L, {luaL_optnumber(L, 1, 0.0), luaL_optnumber(L, 2, 0.0), luaL_optnumber(L, 3, 0.0)});
    return 1;
}

int vecDot(lua_State* L) {
    lua_pushnumber(L, glm::dot(checkVector3(L, 1), checkVector3(L, 2)));
    return 1;
}

int vecCross(lua_State* L) {
    pushVector3(L, glm::cross(checkVector3(L, 1), checkVector3(L, 2)));
    return 1;
}

int vecLerp(lua_State* L) {
    const glm::dvec3 a = checkVector3(L, 1), b = checkVector3(L, 2);
    pushVector3(L, a + (b - a) * luaL_checknumber(L, 3));
    return 1;
}

int vecIndex(lua_State* L) {
    const glm::dvec3 v = checkVector3(L, 1);
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "X") lua_pushnumber(L, v.x);
    else if (key == "Y") lua_pushnumber(L, v.y);
    else if (key == "Z") lua_pushnumber(L, v.z);
    else if (key == "Magnitude") lua_pushnumber(L, glm::length(v));
    else if (key == "Unit") pushVector3(L, glm::length(v) > 0.0 ? glm::normalize(v) : v);
    else if (key == "Dot") lua_pushcfunction(L, vecDot);
    else if (key == "Cross") lua_pushcfunction(L, vecCross);
    else if (key == "Lerp") lua_pushcfunction(L, vecLerp);
    else return luaL_error(L, "Vector3 nie ma pola '%s'", key.data());
    return 1;
}

int vecAdd(lua_State* L) {
    pushVector3(L, checkVector3(L, 1) + checkVector3(L, 2));
    return 1;
}
int vecSub(lua_State* L) {
    pushVector3(L, checkVector3(L, 1) - checkVector3(L, 2));
    return 1;
}
int vecMul(lua_State* L) {
    const glm::dvec3* a = testVector3(L, 1);
    const glm::dvec3* b = testVector3(L, 2);
    if (a && b) pushVector3(L, *a * *b);
    else if (a) pushVector3(L, *a * luaL_checknumber(L, 2));
    else pushVector3(L, luaL_checknumber(L, 1) * checkVector3(L, 2));
    return 1;
}
int vecDiv(lua_State* L) {
    const glm::dvec3 a = checkVector3(L, 1);
    if (const glm::dvec3* b = testVector3(L, 2)) pushVector3(L, a / *b);
    else pushVector3(L, a / luaL_checknumber(L, 2));
    return 1;
}
int vecUnm(lua_State* L) {
    pushVector3(L, -checkVector3(L, 1));
    return 1;
}
int vecEq(lua_State* L) {
    lua_pushboolean(L, checkVector3(L, 1) == checkVector3(L, 2));
    return 1;
}
int vecToString(lua_State* L) {
    const glm::dvec3 v = checkVector3(L, 1);
    lua_pushfstring(L, "%f, %f, %f", v.x, v.y, v.z);
    return 1;
}

// --- Color3 ------------------------------------------------------------------

void pushColor3(lua_State* L, const glm::vec3& c) {
    auto* p = static_cast<glm::vec3*>(lua_newuserdatauv(L, sizeof(glm::vec3), 0));
    *p = c;
    luaL_setmetatable(L, kColor3);
}

glm::vec3 checkColor3(lua_State* L, int idx) { return *static_cast<glm::vec3*>(luaL_checkudata(L, idx, kColor3)); }

int colorNew(lua_State* L) {
    pushColor3(L, {static_cast<float>(luaL_optnumber(L, 1, 0.0)), static_cast<float>(luaL_optnumber(L, 2, 0.0)),
                   static_cast<float>(luaL_optnumber(L, 3, 0.0))});
    return 1;
}
int colorFromRGB(lua_State* L) {
    pushColor3(L, glm::vec3(static_cast<float>(luaL_optnumber(L, 1, 0.0)), static_cast<float>(luaL_optnumber(L, 2, 0.0)),
                            static_cast<float>(luaL_optnumber(L, 3, 0.0))) /
                      255.0f);
    return 1;
}
int colorIndex(lua_State* L) {
    const glm::vec3 c = checkColor3(L, 1);
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "R") lua_pushnumber(L, c.r);
    else if (key == "G") lua_pushnumber(L, c.g);
    else if (key == "B") lua_pushnumber(L, c.b);
    else return luaL_error(L, "Color3 nie ma pola '%s'", key.data());
    return 1;
}
int colorEq(lua_State* L) {
    lua_pushboolean(L, checkColor3(L, 1) == checkColor3(L, 2));
    return 1;
}
int colorToString(lua_State* L) {
    const glm::vec3 c = checkColor3(L, 1);
    lua_pushfstring(L, "%f, %f, %f", static_cast<double>(c.r), static_cast<double>(c.g), static_cast<double>(c.b));
    return 1;
}

// --- Instance (obiekt sceny) -------------------------------------------------
// Userdata trzyma tylko UUID: obiekt moze zostac usuniety, a skrypt nadal miec do niego odwolanie.

void pushInstance(lua_State* L, std::uint64_t id) {
    auto* p = static_cast<std::uint64_t*>(lua_newuserdatauv(L, sizeof(std::uint64_t), 0));
    *p = id;
    luaL_setmetatable(L, kInstance);
}

void pushInstance(lua_State* L, Entity e) { pushInstance(L, e.valid() ? e.id().value() : kWorkspaceId); }

std::uint64_t checkInstanceId(lua_State* L, int idx) {
    return *static_cast<std::uint64_t*>(luaL_checkudata(L, idx, kInstance));
}

// Zwraca encje albo pusty uchwyt dla workspace. Usuniety obiekt -> blad Lua.
Entity checkEntity(lua_State* L, int idx, bool allowWorkspace) {
    const std::uint64_t id = checkInstanceId(L, idx);
    if (id == kWorkspaceId) {
        if (!allowWorkspace) luaL_error(L, "tej operacji nie mozna wykonac na workspace");
        return {};
    }
    Entity e = impl(L).scene.findById(UUID(id));
    if (!e) luaL_error(L, "obiekt zostal usuniety (Destroy)");
    return e;
}

const std::vector<entt::entity>& childrenOf(lua_State* L, Entity e) {
    return e.valid() ? e.children() : impl(L).scene.roots();
}

int instDestroy(lua_State* L) {
    Entity e = checkEntity(L, 1, false);
    impl(L).scene.destroyEntity(e);
    return 0;
}

int instClone(lua_State* L) {
    Entity e = checkEntity(L, 1, false);
    pushInstance(L, impl(L).scene.duplicate(e));
    return 1;
}

int instFindFirstChild(lua_State* L) {
    Entity e = checkEntity(L, 1, true);
    const std::string_view name = luaL_checkstring(L, 2);
    for (entt::entity child : childrenOf(L, e)) {
        Entity c = impl(L).scene.wrap(child);
        if (c.name() == name) {
            pushInstance(L, c);
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int instGetChildren(lua_State* L) {
    Entity e = checkEntity(L, 1, true);
    const auto& children = childrenOf(L, e);
    lua_createtable(L, static_cast<int>(children.size()), 0);
    int i = 1;
    for (entt::entity child : children) {
        pushInstance(L, impl(L).scene.wrap(child));
        lua_rawseti(L, -2, i++);
    }
    return 1;
}

const char* classNameOf(Entity e) { return e.valid() ? scene::className(e.objectClass()) : "Workspace"; }

int instIsA(lua_State* L) {
    Entity e = checkEntity(L, 1, true);
    const std::string_view name = luaL_checkstring(L, 2);
    const std::string_view cls = classNameOf(e);
    lua_pushboolean(L, name == cls || name == "Instance" || (cls == "Part" && name == "BasePart"));
    return 1;
}

void pushSignal(lua_State* L, SignalKind kind, std::uint64_t target) {
    auto* p = static_cast<SignalRef*>(lua_newuserdatauv(L, sizeof(SignalRef), 0));
    *p = {kind, target};
    luaL_setmetatable(L, kSignal);
}

int instApplyImpulse(lua_State* L) {
    Entity e = checkEntity(L, 1, false);
    const glm::dvec3 impulse = checkVector3(L, 2);
    if (impl(L).physics) impl(L).physics->applyImpulse(e.id(), impulse);
    return 0;
}

int instIndex(lua_State* L) {
    const std::string_view key = luaL_checkstring(L, 2);
    // Metody (dzialaja tez dla workspace).
    lua_CFunction method = nullptr;
    if (key == "Destroy") method = instDestroy;
    else if (key == "Clone") method = instClone;
    else if (key == "FindFirstChild") method = instFindFirstChild;
    else if (key == "GetChildren") method = instGetChildren;
    else if (key == "IsA") method = instIsA;
    if (method) {
        lua_pushcfunction(L, method);
        return 1;
    }

    if (checkInstanceId(L, 1) == kWorkspaceId) {
        if (key == "Name") lua_pushstring(L, "Workspace");
        else if (key == "ClassName") lua_pushstring(L, "Workspace");
        else if (key == "Parent") lua_pushnil(L);
        else return luaL_error(L, "workspace nie ma pola '%s'", key.data());
        return 1;
    }

    Entity e = checkEntity(L, 1, false);
    scene::Scene& scene = impl(L).scene;
    auto* part = e.has<scene::PartComponent>() ? &e.get<scene::PartComponent>() : nullptr;
    auto* script = e.has<scene::ScriptComponent>() ? &e.get<scene::ScriptComponent>() : nullptr;

    if (key == "Name") lua_pushstring(L, e.name().c_str());
    else if (key == "ClassName") lua_pushstring(L, classNameOf(e));
    else if (key == "Parent") pushInstance(L, e.parent());
    else if (key == "Position") pushVector3(L, glm::dvec3(scene.worldMatrix(e)[3]));
    else if (key == "Size") pushVector3(L, e.transform().scale);
    else if (key == "Rotation") pushVector3(L, glm::degrees(glm::eulerAngles(e.transform().rotation)));
    else if (key == "Color" && part) pushColor3(L, part->color);
    else if (key == "Shape" && part) lua_pushstring(L, std::string(geometry::primitiveName(part->shape)).c_str());
    else if (key == "Enabled" && script) lua_pushboolean(L, script->enabled);
    else if (key == "Anchored" && part) lua_pushboolean(L, part->anchored);
    else if (key == "CanCollide" && part) lua_pushboolean(L, part->canCollide);
    else if ((key == "Velocity" || key == "AssemblyLinearVelocity") && part)
        pushVector3(L, impl(L).physics ? impl(L).physics->linearVelocity(e.id()) : glm::dvec3(0.0));
    else if (key == "Touched" && part) pushSignal(L, SignalKind::Touched, e.id().value());
    else if (key == "ApplyImpulse" && part) lua_pushcfunction(L, instApplyImpulse);
    else return luaL_error(L, "%s '%s' nie ma pola '%s'", classNameOf(e), e.name().c_str(), key.data());
    return 1;
}

int instNewIndex(lua_State* L) {
    Entity e = checkEntity(L, 1, false);
    const std::string_view key = luaL_checkstring(L, 2);
    scene::Scene& scene = impl(L).scene;
    const bool isPart = e.has<scene::PartComponent>();

    if (key == "Name") {
        e.name() = luaL_checkstring(L, 3);
    } else if (key == "Parent") {
        // nil = bezposrednio w workspace (w tym silniku obiekty zawsze naleza do sceny).
        Entity parent = lua_isnil(L, 3) ? Entity{} : checkEntity(L, 3, true);
        if (!scene.setParent(e, parent)) luaL_error(L, "nie mozna ustawic rodzica (cykl w hierarchii)");
    } else if (key == "Position") {
        glm::dmat4 world = scene.worldMatrix(e);
        world[3] = glm::dvec4(checkVector3(L, 3), 1.0);
        scene.setWorldMatrix(e, world);
    } else if (key == "Size") {
        e.transform().scale = glm::max(checkVector3(L, 3), glm::dvec3(0.001));
    } else if (key == "Rotation") {
        e.transform().rotation = glm::dquat(glm::radians(checkVector3(L, 3)));
    } else if (key == "Color" && isPart) {
        e.get<scene::PartComponent>().color = checkColor3(L, 3);
    } else if (key == "Shape" && isPart) {
        geometry::PrimitiveShape shape{};
        if (!geometry::primitiveFromName(luaL_checkstring(L, 3), shape)) luaL_error(L, "nieznany ksztalt");
        e.get<scene::PartComponent>().shape = shape;
    } else if (key == "Enabled" && e.has<scene::ScriptComponent>()) {
        e.get<scene::ScriptComponent>().enabled = lua_toboolean(L, 3);
    } else if (key == "Anchored" && isPart) {
        e.get<scene::PartComponent>().anchored = lua_toboolean(L, 3);
    } else if (key == "CanCollide" && isPart) {
        e.get<scene::PartComponent>().canCollide = lua_toboolean(L, 3);
    } else if ((key == "Velocity" || key == "AssemblyLinearVelocity") && isPart) {
        const glm::dvec3 v = checkVector3(L, 3);
        if (impl(L).physics) impl(L).physics->setLinearVelocity(e.id(), v);
    } else {
        return luaL_error(L, "nie mozna ustawic pola '%s'", key.data());
    }
    return 0;
}

int instEq(lua_State* L) {
    lua_pushboolean(L, checkInstanceId(L, 1) == checkInstanceId(L, 2));
    return 1;
}

int instToString(lua_State* L) {
    const std::uint64_t id = checkInstanceId(L, 1);
    if (id == kWorkspaceId) {
        lua_pushstring(L, "Workspace");
        return 1;
    }
    Entity e = impl(L).scene.findById(UUID(id));
    lua_pushstring(L, e ? e.name().c_str() : "<usuniety>");
    return 1;
}

int instanceNew(lua_State* L) {
    const std::string_view cls = luaL_checkstring(L, 1);
    Entity parent = lua_isnoneornil(L, 2) ? Entity{} : checkEntity(L, 2, true);
    scene::Scene& scene = impl(L).scene;
    Entity e;
    if (cls == "Part") {
        e = scene.createPart("Part", geometry::PrimitiveShape::Block, parent);
        e.transform().scale = {4.0, 1.0, 2.0};
        e.get<scene::PartComponent>().anchored = false; // jak w Roblox: nowy Part spada
    } else if (cls == "Folder") {
        e = scene.createEntity("Folder", parent);
    } else {
        return luaL_error(L, "Instance.new: nieznana klasa '%s' (dostepne: Part, Folder)", cls.data());
    }
    pushInstance(L, e);
    return 1;
}

// --- Signal (RunService.Heartbeat, part.Touched) i Connection ---------------------

int connectionDisconnect(lua_State* L) {
    const int id = *static_cast<int*>(luaL_checkudata(L, 1, kConnection));
    for (Connection& c : impl(L).connections) {
        if (c.id == id && c.connected) {
            c.connected = false;
            luaL_unref(L, LUA_REGISTRYINDEX, c.fnRef);
        }
    }
    return 0;
}

int connectionIndex(lua_State* L) {
    const int id = *static_cast<int*>(luaL_checkudata(L, 1, kConnection));
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "Disconnect") {
        lua_pushcfunction(L, connectionDisconnect);
    } else if (key == "Connected") {
        bool connected = false;
        for (const Connection& c : impl(L).connections) connected |= (c.id == id && c.connected);
        lua_pushboolean(L, connected);
    } else {
        return luaL_error(L, "Connection nie ma pola '%s'", key.data());
    }
    return 1;
}

int signalConnect(lua_State* L) {
    const SignalRef signal = *static_cast<SignalRef*>(luaL_checkudata(L, 1, kSignal));
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    ScriptEngine::Impl& self = impl(L);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    const int id = self.nextConnectionId++;
    self.connections.push_back({id, ref, true, signal.kind, signal.target});

    auto* p = static_cast<int*>(lua_newuserdatauv(L, sizeof(int), 0));
    *p = id;
    luaL_setmetatable(L, kConnection);
    return 1;
}

int signalIndex(lua_State* L) {
    const std::string_view key = luaL_checkstring(L, 2);
    if (key == "Connect") {
        lua_pushcfunction(L, signalConnect);
        return 1;
    }
    return luaL_error(L, "Signal nie ma pola '%s'", key.data());
}

// --- globalne: print, warn, time, task.* ---------------------------------------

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

int luaWarn(lua_State* L) {
    log::warn("[Lua] {}", joinArgs(L));
    return 0;
}

int luaTime(lua_State* L) {
    lua_pushnumber(L, impl(L).time);
    return 1;
}

int taskWait(lua_State* L) {
    const double seconds = std::max(0.0, luaL_optnumber(L, 1, 0.0));
    if (!lua_isyieldable(L)) return luaL_error(L, "task.wait mozna wywolac tylko w skrypcie");
    lua_pushnumber(L, seconds);
    return lua_yield(L, 1);
}

int taskSpawn(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    const int nargs = lua_gettop(L) - 1;
    impl(L).spawn(L, nargs);
    return 0;
}

// Przerywa petle bez task.wait(): sprawdzane co 10 000 instrukcji.
void budgetHook(lua_State* L, lua_Debug*) {
    if (Clock::now() > impl(L).deadline) luaL_error(L, "skrypt dziala zbyt dlugo bez task.wait() - przerwano");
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

} // namespace

// --- Impl ----------------------------------------------------------------------

bool ScriptEngine::Impl::resume(lua_State* co, int ref, int nargs, lua_State* from) {
    deadline = Clock::now() + kTimeBudget;
    int nres = 0;
    const int status = lua_resume(co, from, nargs, &nres);
    if (status == LUA_YIELD) {
        // task.wait(s) zwraca liczbe sekund.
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

    registerType(L, kVector3,
                 {{"__index", vecIndex}, {"__add", vecAdd}, {"__sub", vecSub}, {"__mul", vecMul}, {"__div", vecDiv},
                  {"__unm", vecUnm}, {"__eq", vecEq}, {"__tostring", vecToString}});
    registerType(L, kColor3, {{"__index", colorIndex}, {"__eq", colorEq}, {"__tostring", colorToString}});
    registerType(L, kInstance,
                 {{"__index", instIndex}, {"__newindex", instNewIndex}, {"__eq", instEq}, {"__tostring", instToString}});
    registerType(L, kSignal, {{"__index", signalIndex}});
    registerType(L, kConnection, {{"__index", connectionIndex}});

    lua_register(L, "print", luaPrint);
    lua_register(L, "warn", luaWarn);
    lua_register(L, "time", luaTime);

    // Vector3 = { new = ..., zero = ..., one = ... }
    lua_newtable(L);
    lua_pushcfunction(L, vecNew);
    lua_setfield(L, -2, "new");
    pushVector3(L, glm::dvec3(0.0));
    lua_setfield(L, -2, "zero");
    pushVector3(L, glm::dvec3(1.0));
    lua_setfield(L, -2, "one");
    lua_setglobal(L, "Vector3");

    lua_newtable(L);
    lua_pushcfunction(L, colorNew);
    lua_setfield(L, -2, "new");
    lua_pushcfunction(L, colorFromRGB);
    lua_setfield(L, -2, "fromRGB");
    lua_setglobal(L, "Color3");

    lua_newtable(L);
    lua_pushcfunction(L, instanceNew);
    lua_setfield(L, -2, "new");
    lua_setglobal(L, "Instance");

    lua_newtable(L);
    lua_pushcfunction(L, taskWait);
    lua_setfield(L, -2, "wait");
    lua_pushcfunction(L, taskSpawn);
    lua_setfield(L, -2, "spawn");
    lua_setglobal(L, "task");

    pushInstance(L, kWorkspaceId);
    lua_setglobal(L, "workspace");

    // RunService = { Heartbeat = Signal }, game:GetService("RunService"/"Workspace").
    lua_newtable(L);
    pushSignal(L, SignalKind::Heartbeat, 0);
    lua_setfield(L, -2, "Heartbeat");
    lua_setglobal(L, "RunService");
    luaL_dostring(L, R"(
        game = {}
        function game:GetService(name)
            if name == "RunService" then return RunService end
            if name == "Workspace" then return workspace end
            error("nieznany serwis: " .. tostring(name), 2)
        end
        game.Workspace = workspace
    )");

    lua_sethook(L, budgetHook, LUA_MASKCOUNT, 10000);
}

ScriptEngine::~ScriptEngine() {
    if (m_impl->L) lua_close(m_impl->L);
}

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
        pushInstance(L, script);
        lua_setfield(L, -2, "script");
    }
    lua_newtable(L);
    lua_pushglobaltable(L);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setupvalue(L, -2, 1); // _ENV funkcji glownej

    return m_impl->spawn(L, 0);
}

void ScriptEngine::update(double dt) {
    Impl& s = *m_impl;
    lua_State* L = s.L;
    s.time += dt;

    // 1) Wznow watki, ktorych task.wait() minal.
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
        lua_pushnumber(co, s.time - w.startTime); // task.wait zwraca faktyczny czas czekania
        s.resume(co, w.ref, 1, nullptr);
    }

    // 2) RunService.Heartbeat(dt) - kazde wywolanie w osobnym watku (moze uzyc task.wait).
    // Polaczenia Touched usunietych Partow znikaja razem z nimi.
    std::erase_if(s.connections, [&](const Connection& c) {
        const bool dead = !c.connected || (c.kind == SignalKind::Touched && !s.scene.findById(UUID(c.target)));
        if (dead && c.connected) luaL_unref(L, LUA_REGISTRYINDEX, c.fnRef);
        return dead;
    });
    const std::vector<Connection> connections = s.connections;
    for (const Connection& c : connections) {
        if (c.kind != SignalKind::Heartbeat || !s.isConnected(c.id)) continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, c.fnRef);
        lua_pushnumber(L, dt);
        s.spawn(L, 1);
    }

    s.stats.waitingThreads = s.waiting.size();
    s.stats.heartbeatConnections = static_cast<std::size_t>(std::count_if(
        s.connections.begin(), s.connections.end(), [](const Connection& c) { return c.kind == SignalKind::Heartbeat; }));
    s.stats.touchedConnections = s.connections.size() - s.stats.heartbeatConnections;
}

void ScriptEngine::setPhysics(physics::PhysicsWorld* physics) { m_impl->physics = physics; }

void ScriptEngine::fireTouched(const std::vector<physics::Contact>& contacts) {
    Impl& s = *m_impl;
    lua_State* L = s.L;
    const std::vector<Connection> connections = s.connections;
    for (const physics::Contact& contact : contacts) {
        for (const Connection& c : connections) {
            if (c.kind != SignalKind::Touched || c.target != contact.part.value()) continue;
            // Wczesniejszy callback mogl odlaczyc polaczenie albo usunac ktorys z obiektow.
            if (!s.isConnected(c.id) || !s.scene.findById(contact.part)) continue;
            const Entity other = s.scene.findById(contact.other);
            if (!other) continue;
            lua_rawgeti(L, LUA_REGISTRYINDEX, c.fnRef);
            pushInstance(L, other);
            s.spawn(L, 1);
        }
    }
}

const ScriptStats& ScriptEngine::stats() const { return m_impl->stats; }
const std::string& ScriptEngine::lastError() const { return m_impl->lastError; }
double ScriptEngine::time() const { return m_impl->time; }

} // namespace kaput::scripting
