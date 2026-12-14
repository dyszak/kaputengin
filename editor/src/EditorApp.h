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
//   |        | [Scena][Skrypt][Dokumentacja API]  |                |
//   |        +------------------------------------+                |
//   |        | Konsola                            |                |
//   +--------+------------------------------------+----------------+
class EditorApp final : public Application {
public:
    explicit EditorApp(std::filesystem::path startupScene = {}, bool autoPlay = false, std::string startupScript = {})
        : m_startupScene(std::move(startupScene)), m_startupScript(std::move(startupScript)), m_autoPlay(autoPlay) {}

    void onInit(Engine& engine) override;
    void onUpdate(Engine& engine, double dt) override;
    void onGui(Engine& engine) override;
    void onRender(Engine& engine, const FrameContext& frame) override;
    void onShutdown(Engine& engine) override;
    bool onDeviceLost(Engine& engine) override;
    void onDeviceRestored(Engine& engine) override;

private:
    ViewportRect drawDockSpace(float toolbarHeight);
    void buildDefaultLayout(unsigned dockId);

    EditorContext m_ctx;
    PanelVisibility m_panels;
    ViewportState m_viewport;
    std::filesystem::path m_startupScene;
    std::string m_startupScript;
    bool m_autoPlay = false;
public:
    int startupClusterForest = 0; // --cluster-forest <n>: las testowy klastrow wokol kamery
    int startupClusterDebug = 0;  // --cluster-debug <tryb>: podglad wirtualnej geometrii
    bool testDeviceLost = false; // --test-tdr: symulowana utrata GPU po starcie (test odtwarzania)
private:
    std::string m_title;
    std::filesystem::path m_assetRoot; // folder tekstur materialow (folder sceny albo katalog roboczy)
    int m_logSink = -1;
};

} // namespace kaput::editor
