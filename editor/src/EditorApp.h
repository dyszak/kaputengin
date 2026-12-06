#pragma once

#include "EditorContext.h"
#include "panels/Panels.h"

#include <kaput/Engine.h>

#include <filesystem>
#include <string>

namespace kaput::editor {

// Kaput Studio - aplikacja edytora. Sklada panele w uklad podobny do Roblox Studio:
//
//   +--------------------------------------------------------------+
//   | Plik  Edycja  Widok  Pomoc                       (menu)      |
//   | [Zaznacz][Przesun][Skaluj][Obroc] | Przyciaganie | Wstaw ... |
//   +--------+------------------------------------+----------------+
//   | Wstaw  |                                    | Eksplorator    |
//   |(Toolbox|          widok 3D (scena)          +----------------+
//   |        |                                    | Wlasciwosci    |
//   |        +------------------------------------+                |
//   |        | Konsola                            |                |
//   +--------+------------------------------------+----------------+
class EditorApp final : public Application {
public:
    explicit EditorApp(std::filesystem::path startupScene = {}, bool autoPlay = false)
        : m_startupScene(std::move(startupScene)), m_autoPlay(autoPlay) {}

    void onInit(Engine& engine) override;
    void onUpdate(Engine& engine, double dt) override;
    void onGui(Engine& engine) override;
    void onRender(Engine& engine, const FrameContext& frame) override;
    void onShutdown(Engine& engine) override;

private:
    ViewportRect drawDockSpace(float toolbarHeight);
    void buildDefaultLayout(unsigned dockId);

    EditorContext m_ctx;
    PanelVisibility m_panels;
    ViewportState m_viewport;
    std::filesystem::path m_startupScene;
    bool m_autoPlay = false;
    std::string m_title;
    int m_logSink = -1;
};

} // namespace kaput::editor
