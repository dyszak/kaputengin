#pragma once

// Wspolny stan edytora przekazywany do wszystkich paneli.
// Zasada: panele nie trzymaja wlasnego stanu sceny - czytaja/zmieniaja EditorContext,
// a kazda zmiane sceny poprzedzaja wywolaniem beginEdit() (cofanie + flaga "niezapisane").

#include "UndoStack.h"

#include <kaput/camera/FlyCamera.h>
#include <kaput/core/Log.h>
#include <kaput/physics/PhysicsWorld.h>
#include <kaput/render/SceneRenderer.h>
#include <kaput/render/ClusterTestForest.h>
#include <kaput/scene/Scene.h>
#include <kaput/scripting/ScriptEngine.h>

#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace kaput {
class Engine;
} // namespace kaput

namespace kaput::editor {

// Narzedzia z paska (jak Home > Select/Move/Scale/Rotate w Roblox Studio).
enum class Tool { Select, Move, Scale, Rotate };

// Specjalne wezly Eksploratora, ktore nie sa encjami (ustawienia sceny).
enum class SpecialNode { None, Lighting, Terrain, Physics, Player };

struct LogEntry {
    log::Level level;
    double time;
    std::string text;
};

// Bufor logow dla panelu Konsola (zapisywany z dowolnego watku).
class LogBuffer {
public:
    void add(log::Level level, double time, std::string_view text);
    void clear();
    [[nodiscard]] std::vector<LogEntry> snapshot() const;
    [[nodiscard]] std::size_t version() const;

private:
    static constexpr std::size_t kMaxEntries = 2000;
    mutable std::mutex m_mutex;
    std::deque<LogEntry> m_entries;
    std::size_t m_version = 0;
};

struct SnapSettings {
    bool enabled = true;
    float move = 1.0f;    // m
    float rotate = 15.0f; // stopnie
    float scale = 0.5f;   // m
};

// Graj = gra z postacia gracza (jak Play w Roblox Studio), Uruchom = sama symulacja
// i skrypty z wolna kamera edytora (jak Run).
enum class PlayMode { Play, Run };

// Kamera trzecioosobowa gracza: PPM obraca, kolko przybliza.
struct PlayerCamera {
    float yawDeg = -90.0f;
    float pitchDeg = -20.0f;
    double distance = 12.0;
};

// Zakladki w srodkowej czesci okna (pasek nad widokiem 3D).
enum class DocumentKind { Scene, Script, Docs };
struct Documents {
    std::vector<UUID> scripts;           // otwarte skrypty i materialy (kolejnosc zakladek)
    bool docsOpen = false;
    DocumentKind active = DocumentKind::Scene;
    UUID activeScript{0};
    int selectFrames = 0;                // >0: zakladka `active` ma zostac wybrana w pasku (programowo)
    std::string docsEntry;               // apiId wpisu pokazywanego w dokumentacji ("" = spis tresci)
    unsigned docsRequest = 0;            // licznik prosb o pokazanie wpisu (panel dokumentacji reaguje na zmiane)
    int gotoLine = 0;                    // przejdz do linii w aktywnym skrypcie (0 = nie)
};

struct EditorContext {
    Engine* engine = nullptr;
    scene::Scene scene;
    std::unique_ptr<SceneRenderer> sceneRenderer;
    FlyCamera camera;

    // Zaznaczenie trzymamy jako UUID - przetrwa cofanie (scena jest wtedy odtwarzana z JSON).
    UUID selectedId{0};
    SpecialNode selectedSpecial = SpecialNode::None;

    Tool tool = Tool::Move;
    bool localSpace = false; // gizmo w ukladzie obiektu/swiata
    SnapSettings snap;
    bool wireframe = false;
    bool showStats = true;
    // Wirtualna geometria (Widok > Wirtualna geometria): las testowy klastrow i tryb podgladu ClusterRenderer
    // (0 material, 1 klastry, 2 poziomy hierarchii, 3 raster, 4 trojkaty, 5 overdraw). Nie zapisywane w scenie.
    ClusterTestForest clusterForest;
    int clusterDebugView = 0;

    // Tryb Graj: kopia sceny sprzed startu + fizyka + skrypty. Stop przywraca kopie.
    bool playing = false;
    PlayMode playMode = PlayMode::Play;
    std::unique_ptr<physics::PhysicsWorld> physics;
    std::unique_ptr<scripting::ScriptEngine> scripts;
    std::string playSnapshot;
    FlyCamera editorCamera; // kamera edytora sprzed gry (wraca po Stop)
    PlayerCamera playerCamera;
    UUID playerId{0};       // Folder "Gracz" (widoczna postac)
    UUID playerBodyId{0};   // jego Part "Tulow" - to on "dotyka" (touch), w Lua player.body
    world::WorldPos playerSpawn{0.0};
    glm::dvec3 playerMove{0.0}; // kierunek z klawiatury (ustawia Viewport)
    bool playerJump = false;
    double playerFacing = 0.0;  // obrot postaci (radiany wokol Y) - w strone ruchu

