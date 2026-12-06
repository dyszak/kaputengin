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

// Nowy kontakt dwoch obiektow (do zdarzenia Touched). Zawsze w obu kierunkach: (a, b) i (b, a).
struct Contact {
    UUID part;
    UUID other;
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
    void applyImpulse(UUID part, const glm::dvec3& impulse);

    // --- postac gracza (kapsula, Jolt CharacterVirtual) ---
    // `visual` = Part (zwykle Folder z czesciami ciala), ktorego kolizje gracz ignoruje i ktory
    // jest raportowany jako `part` w kontaktach (Touched).
    void spawnCharacter(const world::WorldPos& feet, UUID visual = UUID(0), const CharacterSettings& settings = {});
    void removeCharacter();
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
