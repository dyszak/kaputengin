#pragma once

#include "kaput/math/ShadowClipmap.h"
#include "kaput/render/DepthPyramid.h"
#include "kaput/render/GpuTimer.h"
#include "kaput/render/GraphicsSettings.h"
#include "kaput/render/PostProcess.h"
#include "kaput/render/ScreenEffects.h"
#include "kaput/render/SkyProbe.h"
#include "kaput/render/vk/Context.h"
#include "kaput/render/vk/Swapchain.h"
#include "kaput/render/vk/VkCommon.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <vector>

namespace kaput {

class Window;
struct LightClusterGrid;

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
    VkExtent2D extent{};      // rozmiar okna (swapchain)
    VkExtent2D sceneExtent{}; // rozmiar celu sceny (okno x skala renderowania)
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
    // Cienie kaskadowe (CSM): macierze swiatla w przestrzeni renderowania (uv = xy * 0.5 + 0.5, glebia reverse-Z).
    glm::mat4 shadowMatrices[4]{glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f)};
    glm::vec4 cascadeSplits{0.0f}; // dalekie granice kaskad (odleglosc od kamery, m)
    glm::vec4 cascadeTexel{0.0f};  // rozmiar teksela mapy cieni w metrach (na kaskade)
    glm::vec4 shadowParams{0.0f};  // x = cienie wlaczone (0/1), y = 1 / rozmiar mapy, z = zasieg cieni (m), w = sila
    // Swiatla punktowe i reflektory (klastry, math/LightClusters.h) - bufory w set 0, binding 2-4.
    glm::vec4 viewport{0.0f};      // xy = rozmiar celu sceny (px), zw = 1 / rozmiar
    glm::vec4 clusterGrid{0.0f};   // xyz = klastry (kafle X, Y, plastry glebi), w = liczba swiatel
    glm::vec4 clusterDepth{0.0f};  // x = skala, y = przesuniecie plastra (log glebokosci), z = near, w = far
    glm::vec4 cameraForward{0.0f}; // xyz = kierunek patrzenia kamery
    // Kopia sceny dla przezroczystych (Renderer::beginTransparentPass): set 0, binding 5 = kolor, 6 = glebia.
    glm::mat4 invViewProj{1.0f};   // odwrotnosc viewProj (glebia -> pozycja)
    glm::vec4 sceneParams{0.0f};   // x = kopia sceny dostepna (0/1), y = liczba mipow koloru, z = odbicia SSR, w = zarezerwowane
    // Chmury wolumetryczne (frame.glsl: kaputClouds, cloudShadow).
    glm::vec4 cloudParams{0.0f};   // x = zachmurzenie 0..1 (0 = brak), y = kroki raymarchingu (0 = plaska warstwa)
    glm::vec4 cloudOrigin{0.0f};   // xyz = pozycja renderowania -> wspolrzedne chmur (origin - wiatr, xz modulo okres), w = sila cieni
    // TAA (ScreenEffects): ruch kamery miedzy klatkami i przesuniecie subpikselowe.
    glm::mat4 prevViewProj{1.0f};  // viewProj poprzedniej klatki bez jittera, w biezacej przestrzeni renderowania
    glm::vec4 taaParams{0.0f};     // xy = jitter tej klatki (NDC), z = TAA wlaczone (0/1), w = numer klatki % 1024
    glm::vec4 envParams{0.0f};     // x = oswietlenie z otoczenia (IBL) gotowe, y = mipy odbic (uzupelnia Renderer)
    glm::vec4 windParams{0.0f};    // x = sila wiatru 0..1 (scena: terrain.wind; drzewa w klastrach, 1.9c)
    glm::vec4 foliageParams{0.0f}; // x = przesuniecie probki cienia drzew ku sloncu (teksele; blad uproszczenia
                                   // drzew w mapie cieni: clusterShadowError * foliageShadowError)
    // Kolejne pola dopisuj NA KONCU (i w shaders/common/frame.glsl) - to stabilne API dla
    // wlasnych shaderow uzytkownika (docs/SHADERS.md).
};
static_assert(sizeof(FrameUniforms) == 752, "FrameUniforms musi odpowiadac blokowi FrameData w frame.glsl (std140)");

