// Kaput Studio - edytor scen kaputengin.
// Uzycie: kaputstudio [plik.kscene] [--play] [--script NAZWA]
//   --play          od razu uruchamia tryb Graj (np. do szybkiego testu skryptow)
//   --script NAZWA  otwiera zakladke skryptu (albo materialu) o tej nazwie
//   --test-tdr      po chwili symuluje utrate GPU (test odtwarzania renderera, jak menu Test)
#include "EditorApp.h"

#include <kaput/core/Log.h>

#include <cstdlib>
#include <string>
#include <string_view>

int main(int argc, char** argv) {
    try {
        kaput::EngineConfig config;
        config.window.title = "Kaput Studio";
        config.window.width = 1600;
        config.window.height = 900;
        config.enableImGui = true;
        config.imgui.iniFile = "kaputstudio.ini"; // zapamietany uklad paneli

        kaput::Engine engine(config);
        std::filesystem::path scenePath;
        bool autoPlay = false;
        bool testTdr = false;
        std::string script;
        int forest = 0, clusterDebug = 0;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--play") autoPlay = true;
            else if (arg == "--script" && i + 1 < argc) script = argv[++i];
            else if (arg == "--test-tdr") testTdr = true;
            else if (arg == "--cluster-forest" && i + 1 < argc) forest = std::atoi(argv[++i]);
            else if (arg == "--cluster-debug" && i + 1 < argc) clusterDebug = std::atoi(argv[++i]);
            else scenePath = arg;
        }
        kaput::editor::EditorApp app(scenePath, autoPlay, script);
        app.testDeviceLost = testTdr;
        app.startupClusterForest = forest; // Widok > Wirtualna geometria (do testow i pomiarow)
        app.startupClusterDebug = clusterDebug;
        return engine.run(app);
    } catch (const std::exception& e) {
        kaput::log::error("Fatal: {}", e.what());
        return 1;
    }
}
