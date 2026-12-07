# Kaput Studio - edytor scen w stylu Roblox Studio (Dear ImGui + ImGuizmo).
add_executable(kaputstudio
    src/main.cpp
    src/EditorApp.cpp
    src/EditorContext.cpp
    src/UndoStack.cpp
    src/panels/MenuBar.cpp
    src/panels/Toolbar.cpp
    src/panels/Explorer.cpp
    src/panels/Properties.cpp
    src/panels/Toolbox.cpp
    src/panels/Output.cpp
    src/panels/ScriptEditor.cpp
    src/panels/Documents.cpp
    src/panels/ApiReference.cpp
    src/widgets/CodeEditor.cpp
    src/panels/Viewport.cpp
)

target_include_directories(kaputstudio PRIVATE src)
target_link_libraries(kaputstudio PRIVATE kaput)
kaput_configure_target(kaputstudio)

set_target_properties(kaputstudio PROPERTIES
    FOLDER "editor"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