// Swiatlo punktowe / reflektor na GPU (std430, frame.glsl: KaputLight). Kolor liniowy, juz razy jasnosc.
struct GpuLight {
    glm::vec4 positionRange{0.0f};  // xyz = pozycja (przestrzen renderowania), w = zasieg (m)
    glm::vec4 colorInner{0.0f};     // rgb = kolor * jasnosc, w = cos kata wewnetrznego (reflektor)
    glm::vec4 directionOuter{0.0f, -1.0f, 0.0f, -2.0f}; // xyz = kierunek swiecenia, w = cos kata zewn. (< -1: punktowe)
};
static_assert(sizeof(GpuLight) == 48);

struct RendererDesc {
    bool vsync = true;
    bool enableValidation = false;
    GraphicsSettings graphics; // MSAA, skala renderowania, cienie, bloom... (zmiana w locie: setGraphics)
};

// Renderer Vulkan: zarzadza swapchainem, klatkami w locie (frames in flight),
// buforem glebi (reverse-Z, D32), wysylaniem danych na GPU i bezpiecznym, opoznionym
// niszczeniem zasobow (GPU moze jeszcze ich uzywac w poprzednich klatkach).
//
// Konwencje: viewport z ujemna wysokoscia (oś Y w gore jak w OpenGL),
// glebia reverse-Z: czyszczona do 0, test GREATER_OR_EQUAL.
//
// Przebiegi klatki (dynamic rendering): [beginShadowPass(k)/endShadowPass x kaskady] -> beginMainPass (scena do
// obrazu HDR RGBA16F w skali renderowania, MSAA rozwiazywane do niego) -> [beginTransparentPass: kopia koloru
// (z mipami) i glebi sceny dla wody i przezroczystych, dalej ten sam cel] -> beginOverlayPass (postprocess: bloom,
// ekspozycja, tonemapping do swapchaina; potem UI na swapchainie, bez glebi i MSAA) -> endFrame.
// Kazdy krok jest opcjonalny: endFrame/beginOverlayPass same rozpoczna glowny przebieg (czyszczenie ekranu).
class Renderer {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;
    static constexpr std::uint32_t kShadowCascades = 4;
    static constexpr std::uint32_t kMaxLights = 4096;
    static constexpr std::uint32_t kClusterTilesX = 16, kClusterTilesY = 9, kClusterSlices = 24;
    static constexpr std::uint32_t kMaxLightIndices = 1u << 17;
    static constexpr VkFormat kSceneColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

    Renderer(Window& window, const RendererDesc& desc);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Zwraca nullptr, jesli klatki nie da sie teraz narysowac (np. okno zminimalizowane).
    FrameContext* beginFrame();
    void endFrame();

    // Kolor tla sceny (jak na ekranie - zamieniany na liniowy).
    void setClearColor(const glm::vec3& color) { m_clearColor = color; }