    // Zakladki dokumentow nad widokiem: Scena, otwarte skrypty, Dokumentacja API.
    Documents documents;

    UndoStack undo;
    std::filesystem::path scenePath; // pusta = scena jeszcze niezapisana
    bool dirty = false;
    LogBuffer logs;

    // Prosby od menu/skrotow obslugiwane przez okna dialogowe (MenuBar.cpp).
    bool requestOpenDialog = false;
    bool requestSaveAsDialog = false;

    // --- zaznaczenie ---
    [[nodiscard]] scene::Entity selection();
    void select(scene::Entity entity);
    void selectSpecial(SpecialNode node);
    void clearSelection();

    // --- edycja (wszystkie z obsluga cofania) ---
    void beginEdit(); // zapisuje migawke do cofania; wolaj przed kazda zmiana sceny
    void performUndo();
    void performRedo();

    scene::Entity insertPart(geometry::PrimitiveShape shape, scene::Entity parent = {});
    scene::Entity insertFolder(scene::Entity parent = {});
    // Lampa / reflektor: w Parcie - w jego srodku, inaczej przed kamera.
    scene::Entity insertLight(scene::LightType type, scene::Entity parent = {});
    scene::Entity insertScript(scene::Entity parent = {});
    // Nowy material w folderze "Materialy" (tworzony w razie potrzeby); zaznaczony Part dostaje ten material.
    scene::Entity insertMaterial(scene::Entity forPart = {});
    // Biblioteka materialow (*.kmat): folder "materials" projektu + wbudowane assets/materials.
    [[nodiscard]] std::vector<std::filesystem::path> materialLibrary() const;
    scene::Entity importMaterial(const std::filesystem::path& file, scene::Entity forPart = {});
    bool exportMaterial(scene::Entity material); // -> <folder projektu>/materials/<nazwa>.kmat
    [[nodiscard]] std::filesystem::path projectRoot() const; // folder sceny albo katalog roboczy
    // Zakladka z kodem skryptu albo materialu (line > 0: przejdz do linii).
    void openScript(scene::Entity script, int line = 0);
    void closeScript(UUID script);
    void openDocs(std::string_view entryId = {});         // zakladka Dokumentacja API (apiId wpisu)
    void showScene();
    // "[Lua] Rodzic.Skrypt:12: ..." / "[Shader] Material:3: ..." -> otwiera kod w tej linii.
    // Zwraca false, gdy to nie blad skryptu ani shadera.
    bool openScriptFromLog(std::string_view logText);
    // Nazwa skryptu w komunikatach Lua: "Rodzic.Skrypt" (jak w ScriptEngine::start).
    [[nodiscard]] static std::string scriptChunkName(scene::Entity script);
    void deleteSelection();
    void duplicateSelection();
    void focusSelection(); // kamera na zaznaczony obiekt (klawisz F)

    // --- tryb Graj ---
    void startPlay(PlayMode mode = PlayMode::Play);
    void stopPlay();
    void togglePlay(PlayMode mode = PlayMode::Play) { playing ? stopPlay() : startPlay(mode); }
    // Klatka gry: fizyka -> kontakty (touch) -> skrypty -> postac i kamera gracza.
    void updatePlay(double dt);
    [[nodiscard]] bool hasPlayer() const { return playing && playMode == PlayMode::Play; }
    // Miejsce pojawienia sie gracza: nad Partem "SpawnLocation", inaczej przed kamera.
    [[nodiscard]] world::WorldPos findPlayerSpawn();
    void spawnPlayer();
    // Ustawienia postaci i fizyki ze sceny (wezly Player / Physics w Eksploratorze).
    [[nodiscard]] physics::CharacterSettings characterSettings() const;
    [[nodiscard]] physics::PhysicsSettings physicsSettings() const;

    // --- pliki ---
    void newScene();
    void loadDemoScene();
    bool openScene(const std::filesystem::path& path);
    bool saveScene(const std::filesystem::path& path);
    bool save(); // zapis pod biezaca sciezka (lub prosba o "Zapisz jako")

    // Punkt przed kamera, w ktorym pojawiaja sie nowe obiekty.
    [[nodiscard]] world::WorldPos spawnPosition() const;
    [[nodiscard]] std::string windowTitle() const;
};

} // namespace kaput::editor
