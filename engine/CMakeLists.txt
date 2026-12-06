# -----------------------------------------------------------------------------
# kaput_core: logika niezalezna od grafiki (watki, matematyka, swiat, streaming)
# -----------------------------------------------------------------------------
add_library(kaput_core STATIC
    src/core/Log.cpp
    src/core/JobSystem.cpp
    src/math/Frustum.cpp
    src/world/FloatingOrigin.cpp
    src/world/TerrainGenerator.cpp
    src/world/ChunkMesher.cpp
    src/world/WorldStreamer.cpp
)
add_library(kaput::core ALIAS kaput_core)
target_include_directories(kaput_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(kaput_core PUBLIC glm::glm Threads::Threads)
kaput_configure_target(kaput_core)
set_target_properties(kaput_core PROPERTIES FOLDER "Engine")

# -----------------------------------------------------------------------------
# kaput: platforma (okno, wejscie), renderer OpenGL, kamera, petla silnika
# -----------------------------------------------------------------------------
add_library(kaput STATIC
    src/Engine.cpp
    src/platform/Window.cpp
    src/platform/Input.cpp
    src/render/GL.cpp
    src/render/Shader.cpp
    src/render/Mesh.cpp
    src/render/TerrainRenderer.cpp
    src/scene/FlyCamera.cpp
)
add_library(kaput::engine ALIAS kaput)
target_include_directories(kaput PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(kaput PUBLIC kaput_core PRIVATE glfw)
kaput_configure_target(kaput)
set_target_properties(kaput PROPERTIES FOLDER "Engine")
