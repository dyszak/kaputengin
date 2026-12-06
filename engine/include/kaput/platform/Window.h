#pragma once

#include <glm/glm.hpp>
#include <string>

struct GLFWwindow;

namespace kaput {

struct WindowDesc {
    std::string title = "kaputengin";
    int width = 1600;
    int height = 900;
    bool vsync = true;
};

// Okno systemowe + kontekst OpenGL 3.3 core (GLFW).
class Window {
public:
    explicit Window(const WindowDesc& desc);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] bool shouldClose() const;
    void requestClose();
    void pollEvents();
    void swapBuffers();

    void setTitle(const std::string& title);
    void setCursorCaptured(bool captured);
    [[nodiscard]] bool cursorCaptured() const { return m_cursorCaptured; }

    [[nodiscard]] glm::ivec2 framebufferSize() const;
    [[nodiscard]] GLFWwindow* handle() const { return m_window; }

    // Suma przewiniec kolka myszy od ostatniego wywolania.
    double consumeScroll();

private:
    GLFWwindow* m_window = nullptr;
    bool m_cursorCaptured = false;
    double m_scroll = 0.0;
};

} // namespace kaput
