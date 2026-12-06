#pragma once

// Wspolny stan edytora przekazywany do wszystkich paneli.
// Zasada: panele nie trzymaja wlasnego stanu sceny - czytaja/zmieniaja EditorContext,
// a kazda zmiane sceny poprzedzaja wywolaniem beginEdit() (cofanie + flaga "niezapisane").

#include "UndoStack.h"

#include <kaput/camera/FlyCamera.h>
#include <kaput/core/Log.h>
#include <kaput/render/SceneRenderer.h>
#include <kaput/scene/Scene.h>
#include <kaput/scripting/ScriptEngine.h>

#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace kaput {
class Engine;
}

namespace kaput::editor {

// Narzedzia z paska (jak Home > Select/Move/Scale/Rotate w Roblox Studio).
enum class Tool { Select, Move, Scale, Rotate };

// Specjalne wezly Eksploratora, ktore nie sa encjami (ustawienia sceny).
enum class SpecialNode { None, Lighting, Terrain };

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

    // Tryb Graj: kopia sceny sprzed startu + silnik skryptow. Stop przywraca kopie.
    bool playing = false;
    std::unique_ptr<scripting::ScriptEngine> scripts;
    std::string playSnapshot;

    // Skrypt otwarty w panelu edytora kodu (0 = zaden).
    UUID openScriptId{0};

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
    scene::Entity insertScript(scene::Entity parent = {});
    void openScript(scene::Entity script);
    void deleteSelection();
    void duplicateSelection();
    void focusSelection(); // kamera na zaznaczony obiekt (klawisz F)

    // --- tryb Graj ---
    void startPlay();
    void stopPlay();
    void togglePlay() { playing ? stopPlay() : startPlay(); }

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
