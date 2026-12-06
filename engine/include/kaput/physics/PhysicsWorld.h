#pragma once

// Fizyka sceny na Jolt Physics (podwojna precyzja pozycji - jak world::WorldPos).
//
// Model jak w Roblox:
//   - Part z Anchored = true stoi w miejscu (cialo kinematyczne): przesuwany skryptem lub gizmo
//     popycha inne obiekty (np. obracajaca sie platforma),
//   - Part z Anchored = false spada i zderza sie z innymi (cialo dynamiczne),
//   - CanCollide = false: obiekt nie zderza sie z niczym (niezakotwiczony przeleci przez podloze),
//   - teren ma kolizje tylko w poblizu ruchomych obiektow i gracza (chunki budowane na zadanie),
//   - obiekty, ktore spadna ponizej FallenPartsDestroyHeight, sa usuwane.
//
// Scena jest zrodlem prawdy: update() co klatke czyta z niej Party (nowe, usuniete, zmienione),
// wykonuje kroki symulacji o stalej dlugosci i zapisuje pozycje ruchomych Partow z powrotem.
// Biblioteka Jolt jest ukryta w implementacji (ten naglowek nie dolacza Jolt).

#include "kaput/scene/Scene.h"
#include "kaput/world/WorldTypes.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

namespace kaput::physics {

struct PhysicsSettings {
    glm::dvec3 gravity{0.0, -9.81, 0.0}; // m/s^2
    double fixedTimeStep = 1.0 / 60.0;
    int maxStepsPerUpdate = 4;           // przy spadku FPS fizyka zwalnia zamiast "eksplodowac"
    double fallenPartsDestroyHeight = -1000.0;
    float density = 100.0f;              // kg/m^3 - lekkie Party, ktore da sie popchnac
    float friction = 0.6f;
};

struct CharacterSettings {
    double height = 1.8;      // m (stopy -> czubek glowy)
    double radius = 0.4;
    double walkSpeed = 7.0;   // m/s
    double jumpSpeed = 7.5;   // m/s (~2.9 m wysokosci skoku)
    double maxSlopeDeg = 50.0;
};

struct CharacterState {
    world::WorldPos position{0.0}; // stopy
    glm::dvec3 velocity{0.0};
    bool onGround = false;
};

// Poczatek (began = true) albo koniec kontaktu dwoch obiektow - zdarzenia "touch" / "touchEnd" w Lua.
// Zawsze w obu kierunkach: (a, b) i (b, a). other = UUID(0) oznacza teren.
// position / normal / speed sa wypelnione tylko dla poczatku kontaktu.
struct Contact {
    UUID part;
    UUID other;
    bool began = true;
    world::WorldPos position{0.0}; // punkt styku
    glm::dvec3 normal{0.0};        // od `part` w strone `other`
    double speed = 0.0;            // predkosc zderzenia wzdluz normalnej (m/s)
};

struct RayHit {
    UUID part{0}; // 0 = teren
    world::WorldPos position{0.0};
    glm::dvec3 normal{0.0};
    double distance = 0.0;
};

struct PhysicsStats {
    std::size_t bodies = 0;         // Party z cialem fizycznym
    std::size_t dynamicBodies = 0;
    std::size_t activeBodies = 0;   // nieuspione
    std::size_t terrainChunks = 0;  // chunki terenu z kolizja
    double stepMs = 0.0;            // czas ostatniego update()
};

class PhysicsWorld {
public:
    explicit PhysicsWorld(scene::Scene& scene, const PhysicsSettings& settings = {});
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Synchronizacja ze scena + kroki symulacji + zapis pozycji do sceny.
    void update(double dt);

    // Kontakty, ktore zaczely sie od ostatniego wywolania (lacznie z kontaktami gracza).
    [[nodiscard]] std::vector<Contact> takeContacts();

    // Predkosc Partu (zero dla zakotwiczonych / bez ciala).
    [[nodiscard]] glm::dvec3 linearVelocity(UUID part) const;
    void setLinearVelocity(UUID part, const glm::dvec3& velocity);
    [[nodiscard]] glm::dvec3 angularVelocity(UUID part) const; // rad/s
    void setAngularVelocity(UUID part, const glm::dvec3& velocity);
    void applyImpulse(UUID part, const glm::dvec3& impulse);
    void applyAngularImpulse(UUID part, const glm::dvec3& impulse);
    [[nodiscard]] double mass(UUID part) const; // kg, 0 dla zakotwiczonych

    void setGravity(const glm::dvec3& gravity);
    [[nodiscard]] glm::dvec3 gravity() const;

    // Promien przez Party z kolizja i teren (teren wzdluz promienia jest dobudowywany).
    // Pomija `ignore` (np. sam obiekt strzelajacy) i gracza.
    [[nodiscard]] std::optional<RayHit> raycast(const world::WorldPos& origin, const glm::dvec3& direction,
                                                double maxDistance, const std::vector<UUID>& ignore = {});

    // --- postac gracza (kapsula, Jolt CharacterVirtual) ---
    // `visual` = Part (zwykle Folder z czesciami ciala), ktorego kolizje gracz ignoruje i ktory
    // jest raportowany jako `part` w kontaktach (Touched).
    void spawnCharacter(const world::WorldPos& feet, UUID visual = UUID(0), const CharacterSettings& settings = {});
    void removeCharacter();
    // Zmiana ustawien w trakcie gry (wysokosc/promien = nowa kapsula w tym samym miejscu).
    void setCharacterSettings(const CharacterSettings& settings);
    [[nodiscard]] CharacterSettings characterSettings() const;
    void teleportCharacter(const world::WorldPos& feet);
    // Kierunek ruchu w poziomie (dlugosc <= 1) i skok (wykonany, gdy gracz stoi na ziemi).
    void setCharacterInput(const glm::dvec3& moveDirection, bool jump);
    [[nodiscard]] std::optional<CharacterState> character() const;

    [[nodiscard]] const PhysicsStats& stats() const;
    [[nodiscard]] const PhysicsSettings& settings() const;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace kaput::physics
