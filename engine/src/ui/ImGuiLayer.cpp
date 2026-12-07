#include "kaput/ui/ImGuiLayer.h"

#include "kaput/core/Log.h"
#include "kaput/platform/Window.h"

#include <filesystem>
#include <initializer_list>
#include <imgui.h>
#include <imgui_internal.h> // WithinFrameScope (przerwana klatka po utracie GPU)
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
// ImGuizmo wymaga wczesniejszego imgui.h.
#include <ImGuizmo.h>

namespace kaput {
namespace {

ImFont* g_monoFont = nullptr;

void checkVk(VkResult result) {
    if (result != VK_SUCCESS) log::error("ImGui Vulkan backend: {}", vk::resultString(result));
}

void loadFonts(float size) {
    ImGuiIO& io = ImGui::GetIO();
    // Polskie znaki: Latin Extended-A (U+0100-U+017F).
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0100, 0x017F, 0x2000, 0x206F, 0};

    const char* candidates[] = {
        "C:/Windows/Fonts/segoeui.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/System/Library/Fonts/SFNS.ttf",
    };
    auto loadFirst = [&](std::initializer_list<const char*> paths, float px) -> ImFont* {
        for (const char* path : paths) {
            std::error_code ec;
            if (std::filesystem::exists(path, ec)) return io.Fonts->AddFontFromFileTTF(path, px, nullptr, ranges);
        }
        return nullptr;
    };

    if (!loadFirst({candidates[0], candidates[1], candidates[2]}, size)) {
        io.Fonts->AddFontDefault();
        log::warn("ImGui: system font not found, using default (no Polish characters)");
    }
    g_monoFont = loadFirst({"C:/Windows/Fonts/consola.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                            "/System/Library/Fonts/Menlo.ttc"},
                           size - 1.0f);
}

} // namespace

ImGuiLayer::ImGuiLayer(Window& window, Renderer& renderer, const ImGuiLayerDesc& desc)
    : m_renderer(&renderer), m_iniFile(desc.iniFile), m_colorFormat(renderer.colorFormat()) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (desc.docking) io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = m_iniFile.empty() ? nullptr : m_iniFile.c_str();

    applyStyle();
    loadFonts(desc.fontSize);

    m_glfwWindow = window.handle();
    ImGui_ImplGlfw_InitForVulkan(m_glfwWindow, true);
    initVulkan();
}

void ImGuiLayer::initVulkan() {
    Renderer& renderer = *m_renderer;
    m_colorFormat = renderer.colorFormat();
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64};
    const VkDescriptorPoolCreateInfo poolInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = 64,
        .poolSizeCount = 1,
        .pPoolSizes = &poolSize,
    };
    KAPUT_VK_CHECK(vkCreateDescriptorPool(renderer.device(), &poolInfo, nullptr, &m_pool));

    auto& ctx = renderer.context();
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = ctx.instance();
    info.PhysicalDevice = ctx.physicalDevice();
    info.Device = ctx.device();
    info.QueueFamily = ctx.queueFamily();
    info.Queue = ctx.queue();
    info.DescriptorPool = m_pool;
    info.MinImageCount = 2;
    info.ImageCount = std::max(2u, renderer.swapchainImageCount());
    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.UseDynamicRendering = true;
    info.PipelineRenderingCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &m_colorFormat,
        // UI rysujemy w osobnym przebiegu (Renderer::beginOverlayPass): bez glebi i bez MSAA.
        .depthAttachmentFormat = VK_FORMAT_UNDEFINED,
    };
    info.CheckVkResultFn = checkVk;
    ImGui_ImplVulkan_Init(&info);
}

void ImGuiLayer::releaseGpu() {
    // Klatka UI mogla zostac przerwana w polowie (wyjatek z renderera) - domykamy ja.
    if (ImGui::GetCurrentContext()->WithinFrameScope) ImGui::EndFrame();
    // Zamkniecie backendu Vulkan niszczy tez okna platformy ImGui (takze dane glownego okna backendu GLFW),
    // wiec backend GLFW zamykamy i uruchamiamy ponownie razem z nim.
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    vkDestroyDescriptorPool(m_renderer->device(), m_pool, nullptr);
    m_pool = VK_NULL_HANDLE;
}

void ImGuiLayer::restoreGpu(Renderer& renderer) {
    m_renderer = &renderer;
    ImGui_ImplGlfw_InitForVulkan(m_glfwWindow, true);
    initVulkan();
}

ImGuiLayer::~ImGuiLayer() {
    m_renderer->waitIdle();
    if (m_pool) ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    if (m_pool) vkDestroyDescriptorPool(m_renderer->device(), m_pool, nullptr);
}

void ImGuiLayer::beginFrame() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();
}

void ImGuiLayer::render(VkCommandBuffer cmd) {
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
}

void ImGuiLayer::discardFrame() { ImGui::Render(); }

bool ImGuiLayer::wantsMouse() const { return ImGui::GetIO().WantCaptureMouse; }
bool ImGuiLayer::wantsKeyboard() const { return ImGui::GetIO().WantCaptureKeyboard; }

ImFont* ImGuiLayer::monoFont() { return g_monoFont ? g_monoFont : ImGui::GetFont(); }

void ImGuiLayer::applyStyle() {
    // Ciemny motyw w stylu edytorow (Roblox Studio / Unity) z niebieskim akcentem.
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 4.0f;
    s.FrameRounding = 3.0f;
    s.TabRounding = 3.0f;
    s.GrabRounding = 3.0f;
    s.WindowBorderSize = 1.0f;
    s.FramePadding = ImVec2(6.0f, 4.0f);
    s.ItemSpacing = ImVec2(8.0f, 5.0f);

    ImVec4* c = s.Colors;
    const ImVec4 bg(0.13f, 0.14f, 0.15f, 1.0f);
    const ImVec4 panel(0.17f, 0.18f, 0.19f, 1.0f);
    const ImVec4 accent(0.00f, 0.47f, 0.84f, 1.0f);
    const ImVec4 accentHover(0.10f, 0.56f, 0.93f, 1.0f);
    c[ImGuiCol_WindowBg] = panel;
    c[ImGuiCol_ChildBg] = panel;
    c[ImGuiCol_PopupBg] = bg;
    c[ImGuiCol_MenuBarBg] = bg;
    c[ImGuiCol_TitleBg] = bg;
    c[ImGuiCol_TitleBgActive] = bg;
    c[ImGuiCol_FrameBg] = ImVec4(0.23f, 0.24f, 0.26f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.28f, 0.29f, 0.31f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.30f, 0.32f, 0.35f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.24f, 0.25f, 0.27f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.30f, 0.32f, 0.35f, 1.0f);
    c[ImGuiCol_ButtonActive] = accent;
    c[ImGuiCol_Header] = ImVec4(0.00f, 0.47f, 0.84f, 0.55f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.00f, 0.47f, 0.84f, 0.35f);
    c[ImGuiCol_HeaderActive] = accent;
    c[ImGuiCol_Tab] = bg;
    c[ImGuiCol_TabHovered] = accentHover;
    c[ImGuiCol_TabSelected] = panel;
    c[ImGuiCol_TabDimmed] = bg;
    c[ImGuiCol_TabDimmedSelected] = panel;
    c[ImGuiCol_CheckMark] = accentHover;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = accentHover;
    c[ImGuiCol_DockingPreview] = ImVec4(0.00f, 0.47f, 0.84f, 0.6f);
    c[ImGuiCol_DockingEmptyBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
}

} // namespace kaput
