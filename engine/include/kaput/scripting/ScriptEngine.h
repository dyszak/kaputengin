#pragma once

// Silnik skryptow Lua 5.4 z API wzorowanym na Roblox (Luau):
//
//   local part = script.Parent
//   part.Color = Color3.fromRGB(255, 80, 40)
//   RunService.Heartbeat:Connect(function(dt)
//       part.Position = part.Position + Vector3.new(0, dt, 0)
//   end)
//   task.wait(2)
//   print("minely 2 sekundy")
//
// Pelny opis API: docs/SCRIPTING.md. Skrypty dzialaja w piaskownicy (bez io/os/require),
// kazdy w osobnym srodowisku (_ENV) ze zmienna `script`. Bledy trafiaja do logu i nie
// przerywaja gry. Petla bez task.wait() jest przerywana po ~1 s (ochrona przed zawieszeniem).
//
// Uzycie: utworz ScriptEngine dla sceny w chwili startu gry, wywolaj start(), potem
// w kazdej klatce: physics.update(dt), fireTouched(physics.takeContacts()), update(dt).
// Zniszczenie obiektu konczy wszystkie skrypty.

#include "kaput/scene/Scene.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace kaput::physics {
class PhysicsWorld;
struct Contact;
} // namespace kaput::physics

namespace kaput::scripting {

struct ScriptStats {
    std::size_t scriptsStarted = 0;
    std::size_t waitingThreads = 0;       // watki czekajace w task.wait()
    std::size_t heartbeatConnections = 0; // podlaczone RunService.Heartbeat
    std::size_t touchedConnections = 0;   // podlaczone part.Touched
    std::size_t errors = 0;               // bledy wykonania od startu
};

class ScriptEngine {
public:
    explicit ScriptEngine(scene::Scene& scene);
    ~ScriptEngine();

    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    // Uruchamia wszystkie wlaczone skrypty (ScriptComponent) sceny.
    void start();
    // Czas gry: wznawia task.wait(), wywoluje RunService.Heartbeat(dt).
    void update(double dt);

    // Fizyka gry (opcjonalna): pola Velocity / ApplyImpulse. Bez niej zwracaja zero / nic nie robia.
    void setPhysics(physics::PhysicsWorld* physics);
    // Wywoluje part.Touched dla nowych kontaktow z fizyki (PhysicsWorld::takeContacts()).
    void fireTouched(const std::vector<physics::Contact>& contacts);

    // Wykonuje kod Lua (np. w testach lub konsoli). script = obiekt widoczny jako `script`.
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
