// Kaput Studio - edytor scen kaputengin.
// Uzycie: kaputstudio [plik.kscene] [--play]
//   --play  od razu uruchamia tryb Graj (np. do szybkiego testu skryptow)
#include "EditorApp.h"

#include <kaput/core/Log.h>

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
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--play") autoPlay = true;
            else scenePath = arg;
        }
        kaput::editor::EditorApp app(scenePath, autoPlay);
        return engine.run(app);
    } catch (const std::exception& e) {
        kaput::log::error("Fatal: {}", e.what());
        return 1;
    }
}
