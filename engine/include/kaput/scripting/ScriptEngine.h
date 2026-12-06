#pragma once

// Silnik skryptow Lua 5.4 z wlasnym API kaputengin ("Kaput Lua API"):
//
//   local crate = self                                  -- obiekt, do ktorego nalezy skrypt
//   crate.color = color.hex("#ff8040")
//   crate:on("touch", function(other, contact)
//       if contact.speed > 5 then log.info("mocne uderzenie w", other) end
//   end)
//   scene.on("update", function(dt)
//       crate:rotate(vec3.up, 90 * dt)
//   end)
//   wait(2)
//   scene.create("Part", { position = crate.position + vec3(0, 5, 0), color = color.red })
//
// Pelny opis: docs/SCRIPTING.md, definicje typow dla edytorow (LuaLS): docs/api/kaput.lua.
// Skrypty dzialaja w piaskownicy (bez io/os/require), kazdy w osobnym srodowisku (_ENV).
// Bledy trafiaja do logu i nie przerywaja gry. Petla bez wait() jest przerywana po ~1 s.
//
// Uzycie: utworz ScriptEngine dla sceny w chwili startu gry, opcjonalnie setPhysics / setPlayer /
// setInput, potem start(). W kazdej klatce: physics.update(dt), fireContacts(physics.takeContacts()),
// update(dt). Zniszczenie ScriptEngine konczy wszystkie skrypty.

#include "kaput/scene/Scene.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace kaput::physics {
class PhysicsWorld;
struct Contact;
} // namespace kaput::physics

namespace kaput::scripting {

struct ScriptStats {
    std::size_t scriptsStarted = 0;
    std::size_t waitingThreads = 0;    // watki czekajace w wait()
    std::size_t updateConnections = 0; // scene.on("update")
    std::size_t eventConnections = 0;  // obj:on(...), delay, every
    std::size_t errors = 0;            // bledy wykonania od startu
};

// Stan klawisza dla API `input` (nazwy jak "w", "space", "shift", "mouse1"; zob. docs/SCRIPTING.md).
enum InputBits : unsigned { kInputDown = 1u, kInputPressed = 2u, kInputReleased = 4u };
using InputQuery = std::function<unsigned(std::string_view key)>;

class ScriptEngine {
public:
    explicit ScriptEngine(scene::Scene& scene);
    ~ScriptEngine();

    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    // Fizyka gry (opcjonalna): velocity, applyImpulse, scene.raycast, scene.gravity, player.
    void setPhysics(physics::PhysicsWorld* physics);
    // Postac gracza (globalne `player`): obiekt wygladu i jego czesc, ktora dotyka (touch). Przed start().
    void setPlayer(UUID object, UUID body);
    // Klawiatura/mysz dla `input` (bez niej input.down() zawsze zwraca false).
    void setInput(InputQuery query);

    // Uruchamia wszystkie wlaczone skrypty (ScriptComponent) sceny.
    void start();
    // Zdarzenia "touch" / "touchEnd" z fizyki (PhysicsWorld::takeContacts()).
    void fireContacts(const std::vector<physics::Contact>& contacts);
    // Czas gry: wznawia wait(), timery delay/every, zdarzenia "destroy" i scene.on("update").
    void update(double dt);

    // Wykonuje kod Lua (np. w testach lub konsoli). script = obiekt widoczny jako `script` (i `self` = jego rodzic).
    // Zwraca false przy bledzie kompilacji lub wykonania (komunikat w logu i w lastError()).
    bool run(const std::string& code, const std::string& chunkName = "chunk", scene::Entity script = {});

    [[nodiscard]] const ScriptStats& stats() const;
    [[nodiscard]] const std::string& lastError() const;
    [[nodiscard]] double time() const;

    struct Impl; // wewnetrzne (dostepne dla funkcji API w ScriptEngine.cpp)

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace kaput::scripting
