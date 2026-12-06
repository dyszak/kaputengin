#include "UndoStack.h"

#include <kaput/scene/SceneSerializer.h>

namespace kaput::editor {

using scene::SceneSerializer;

void UndoStack::record(const scene::Scene& scene) {
    m_undo.push_back(SceneSerializer::toJson(scene));
    if (m_undo.size() > m_limit) m_undo.pop_front();
    m_redo.clear();
}

bool UndoStack::undo(scene::Scene& scene) {
    if (m_undo.empty()) return false;
    m_redo.push_back(SceneSerializer::toJson(scene));
    const std::string snapshot = std::move(m_undo.back());
    m_undo.pop_back();
    return SceneSerializer::fromJson(scene, snapshot);
}

bool UndoStack::redo(scene::Scene& scene) {
    if (m_redo.empty()) return false;
    m_undo.push_back(SceneSerializer::toJson(scene));
    const std::string snapshot = std::move(m_redo.back());
    m_redo.pop_back();
    return SceneSerializer::fromJson(scene, snapshot);
}

void UndoStack::clear() {
    m_undo.clear();
    m_redo.clear();
}

} // namespace kaput::editor
