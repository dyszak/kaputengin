#pragma once

#include "kaput/render/vk/Context.h"
#include "kaput/render/vk/Swapchain.h"
#include "kaput/render/vk/VkCommon.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace kaput {

class Window;

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VkDeviceSize size = 0;

    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};

// Tekstura 2D RGBA8 z mipmapami (shadery: layout SHADER_READ_ONLY_OPTIMAL).
struct GpuTexture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    std::uint32_t width = 0, height = 0, mipLevels = 1;

    explicit operator bool() const { return image != VK_NULL_HANDLE; }
};

// Dane biezacej klatki przekazywane do kodu rysujacego.
struct FrameContext {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::uint64_t frameNumber = 0;
};

// Dane wspolne dla wszystkich shaderow w klatce (set = 0, binding = 0; shaders/common/frame.glsl).
struct FrameUniforms {
    glm::mat4 viewProj{1.0f}; // przestrzen renderowania (wzgledem floating origin), reverse-Z
    glm::vec4 cameraPos{0.0f};
    glm::vec4 sunDirection{0.4f, 0.8f, 0.3f, 0.35f}; // w = swiatlo otoczenia (ambient)
    glm::vec4 skyFog{0.62f, 0.75f, 0.90f, 1.0f / 2600.0f}; // rgb = niebo, a = gestosc mgly
    glm::vec4 time{0.0f}; // x = sekundy od startu, y = czas klatki (dt), zw = zarezerwowane
    glm::vec4 origin{0.0f}; // xyz = floating origin (float - do efektow w shaderach, nie do pozycji)
    // Kolejne pola dopisuj NA KONCU (i w shaders/common/frame.glsl) - to stabilne API dla
    // wlasnych shaderow uzytkownika (docs/SHADERS.md).
};
static_assert(sizeof(FrameUniforms) == 144, "FrameUniforms musi odpowiadac blokowi FrameData w frame.glsl (std140)");

struct RendererDesc {
    bool vsync = true;
    bool enableValidation = false;
};

// Renderer Vulkan: zarzadza swapchainem, klatkami w locie (frames in flight),
// buforem glebi (reverse-Z, D32), wysylaniem danych na GPU i bezpiecznym, opoznionym
// niszczeniem zasobow (GPU moze jeszcze ich uzywac w poprzednich klatkach).
//
// Konwencje: viewport z ujemna wysokoscia (oś Y w gore jak w OpenGL),
// glebia reverse-Z: czyszczona do 0, test GREATER_OR_EQUAL.
class Renderer {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;

    Renderer(Window& window, const RendererDesc& desc);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Zwraca nullptr, jesli klatki nie da sie teraz narysowac (np. okno zminimalizowane).
    FrameContext* beginFrame();
    void endFrame();

    void setClearColor(const glm::vec3& color) { m_clearColor = color; }

    // Ustawia dane klatki (wywolywac miedzy beginFrame i endFrame, przed rysowaniem).
    void setFrameUniforms(const FrameUniforms& uniforms);
    [[nodiscard]] VkDescriptorSetLayout frameSetLayout() const { return m_frameSetLayout; }
    [[nodiscard]] VkDescriptorSet frameSet() const;

    // Tworzy bufor w pamieci GPU i kolejkuje kopie danych (wykona sie na poczatku najblizszej klatki).
    GpuBuffer createBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage);
    // Bufor stale zmapowany w pamieci widocznej dla CPU (np. uniformy zmieniane co klatke - po jednym
    // na klatke w locie). *mapped dostaje wskaznik do zapisu.
    GpuBuffer createMappedBuffer(VkDeviceSize size, VkBufferUsageFlags usage, void** mapped);
    void flushMappedBuffer(const GpuBuffer& buffer);
    // Indeks biezacej klatki w locie (0..kFramesInFlight-1) - do wyboru zasobow per klatka.
    [[nodiscard]] std::uint32_t frameIndex() const { return static_cast<std::uint32_t>(m_frameNumber % kFramesInFlight); }
    // Tekstura RGBA8 (UNORM - jak swapchain) z mipmapami liczonymi na GPU; gotowa od najblizszej klatki.
    GpuTexture createTexture(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height);
    void destroyTexture(GpuTexture& texture);
    // Wspolny sampler: liniowy z mipmapami, powtarzanie (REPEAT), anizotropia, jesli GPU ja ma.
    [[nodiscard]] VkSampler sampler() const { return m_sampler; }
    // Niszczy bufor dopiero, gdy GPU skonczy wszystkie klatki, ktore mogly go uzywac.
    void destroyBuffer(GpuBuffer& buffer);
    void deferDestroy(std::function<void()> fn);

    void waitIdle();
    // Test odtwarzania po utracie GPU: nastepna klatka zglosi vk::DeviceLostError (menu Test w edytorze).
    void simulateDeviceLost() { m_simulateDeviceLost = true; }

    [[nodiscard]] vk::Context& context() { return *m_context; }
    [[nodiscard]] VkDevice device() const { return m_context->device(); }
    [[nodiscard]] VkFormat colorFormat() const { return m_swapchain->format(); }
    [[nodiscard]] VkFormat depthFormat() const { return m_depthFormat; }
    [[nodiscard]] std::uint32_t swapchainImageCount() const { return m_swapchain->imageCount(); }

private:
    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        GpuBuffer uniforms;            // FrameUniforms, stale zmapowany
        void* uniformsMapped = nullptr;
        VkDescriptorSet frameSet = VK_NULL_HANDLE;
    };
    struct PendingUpload {
        GpuBuffer staging;
        VkBuffer destination;
        VkDeviceSize size;
    };
    struct PendingImageUpload {
        GpuBuffer staging;
        VkImage image;
        std::uint32_t width, height, mipLevels;
    };
    struct Deletion {
        std::uint64_t frame;
        std::function<void()> fn;
    };

    void createFrames();
    void createSwapchainResources();
    void destroySwapchainResources();
    bool recreateSwapchain();
    void recordUploads(VkCommandBuffer cmd);
    void flushDeletions(bool all);

    Window& m_window;
    std::unique_ptr<vk::Context> m_context;
    std::unique_ptr<vk::Swapchain> m_swapchain;

    std::array<Frame, kFramesInFlight> m_frames{};
    VkDescriptorSetLayout m_frameSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
    std::vector<VkSemaphore> m_renderFinished; // jeden na obraz swapchaina

    VkFormat m_depthFormat = VK_FORMAT_UNDEFINED;
    VkImage m_depthImage = VK_NULL_HANDLE;
    VmaAllocation m_depthAllocation = nullptr;
    VkImageView m_depthView = VK_NULL_HANDLE;

    std::vector<PendingUpload> m_pendingUploads;
    std::vector<PendingImageUpload> m_pendingImages;
    VkSampler m_sampler = VK_NULL_HANDLE;
    bool m_simulateDeviceLost = false;
    std::deque<Deletion> m_deletions;

    glm::vec3 m_clearColor{0.0f};
    FrameContext m_current{};
    std::uint64_t m_frameNumber = 0;
    std::uint32_t m_imageIndex = 0;
    bool m_swapchainDirty = false;
    bool m_inFrame = false;
};

} // namespace kaput