    // Przebiegi (zob. opis klasy). beginShadowPass ustawia viewport na cala mape cieni (Y bez odwracania).
    void beginShadowPass(std::uint32_t cascade);
    void endShadowPass();
    // Wirtualna mapa cieni (1.12, GraphicsSettings::virtualShadows): zamiast kaskad jeden przebieg na cala pule stron,
    // z zachowana trescia (zmieniane strony czysci i rysuje VirtualShadowMap); konczy go endShadowPass.
    void beginShadowPages();
    [[nodiscard]] bool virtualShadows() const { return m_shadowVirtual; }
    [[nodiscard]] std::uint32_t shadowPoolPages() const { return m_shadowPoolPages; }
    [[nodiscard]] VkExtent2D shadowPoolExtent() const { return m_shadowExtent; }
    [[nodiscard]] std::uint64_t shadowGeneration() const { return m_shadowGeneration; } // zmiana = nowy, pusty obraz
    [[nodiscard]] const GpuBuffer& shadowPages() const { return m_shadowPages; }        // set 0 / binding 10
    // Oznaczanie stron potrzebnych pikselom (compute, poza renderowaniem): wolane w beginTransparentPass zaraz po kopii
    // glebi sceny (binding 6). Wazne tylko w tej klatce.
    void setShadowMarkPass(std::function<void(VkCommandBuffer)> mark) { m_shadowMark = std::move(mark); }
    static constexpr std::uint32_t kShadowPoolRow = 64;           // stron w wierszu puli
    static constexpr VkDeviceSize kShadowPagesBytes = 437024;     // frame.glsl: KaputShadowPages
    void beginMainPass();
    // Po nieprzezroczystych: kopiuje kolor (z mipami) i glebie sceny do tekstur czytanych w shaderach
    // (sceneColor/sceneDepth w frame.glsl) i wznawia rysowanie w tym samym celu. Najwyzej raz na klatke.
    void beginTransparentPass();
    void beginOverlayPass();
    // Liczba poziomow mip kopii koloru sceny (do FrameUniforms::sceneParams.y).
    [[nodiscard]] std::uint32_t sceneCopyMips() const { return m_sceneCopyMips; }
    // Przesuniecie subpikselowe TAA tej klatki w NDC (0, gdy TAA wylaczone) - dla macierzy kamery.
    [[nodiscard]] glm::vec2 taaJitter() const { return m_taaJitter; }
    // Wektory ruchu obiektow dla TAA: funkcja rysujaca ruchome obiekty (pipeline'y z kolorem
    // ScreenEffects::kVelocityFormat, bez glebi, 1 probka; set 0 = dane klatki), wywolywana w beginOverlayPass
    // po koncowej kopii glebi. Wazna tylko w tej klatce (beginFrame ja czysci).
    void setVelocityPass(std::function<void(VkCommandBuffer)> draw) { m_velocityDraw = std::move(draw); }
    // Odrzucanie zaslonietych (GraphicsSettings::occlusionCulling): piramida Hi-Z z glebi nieprzezroczystych
    // powstaje w beginTransparentPass (set 0 / binding 9). hizHistoryValid() = jest piramida z poprzedniej
    // klatki (do pierwszego przebiegu odrzucania, z FrameUniforms::prevViewProj). Funkcja z setOcclusionPass
    // (compute, poza renderowaniem) wola sie zaraz po zbudowaniu piramidy tej klatki - drugi przebieg
    // odrzucania; obiekty, ktore wybierze, rysuje sie po beginTransparentPass. Wazna tylko w tej klatce.
    void setOcclusionPass(std::function<void(VkCommandBuffer)> cull) { m_occlusionPass = std::move(cull); }
    [[nodiscard]] bool hizHistoryValid() const {
        return m_graphics.occlusionCulling && m_hizBuiltFrame != kNoFrame && m_hizBuiltFrame + 1 == m_frameNumber;
    }
    // Pomiar czasu GPU: etap klatki od tego miejsca w buforze polecen (Renderer sam oznacza przebiegi;
    // SceneRenderer dzieli przygotowanie i scene na rodzaje obiektow). Wyniki z opoznieniem kFramesInFlight.
    void gpuPhase(GpuPhase phase) {
        if (m_inFrame) m_gpuTimer->phase(m_current.cmd, phase);
    }
    [[nodiscard]] const GpuTimings& gpuTimings() const { return m_gpuTimer->smoothed(); }     // wygladzone
    [[nodiscard]] const GpuTimings& gpuTimingsLast() const { return m_gpuTimer->last(); }     // ostatnia klatka
    // Upscaling TAA aktywny (renderScale < 1 i TAA): postprocess w rozdzielczosci okna.
    [[nodiscard]] bool taaUpscaling() const { return m_appliedUpscale; }

    // Jakosc grafiki: zmiany (MSAA, skala, rozmiar mapy cieni) wchodza od nastepnej klatki.
    void setGraphics(const GraphicsSettings& settings);
    [[nodiscard]] const GraphicsSettings& graphics() const { return m_graphics; }
    // Wyglad koncowego obrazu (ekspozycja, bloom, korekcja koloru) - co klatke ze sceny.
    void setPostProcess(const PostProcessParams& params) { m_postParams = params; }
    // Swiatla tej klatki i ich klastry (miedzy beginFrame i beginMainPass). Nadmiar ponad kMaxLights pomijany.
    void setLights(std::span<const GpuLight> lights, const LightClusterGrid& clusters);

