#pragma once

#include <array>
#include <glm/glm.hpp>

namespace kaput {

class Window;

// Wartosci zgodne z kodami GLFW.
enum class Key : int {
    Space = 32,
    Num0 = 48, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
    A = 65, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Escape = 256, Enter, Tab, Backspace,
    Right = 262, Left, Down, Up,
    F1 = 290, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    LeftShift = 340, LeftControl, LeftAlt,
    RightShift = 344, RightControl, RightAlt,
};

enum class MouseButton : int { Left = 0, Right = 1, Middle = 2 };

// Stan klawiatury/myszy odczytywany raz na klatke.
class Input {
public:
    void update(Window& window);

    [[nodiscard]] bool down(Key key) const;
    [[nodiscard]] bool pressed(Key key) const;  // wcisniety w tej klatce
    [[nodiscard]] bool released(Key key) const; // puszczony w tej klatce

    [[nodiscard]] bool mouseDown(MouseButton button) const;
    [[nodiscard]] bool mousePressed(MouseButton button) const;
    [[nodiscard]] glm::dvec2 mouseDelta() const { return m_mouseDelta; }
    [[nodiscard]] double scroll() const { return m_scroll; }

private:
    static constexpr int kKeyCount = 350;
    static constexpr int kButtonCount = 8;

    std::array<bool, kKeyCount> m_keys{};
    std::array<bool, kKeyCount> m_prevKeys{};
    std::array<bool, kButtonCount> m_buttons{};
    std::array<bool, kButtonCount> m_prevButtons{};
    glm::dvec2 m_lastMouse{0.0};
    glm::dvec2 m_mouseDelta{0.0};
    double m_scroll = 0.0;
    bool m_firstMouse = true;
};

} // namespace kaput
