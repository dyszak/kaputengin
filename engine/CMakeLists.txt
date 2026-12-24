# =============================================================================
# kaput_core - logika bez grafiki i okna (w pelni testowalna w tests/)
#   core/      podstawy: log, watki, UUID
#   math/      frustum, promienie (picking)
#   geometry/  siatki CPU, prymitywy (blok, kula, walec...)
#   world/     otwarty swiat: teren, chunki, streaming, floating origin
#   scene/     scena: encje (EnTT), komponenty, hierarchia, zapis/odczyt JSON
#   scripting/ skrypty Lua (Kaput Lua API), leksyka i baza wiedzy API dla edytora
#   physics/   fizyka (Jolt): Party, teren, postac gracza, kontakty
#   shader/    wlasne shadery uzytkownika: kompilacja GLSL w locie (glslang), shadery "surface"
# =============================================================================
add_library(kaput_core STATIC
    src/core/Log.cpp
    src/core/JobSystem.cpp
    src/core/UUID.cpp
    src/core/Image.cpp
    src/core/StbImageImpl.cpp
    src/math/Frustum.cpp
    src/math/ShadowCascades.cpp
    src/math/ShadowClipmap.cpp
    src/math/LightClusters.cpp
    src/math/Ray.cpp
    src/geometry/Primitives.cpp
    src/geometry/TreeGeometry.cpp
    src/geometry/ClusterMesh.cpp
    src/geometry/VoxelMesh.cpp
    src/geometry/CanopyMap.cpp
    src/world/FloatingOrigin.cpp
    src/world/TerrainGenerator.cpp
    src/world/ChunkMesher.cpp
    src/world/WorldStreamer.cpp
    src/world/Vegetation.cpp
    src/scene/Scene.cpp
    src/scene/SceneSerializer.cpp
    src/scripting/ScriptEngine.cpp
    src/scripting/LuaLexer.cpp
    src/scripting/ApiDocs.cpp
    src/scripting/ShaderDocs.cpp
    src/physics/PhysicsWorld.cpp
    src/shader/ShaderCompiler.cpp
    src/shader/SurfaceShader.cpp
)
add_library(kaput::core ALIAS kaput_core)
target_include_directories(kaput_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(kaput_core PUBLIC glm::glm Threads::Threads EnTT::EnTT nlohmann_json::nlohmann_json
    PRIVATE kaput_lua Jolt glslang glslang-default-resource-limits kaput_stb meshoptimizer kaput_clusterlod)
# shaders/common/frame.glsl wbudowany w program - ten sam plik dostaja shadery uzytkownika
kaput_embed_text(kaput_core shaders/common/frame.glsl kFrameGlsl)
# Wariant klastrowy materialow (1.8b): odtworzenie piksela z bufora widocznosci jak cluster_resolve.frag
kaput_embed_text(kaput_core shaders/common/cluster.glsl kClusterGlsl)
kaput_embed_text(kaput_core shaders/common/cluster_resolve.glsl kClusterResolveGlsl)
kaput_embed_text(kaput_core shaders/common/cluster_wind.glsl kClusterWindGlsl)
kaput_embed_text(kaput_core shaders/common/cluster_pixel.glsl kClusterPixelGlsl)
# Vulkan: glebia w zakresie [0, 1] (uzywamy reverse-Z); gtx/* (decompose, quaternion).
target_compile_definitions(kaput_core PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_ENABLE_EXPERIMENTAL)
kaput_configure_target(kaput_core)
set_target_properties(kaput_core PROPERTIES FOLDER "Engine")

# =============================================================================
# kaput - wszystko, co potrzebuje okna i GPU
#   platform/  okno, klawiatura, mysz (GLFW)
#   render/vk/ niskopoziomowa warstwa Vulkan (Context, Swapchain, Pipeline)
#   render/    Renderer (klatki), renderery terenu i siatek, SceneRenderer
#   camera/    kamery
#   ui/        Dear ImGui (warstwa UI dla edytora i debug-overlay w grach)
#   Engine     petla glowna + Application
# =============================================================================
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
    src/render/MeshRenderer.cpp
    src/render/TextureCache.cpp
    src/render/EnvironmentRenderer.cpp
    src/render/PostProcess.cpp
    src/render/ScreenEffects.cpp
    src/render/SkyProbe.cpp
    src/render/SceneRenderer.cpp
    src/render/TreeRenderer.cpp
    src/render/DepthPyramid.cpp
    src/render/VirtualShadowMap.cpp
    src/render/GpuTimer.cpp
    src/render/ClusterRenderer.cpp
    src/render/ClusterTestForest.cpp
    src/camera/FlyCamera.cpp
    src/ui/ImGuiLayer.cpp
)
add_library(kaput::engine ALIAS kaput)
target_include_directories(kaput PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(kaput PUBLIC kaput_core kaput_volk kaput_vma kaput_imgui PRIVATE glfw)
kaput_configure_target(kaput)
set_target_properties(kaput PROPERTIES FOLDER "Engine")

kaput_compile_shaders(kaput
    shaders/terrain.vert
    shaders/terrain.frag
    shaders/mesh.vert
    shaders/mesh.frag
    shaders/shadow_mesh.vert
    shaders/shadow_terrain.vert
    shaders/sky.vert
    shaders/sky.frag
    shaders/water.vert
    shaders/water.frag
    shaders/post.vert
    shaders/bloom_down.frag
    shaders/bloom_up.frag
    shaders/composite.frag
    shaders/exposure.comp
    shaders/ssao.frag
    shaders/ssao_blur.frag
    shaders/ssao_apply.frag
    shaders/taa.frag
    shaders/grass.vert
    shaders/grass.frag
    shaders/grass_cull.comp
    shaders/grass_velocity.vert
    shaders/grass_shadow.vert
    shaders/velocity_mesh.vert
    shaders/velocity.frag
    shaders/env_capture.comp
    shaders/env_filter.comp
    shaders/tree_cull.comp
    shaders/hiz.comp
    shaders/cluster_cull.comp
    shaders/cluster.vert
    shaders/cluster.frag
    shaders/cluster_vis.frag
    shaders/cluster_classify.comp
    shaders/cluster_raster.comp
    shaders/cluster_resolve.vert
    shaders/cluster_resolve.frag
    shaders/cluster_velocity.frag
    shaders/cluster_voxel.comp
    shaders/forest_proxy_bake.comp
    shaders/forest_proxy.vert
    shaders/forest_proxy.frag
    shaders/shadow_pages.comp
    shaders/shadow_mark.comp
    shaders/shadow_clear.vert
    shaders/shadow_page_terrain.comp
    shaders/shadow_page_terrain.vert
    shaders/shadow_page_forest.vert
    shaders/shadow_page_forest.frag
    shaders/shadow_page_mesh.comp
    shaders/shadow_page_mesh.vert
    shaders/cluster_page.vert
    shaders/grass_page.comp
    shaders/grass_page.vert
)

# Implementacje VMA i stb_image to kod zewnetrzny - bez ostrzezen.
if(MSVC)
    set_source_files_properties(src/render/vk/VmaImpl.cpp src/core/StbImageImpl.cpp PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties(src/render/vk/VmaImpl.cpp src/core/StbImageImpl.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()
