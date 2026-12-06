#pragma once

#include <kaput/scene/Scene.h>

#include <cstddef>
#include <deque>
#include <string>

namespace kaput::editor {

// Cofanie/ponawianie oparte na migawkach sceny (JSON). Proste i zawsze poprawne:
// kazda zmiana (Wlasciwosci, gizmo, Eksplorator, wstawianie) zapisuje stan sprzed zmiany.
// Dla duzych scen mozna to pozniej zamienic na komendy (Command pattern) bez zmiany API.
class UndoStack {
public:
    explicit UndoStack(std::size_t limit = 100) : m_limit(limit) {}

    // Wywolaj PRZED zmiana sceny.
    void record(const scene::Scene& scene);
    bool undo(scene::Scene& scene);
    bool redo(scene::Scene& scene);
    void clear();

    [[nodiscard]] bool canUndo() const { return !m_undo.empty(); }
    [[nodiscard]] bool canRedo() const { return !m_redo.empty(); }

private:
    std::size_t m_limit;
    std::deque<std::string> m_undo;
    std::deque<std::string> m_redo;
};

} // namespace kaput::editor
