#pragma once

#include "kaput/render/Renderer.h"

#include <string>

struct GLFWwindow;

struct ImFont;

namespace kaput {

class Window;

struct ImGuiLayerDesc {
    std::string iniFile = "imgui.ini"; // uklad paneli (pusty = bez zapisu)
    bool docking = true;               // przeciaganie i dokowanie paneli
    float fontSize = 17.0f;
};

// Integracja Dear ImGui (GLFW + Vulkan, dynamic rendering). Wlaczana przez EngineConfig::enableImGui.
// UI rysujesz w Application::onGui(); Engine sam wywola beginFrame/render.
class ImGuiLayer {
public:
    ImGuiLayer(Window& window, Renderer& renderer, const ImGuiLayerDesc& desc = {});
    ~ImGuiLayer();

    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    void beginFrame();
    void render(VkCommandBuffer cmd); // zamyka klatke UI i nagrywa jej rysowanie
    void discardFrame();              // zamyka klatke UI bez rysowania (np. okno zminimalizowane)

    // Utrata GPU: backend Vulkan jest niszczony i tworzony od nowa na nowym rendererze; kontekst ImGui
    // (uklad paneli, stan okien) zostaje.
    void releaseGpu();
    void restoreGpu(Renderer& renderer);

    // true, gdy mysz/klawiatura sa nad UI (gra/edytor powinny je wtedy ignorowac).
    [[nodiscard]] bool wantsMouse() const;
    [[nodiscard]] bool wantsKeyboard() const;

    // Czcionka o stalej szerokosci (edytor kodu); domyslna czcionka, gdy brak w systemie.
    [[nodiscard]] static ImFont* monoFont();

private:
    void applyStyle();

    void initVulkan();

    Renderer* m_renderer;
    std::string m_iniFile;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    GLFWwindow* m_glfwWindow = nullptr;
    VkFormat m_colorFormat = VK_FORMAT_UNDEFINED;
};

} // namespace kaput
