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
# Vulkan: glebia w zakresie [0, 1] (uzywamy reverse-Z).
target_compile_definitions(kaput_core PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)
kaput_configure_target(kaput_core)
set_target_properties(kaput_core PROPERTIES FOLDER "Engine")

# -----------------------------------------------------------------------------
# kaput: platforma (okno, wejscie), renderer Vulkan, kamera, petla silnika
# -----------------------------------------------------------------------------
add_library(kaput STATIC
    src/Engine.cpp
    src/platform/Window.cpp
    src/platform/Input.cpp
    src/render/vk/VkCommon.cpp
    src/render/vk/VmaImpl.cpp
    src/render/vk/Context.cpp
    src/render/vk/Swapchain.cpp
    src/render/vk/Pipeline.cpp
    src/render/Renderer.cpp
    src/render/TerrainRenderer.cpp
    src/scene/FlyCamera.cpp
)
add_library(kaput::engine ALIAS kaput)
target_include_directories(kaput PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(kaput PUBLIC kaput_core kaput_volk kaput_vma PRIVATE glfw)
kaput_configure_target(kaput)
set_target_properties(kaput PROPERTIES FOLDER "Engine")

kaput_compile_shaders(kaput
    shaders/terrain.vert
    shaders/terrain.frag
)

# Implementacja VMA to kod zewnetrzny - bez ostrzezen.
if(MSVC)
    set_source_files_properties(src/render/vk/VmaImpl.cpp PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties(src/render/vk/VmaImpl.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()
