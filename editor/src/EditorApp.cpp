#include "EditorApp.h"

#include <imgui.h>
#include <imgui_internal.h> // DockBuilder*

#include <cmath>

namespace kaput::editor {

void EditorApp::onInit(Engine& engine) {
    m_ctx.engine = &engine;
    m_logSink = log::addSink([this](log::Level level, double time, std::string_view message) {
        m_ctx.logs.add(level, time, message);
    });

    m_ctx.sceneRenderer = std::make_unique<SceneRenderer>(engine.renderer(), engine.jobs());
    if (m_startupScene.empty() || !m_ctx.openScene(m_startupScene)) m_ctx.loadDemoScene();
    if (!m_startupScript.empty()) {
        // skrypt albo material o tej nazwie
        for (const auto& [handle, hierarchy] : m_ctx.scene.registry().view<scene::HierarchyComponent>().each()) {
            const scene::Entity e(handle, &m_ctx.scene);
            if ((e.has<scene::ScriptComponent>() || e.has<scene::MaterialComponent>()) && e.name() == m_startupScript) {
                m_ctx.openScript(e);
                break;
            }
        }
    }
    m_ctx.clusterDebugView = startupClusterDebug;
    if (startupClusterForest > 0)
        m_ctx.clusterForest.plant(*m_ctx.sceneRenderer, m_ctx.camera.position, startupClusterForest,
                                  std::sqrt(static_cast<double>(startupClusterForest)) * 8.0);
    if (m_autoPlay) m_ctx.startPlay();
    log::info("Kaput Studio gotowe. PPM - rozgladanie, WASD - ruch, LPM - zaznaczanie");
}

void EditorApp::onUpdate(Engine& engine, double) {
    if (testDeviceLost && engine.frameIndex() == 120) engine.renderer().simulateDeviceLost();
}

void EditorApp::onGui(Engine& engine) {
    drawMenuBar(m_ctx, m_panels);
    const float toolbarHeight = drawToolbar(m_ctx);
    const ViewportRect central = drawDockSpace(toolbarHeight);
    const ViewportRect document = drawDocumentTabs(m_ctx, central);

    if (m_panels.toolbox) drawToolbox(m_ctx, &m_panels.toolbox);
    if (m_panels.explorer) drawExplorer(m_ctx, &m_panels.explorer);
    if (m_panels.properties) drawProperties(m_ctx, &m_panels.properties);
    if (m_panels.output) drawOutput(m_ctx, &m_panels.output);
    switch (m_ctx.documents.active) {
    case DocumentKind::Scene: drawViewport(m_ctx, document, m_viewport); break;
    case DocumentKind::Script:
        m_viewport = {};
        drawScriptEditor(m_ctx, document);
        break;
    case DocumentKind::Docs:
        m_viewport = {};
        drawApiReference(m_ctx, document);
        break;
    }

    drawFileDialogs(m_ctx);
    handleShortcuts(m_ctx);

    // Czas gry: fizyka, kontakty (touch/touchEnd), skrypty (wait, update), postac i kamera gracza.
    m_ctx.updatePlay(engine.deltaTime());

    // Tekstury materialow: sciezki wzgledem folderu sceny (potem katalog roboczy).
    std::error_code ec;
    const std::filesystem::path root =
        m_ctx.scenePath.empty() ? std::filesystem::current_path(ec) : m_ctx.scenePath.parent_path();
    if (root != m_assetRoot) {
        m_assetRoot = root;
        m_ctx.sceneRenderer->setAssetRoot(root);
    }

    // Streaming terenu i floating origin dla aktualnej pozycji kamery (po ruchu w tej klatce).
    m_ctx.sceneRenderer->update(m_ctx.scene, m_ctx.camera.position);
    m_ctx.clusterForest.update(*m_ctx.sceneRenderer);
    m_ctx.sceneRenderer->clusters().setDebugView(m_ctx.clusterDebugView);

    const std::string title = m_ctx.windowTitle();
    if (title != m_title) {
        m_title = title;
        engine.window().setTitle(title);
    }
}

void EditorApp::onRender(Engine&, const FrameContext& frame) {
    const scene::Entity selected = m_ctx.selection();
    m_ctx.sceneRenderer->render(frame, m_ctx.scene, m_ctx.camera,
                                {.wireframe = m_ctx.wireframe,
                                 .selected = selected.valid() ? selected.handle() : entt::null});
}

void EditorApp::onShutdown(Engine&) {
    m_ctx.stopPlay();
    if (m_ctx.dirty) log::warn("Zamknieto edytor z niezapisanymi zmianami");
    log::removeSink(m_logSink);
    m_ctx.sceneRenderer.reset();
}

bool EditorApp::onDeviceLost(Engine&) {
    // Scena jest w pamieci CPU - tracimy tylko zasoby GPU. Shadery, ktore mogly zawiesic karte, wylaczamy.
    if (m_ctx.sceneRenderer) {
        for (const std::string& name : m_ctx.sceneRenderer->meshes().blockSuspectMaterials())
            log::error("[Shader] {}: wylaczony po utracie GPU - popraw kod (np. petle); wlaczy sie po zmianie kodu",
                       name);
    }
    m_ctx.sceneRenderer.reset();
    return true;
}

void EditorApp::onDeviceRestored(Engine& engine) {
    m_ctx.sceneRenderer = std::make_unique<SceneRenderer>(engine.renderer(), engine.jobs());
    m_ctx.clusterForest.onRendererRecreated(); // las testowy staje od nowa w nastepnym onGui
    m_assetRoot.clear(); // ustawimy w nastepnym onUpdate
}

ViewportRect EditorApp::drawDockSpace(float toolbarHeight) {
    // Okno-gospodarz dokowania pod paskiem narzedzi. Srodkowy wezel jest "przezroczysty":
    // tam widac scene 3D renderowana na calym oknie.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 pos(vp->WorkPos.x, vp->WorkPos.y + toolbarHeight);
    const ImVec2 size(vp->WorkSize.x, std::max(vp->WorkSize.y - toolbarHeight, 1.0f));
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowViewport(vp->ID);

    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBackground |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                                       ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##DockHost", nullptr, flags);
    ImGui::PopStyleVar(3);

    const ImGuiID dockId = ImGui::GetID("KaputDockSpace");
    if (ImGui::DockBuilderGetNode(dockId) == nullptr || m_panels.resetLayout) {
        m_panels = PanelVisibility{};
        buildDefaultLayout(dockId);
    }
    ImGui::DockSpace(dockId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::End();

    ViewportRect rect{pos.x, pos.y, size.x, size.y};
    if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockId)) {
        rect = {central->Pos.x, central->Pos.y, central->Size.x, central->Size.y};
    }
    return rect;
}

void EditorApp::buildDefaultLayout(unsigned dockId) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockId);
    ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockId, vp->WorkSize);

    ImGuiID center = dockId;
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.22f, nullptr, &center);
    const ImGuiID rightBottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.55f, nullptr, &right);
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.15f, nullptr, &center);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.22f, nullptr, &center);

    ImGui::DockBuilderDockWindow(kExplorerWindow, right);
    ImGui::DockBuilderDockWindow(kPropertiesWindow, rightBottom);
    ImGui::DockBuilderDockWindow(kToolboxWindow, left);
    ImGui::DockBuilderDockWindow(kOutputWindow, bottom);
    ImGui::DockBuilderFinish(dockId);
}

} // namespace kaput::editor
