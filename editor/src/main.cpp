// Kaput Studio - edytor scen kaputengin.
// Uzycie: kaputstudio [plik.kscene]
#include "EditorApp.h"

#include <kaput/core/Log.h>

int main(int argc, char** argv) {
    try {
        kaput::EngineConfig config;
        config.window.title = "Kaput Studio";
        config.window.width = 1600;
        config.window.height = 900;
        config.enableImGui = true;
        config.imgui.iniFile = "kaputstudio.ini"; // zapamietany uklad paneli

        kaput::Engine engine(config);
        kaput::editor::EditorApp app(argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path{});
        return engine.run(app);
    } catch (const std::exception& e) {
        kaput::log::error("Fatal: {}", e.what());
        return 1;
    }
}