    // MSAA: 1, 2, 4, 8 (zaokraglane w dol do tego, co obsluguje GPU); zmiana od nastepnej klatki.
    // Pipeline'y sceny musza miec desc.samples = sampleCount() (porownuj z zapamietana wartoscia).
    void setMsaa(int samples);
    [[nodiscard]] int msaa() const { return static_cast<int>(m_samples); }
    [[nodiscard]] VkSampleCountFlagBits sampleCount() const { return m_samples; }
    [[nodiscard]] int maxMsaa() const;
    [[nodiscard]] std::uint32_t shadowMapSize() const { return m_shadowSize; }
    [[nodiscard]] VkFormat shadowFormat() const { return m_shadowFormat; }

    // Ustawia dane klatki (wywolywac miedzy beginFrame i endFrame, przed rysowaniem).
    void setFrameUniforms(const FrameUniforms& uniforms);
    [[nodiscard]] VkDescriptorSetLayout frameSetLayout() const { return m_frameSetLayout; }
    [[nodiscard]] VkDescriptorSet frameSet() const;

    // Tworzy bufor w pamieci GPU i kolejkuje kopie danych (wykona sie na poczatku najblizszej klatki).
    GpuBuffer createBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage);
    // Bufor w pamieci GPU bez danych poczatkowych (zapisywany przez GPU, np. compute).
    GpuBuffer createDeviceBuffer(VkDeviceSize size, VkBufferUsageFlags usage);
    // Adres bufora dla shaderow (GL_EXT_buffer_reference); bufor z VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT.
    [[nodiscard]] VkDeviceAddress bufferAddress(const GpuBuffer& buffer) const;
    // Bufor stale zmapowany w pamieci widocznej dla CPU (np. uniformy zmieniane co klatke - po jednym
    // na klatke w locie). *mapped dostaje wskaznik do zapisu.
    GpuBuffer createMappedBuffer(VkDeviceSize size, VkBufferUsageFlags usage, void** mapped);
    void flushMappedBuffer(const GpuBuffer& buffer);
    // Bufor do odczytu wynikow GPU przez CPU (cel kopii; po jednym na klatke w locie, czytany po jej
    // zakonczeniu, np. w nastepnym uzyciu tego frameIndex). Przed odczytem invalidateMappedBuffer.
    GpuBuffer createReadbackBuffer(VkDeviceSize size, void** mapped);
    void invalidateMappedBuffer(const GpuBuffer& buffer);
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
    [[nodiscard]] VkFormat colorFormat() const { return m_swapchain->format(); } // swapchain (UI)
    [[nodiscard]] VkFormat sceneColorFormat() const { return kSceneColorFormat; } // pipeline'y sceny (HDR)
    [[nodiscard]] VkExtent2D sceneExtent() const { return m_sceneExtent; }
    [[nodiscard]] VkFormat depthFormat() const { return m_depthFormat; }
    [[nodiscard]] std::uint64_t frameNumber() const { return m_frameNumber; } // biezaca klatka (od 1)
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
        GpuBuffer lights, clusters, lightIndices; // swiatla i klastry (stale zmapowane)
        void* lightsMapped = nullptr;
        void* clustersMapped = nullptr;
        void* indicesMapped = nullptr;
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
    void copySceneForTransparent(VkCommandBuffer cmd);
    void copyDepth(VkCommandBuffer cmd);
    void copySceneColor(VkCommandBuffer cmd);
    void beginSceneRendering(bool load);
    void createShadowMap();
    void beginShadowRendering(std::uint32_t layer, VkAttachmentLoadOp loadOp);
    [[nodiscard]] bool wantsVirtualShadows() const { return m_graphics.virtualShadows && m_context->clipDistance(); }
    void destroyShadowMap();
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
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;
    int m_requestedMsaa = 1;
    VkImage m_msaaImage = VK_NULL_HANDLE; // kolor MSAA (gdy m_samples > 1), rozwiazywany do swapchaina
    VmaAllocation m_msaaAllocation = nullptr;
    VkImageView m_msaaView = VK_NULL_HANDLE;
    VkImage m_hdrImage = VK_NULL_HANDLE; // wynik sceny (liniowy HDR), wejscie postprocesu
    VmaAllocation m_hdrAllocation = nullptr;
    VkImageView m_hdrView = VK_NULL_HANDLE;
    VkExtent2D m_sceneExtent{};
    // Kopie sceny dla przezroczystych (set 0, binding 5 i 6), zawsze w SHADER_READ_ONLY poza kopiowaniem.
    VkImage m_sceneCopyImage = VK_NULL_HANDLE;
    VmaAllocation m_sceneCopyAllocation = nullptr;
    VkImageView m_sceneCopyView = VK_NULL_HANDLE;
    std::uint32_t m_sceneCopyMips = 1;
    VkImage m_depthCopyImage = VK_NULL_HANDLE;
    VmaAllocation m_depthCopyAllocation = nullptr;
    VkImageView m_depthCopyView = VK_NULL_HANDLE;
    VkSampler m_copySampler = VK_NULL_HANDLE;  // liniowy, mipy, clamp
    VkSampler m_depthSampler = VK_NULL_HANDLE; // najblizszy, clamp
    bool m_copiesInitialized = false;
    bool m_transparentDone = false;
    GraphicsSettings m_graphics;
    float m_appliedScale = 1.0f;
    bool m_appliedUpscale = false;
    std::function<void(VkCommandBuffer)> m_velocityDraw;
    std::function<void(VkCommandBuffer)> m_occlusionPass;
    std::unique_ptr<DepthPyramid> m_hiz; // piramida Hi-Z (set 0 / binding 9)
    std::unique_ptr<GpuTimer> m_gpuTimer; // czasy etapow klatki na GPU
    static constexpr std::uint64_t kNoFrame = ~std::uint64_t{0};
    std::uint64_t m_hizBuiltFrame = kNoFrame;
    [[nodiscard]] bool wantsUpscale() const { return m_graphics.taa && m_graphics.renderScale < 0.999f; }
    std::unique_ptr<PostProcess> m_post;
    std::unique_ptr<ScreenEffects> m_effects; // SSAO, TAA
    std::unique_ptr<SkyProbe> m_skyProbe;     // oswietlenie z otoczenia (IBL)
    bool m_envUpdated = false;  // SkyProbe::update w tej klatce
    bool m_envEnabled = false;  // IBL wlaczone w poprzedniej klatce
    void updateEnvironment();   // przed pierwszym przebiegiem (poza renderowaniem)
    void writeEnvironmentDescriptors();
    glm::vec2 m_taaJitter{0.0f};
    bool m_uniformsSet = false;   // setFrameUniforms w tej klatce
    bool m_taaJitterUsed = false; // scena narysowana z jitterem TAA
    bool m_taaLastFrame = false;  // poprzednia klatka miala TAA (inaczej historia od nowa)
    PostProcessParams m_postParams;
    double m_lastFrameTime = 0.0;
    double m_frameDt = 0.0;

    // Mapa cieni: tablica glebi (warstwa = kaskada), miedzy klatkami w SHADER_READ_ONLY_OPTIMAL.
    VkFormat m_shadowFormat = VK_FORMAT_UNDEFINED;
    std::uint32_t m_shadowSize = 0;
    bool m_shadowVirtual = false;       // pula stron zamiast kaskad
    std::uint32_t m_shadowPoolPages = 0;
    std::uint32_t m_shadowLayers = kShadowCascades;
    VkExtent2D m_shadowExtent{};
    std::uint64_t m_shadowGeneration = 0;
    GpuBuffer m_shadowPages; // tablica stron (binding 10)
    std::function<void(VkCommandBuffer)> m_shadowMark;
    VkImage m_shadowImage = VK_NULL_HANDLE;
    VmaAllocation m_shadowAllocation = nullptr;
    VkImageView m_shadowArrayView = VK_NULL_HANDLE;
    std::array<VkImageView, kShadowCascades> m_shadowLayerViews{};
    VkSampler m_shadowSampler = VK_NULL_HANDLE;
    bool m_shadowInitialized = false; // pierwsze przejscie z UNDEFINED
    bool m_shadowWritten = false;     // w tej klatce rysowano do mapy cieni

    enum class Pass { None, Shadow, Main, Overlay };
    Pass m_pass = Pass::None;
    bool m_mainDone = false;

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
