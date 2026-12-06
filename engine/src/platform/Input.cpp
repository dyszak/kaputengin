#include "kaput/platform/Input.h"

#include "kaput/platform/Window.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <vector>

namespace kaput {
namespace {

// glfwGetKey z nieistniejacym kodem zglasza blad, wiec odpytujemy tylko znane klawisze.
const std::vector<int>& trackedKeys() {
    static const std::vector<int> keys = [] {
        std::vector<int> k;
        k.push_back(GLFW_KEY_SPACE);
        for (int c = GLFW_KEY_0; c <= GLFW_KEY_9; ++c) k.push_back(c);
        for (int c = GLFW_KEY_A; c <= GLFW_KEY_Z; ++c) k.push_back(c);
        for (int c = GLFW_KEY_ESCAPE; c <= GLFW_KEY_BACKSPACE; ++c) k.push_back(c);
        for (int c = GLFW_KEY_RIGHT; c <= GLFW_KEY_UP; ++c) k.push_back(c);
        for (int c = GLFW_KEY_F1; c <= GLFW_KEY_F12; ++c) k.push_back(c);
        for (int c = GLFW_KEY_LEFT_SHIFT; c <= GLFW_KEY_RIGHT_ALT; ++c) k.push_back(c);
        return k;
    }();
    return keys;
}

} // namespace

void Input::update(Window& window) {
    GLFWwindow* w = window.handle();

    m_prevKeys = m_keys;
    for (int key : trackedKeys()) m_keys[static_cast<std::size_t>(key)] = glfwGetKey(w, key) == GLFW_PRESS;

    m_prevButtons = m_buttons;
    for (int b = 0; b < kButtonCount; ++b) {
        m_buttons[static_cast<std::size_t>(b)] = glfwGetMouseButton(w, b) == GLFW_PRESS;
    }

    glm::dvec2 pos;
    glfwGetCursorPos(w, &pos.x, &pos.y);
    m_mouseDelta = m_firstMouse ? glm::dvec2(0.0) : pos - m_lastMouse;
    m_lastMouse = pos;
    m_firstMouse = false;

    m_scroll = window.consumeScroll();
}

bool Input::down(Key key) const {
    const auto i = static_cast<std::size_t>(key);
    return i < m_keys.size() && m_keys[i];
}
bool Input::pressed(Key key) const {
    const auto i = static_cast<std::size_t>(key);
    return i < m_keys.size() && m_keys[i] && !m_prevKeys[i];
}
bool Input::released(Key key) const {
    const auto i = static_cast<std::size_t>(key);
    return i < m_keys.size() && !m_keys[i] && m_prevKeys[i];
}
bool Input::mouseDown(MouseButton button) const {
    return m_buttons[static_cast<std::size_t>(button)];
}
bool Input::mousePressed(MouseButton button) const {
    const auto i = static_cast<std::size_t>(button);
    return m_buttons[i] && !m_prevButtons[i];
}

} // namespace kaput
