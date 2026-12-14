# Zaleznosci zewnetrzne pobierane automatycznie przy konfiguracji (FetchContent).
# Vulkan SDK NIE jest wymagany: naglowki, loader (volk), alokator (VMA) i kompilator
# shaderow (glslang) pobieraja sie same. Do uruchomienia wystarcza sterownik GPU z Vulkan 1.3.
include(FetchContent)

# Niektore starsze projekty deklaruja bardzo stare cmake_minimum_required.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)

# --- GLFW: okno i wejscie ---------------------------------------------------
set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_WAYLAND  OFF CACHE BOOL "" FORCE) # na Linuksie wystarczy X11

FetchContent_Declare(glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- GLM: matematyka --------------------------------------------------------
set(GLM_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- Vulkan: naglowki, volk (dynamiczny loader), VMA (alokator pamieci) ----
FetchContent_Declare(vulkan_headers
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG        v1.4.304
    GIT_SHALLOW    TRUE
    SYSTEM)

FetchContent_Declare(volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG        1.4.304
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _no_cmake) # budujemy volk.c sami (ponizej)

FetchContent_Declare(vma
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG        v3.2.1
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _no_cmake) # tylko naglowek

# --- Scena: EnTT (ECS) + JSON (zapis/odczyt scen) ----------------------------
FetchContent_Declare(entt
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG        v3.14.0
    GIT_SHALLOW    TRUE
    SYSTEM)

set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_Declare(nlohmann_json
    URL  https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)

# --- UI: Dear ImGui (galaz docking) + ImGuizmo (gizmo przesuwania/obrotu) ---
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.9b-docking
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _no_cmake)

FetchContent_Declare(imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        1.9
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _no_cmake)

# --- Skrypty: Lua 5.4 (oficjalne zrodla z lua.org, budowane ponizej) ---------
FetchContent_Declare(lua
    URL      https://www.lua.org/ftp/lua-5.4.7.tar.gz
    URL_HASH SHA256=9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR  _no_cmake)

# --- Fizyka: Jolt Physics ----------------------------------------------------
# DOUBLE_PRECISION: pozycje cial w double - tak jak world::WorldPos, wiec fizyka dziala
# tysiace km od srodka swiata bez floating origin po stronie fizyki.
set(DOUBLE_PRECISION                    ON  CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS                  OFF CACHE BOOL "" FORCE) # nie nadpisuj naszych flag
set(ENABLE_ALL_WARNINGS                 OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION        OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED              ON  CACHE BOOL "" FORCE) # Lua (jako C++) uzywa wyjatkow
set(CPP_RTTI_ENABLED                    ON  CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY     OFF CACHE BOOL "" FORCE)
set(GENERATE_DEBUG_SYMBOLS              OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED   OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE       OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL                      OFF CACHE BOOL "" FORCE)
if(MINGW)
    # GCC/MinGW nie wyrownuje stosu do 32 B dla AVX (znany blad) -> awarie. Zostajemy przy SSE4.2.
    foreach(opt USE_AVX USE_AVX2 USE_AVX512 USE_FMADD USE_F16C)
        set(${opt} OFF CACHE BOOL "" FORCE)
    endforeach()
endif()

FetchContent_Declare(jolt
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.3.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  Build
    SYSTEM)

# --- Obrazy: stb_image (tekstury materialow) ---------------------------------
FetchContent_Declare(stb
    URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR  _no_cmake) # tylko naglowki

# --- Wirtualna geometria: meshoptimizer (klastry, upraszczanie; demo/clusterlod.h = hierarchia LOD klastrow) ---
FetchContent_Declare(meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG        v1.3
    GIT_SHALLOW    TRUE
    SYSTEM)

FetchContent_MakeAvailable(glfw glm vulkan_headers volk vma entt nlohmann_json imgui imguizmo lua jolt stb meshoptimizer)
if(TARGET meshoptimizer)
    set_target_properties(meshoptimizer PROPERTIES FOLDER "ThirdParty")
    target_compile_options(meshoptimizer PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
endif()
# naglowek clusterlod.h (implementacja w geometry/ClusterMesh.cpp) - kopia z hakiem upraszczania lisci (1.9)
set(KAPUT_CLUSTERLOD_DIR ${CMAKE_BINARY_DIR}/kaput_clusterlod)
file(MAKE_DIRECTORY ${KAPUT_CLUSTERLOD_DIR})
set(CLUSTERLOD_SOURCE ${meshoptimizer_SOURCE_DIR}/demo/clusterlod.h)
set(CLUSTERLOD_DESTINATION ${KAPUT_CLUSTERLOD_DIR}/clusterlod.h)
include(${CMAKE_CURRENT_LIST_DIR}/PatchClusterLod.cmake)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/PatchClusterLod.cmake)
add_library(kaput_clusterlod INTERFACE)
target_include_directories(kaput_clusterlod SYSTEM INTERFACE ${KAPUT_CLUSTERLOD_DIR})
add_library(kaput_stb INTERFACE)
target_include_directories(kaput_stb SYSTEM INTERFACE ${stb_SOURCE_DIR})
if(TARGET Jolt)
    set_target_properties(Jolt PROPERTIES FOLDER "ThirdParty")
    target_compile_options(Jolt PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
endif()

# Lua jako biblioteka statyczna (bez interpretera lua.c i kompilatora luac.c).
# Kompilujemy ja jako C++: bledy Lua sa wtedy wyjatkami C++, a nie longjmp, wiec
# destruktory obiektow C++ w funkcjach API (engine/src/scripting) zawsze sie wykonaja.
# Konsekwencja: naglowki Lua dolaczamy BEZ extern "C" (nie uzywaj lua.hpp).
file(GLOB KAPUT_LUA_SOURCES "${lua_SOURCE_DIR}/src/*.c")
list(FILTER KAPUT_LUA_SOURCES EXCLUDE REGEX "/(lua|luac)\\.c$")
set_source_files_properties(${KAPUT_LUA_SOURCES} PROPERTIES LANGUAGE CXX)
add_library(kaput_lua STATIC ${KAPUT_LUA_SOURCES})
target_include_directories(kaput_lua SYSTEM PUBLIC "${lua_SOURCE_DIR}/src")
target_compile_options(kaput_lua PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
if(UNIX)
    target_compile_definitions(kaput_lua PRIVATE LUA_USE_POSIX)
    target_link_libraries(kaput_lua PRIVATE m)
endif()
set_target_properties(kaput_lua PROPERTIES LINKER_LANGUAGE CXX POSITION_INDEPENDENT_CODE ON FOLDER "ThirdParty")

add_library(kaput_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
    ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp)
target_include_directories(kaput_imgui SYSTEM PUBLIC
    ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imguizmo_SOURCE_DIR}/src)
target_compile_definitions(kaput_imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK IMGUI_DEFINE_MATH_OPERATORS)
target_link_libraries(kaput_imgui PUBLIC kaput_volk glfw)

add_library(kaput_volk STATIC ${volk_SOURCE_DIR}/volk.c)
target_include_directories(kaput_volk SYSTEM PUBLIC ${volk_SOURCE_DIR})
target_link_libraries(kaput_volk PUBLIC Vulkan::Headers ${CMAKE_DL_LIBS})
target_compile_definitions(kaput_volk PUBLIC VK_NO_PROTOTYPES)

add_library(kaput_vma INTERFACE)
target_include_directories(kaput_vma SYSTEM INTERFACE ${vma_SOURCE_DIR}/include)
target_link_libraries(kaput_vma INTERFACE kaput_volk)
target_compile_definitions(kaput_vma INTERFACE VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=1)

# --- Kompilator shaderow GLSL -> SPIR-V -------------------------------------
# glslang jest zawsze budowany ze zrodel jako biblioteka: silnik kompiluje w locie shadery
# uzytkownika (materialy, docs/SHADERS.md). Shadery silnika kompiluje glslangValidator z Vulkan SDK
# (jesli jest) albo zbudowany tu glslang-standalone.
set(ENABLE_OPT               OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL              OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER       OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES  ON  CACHE BOOL "" FORCE)
set(ENABLE_CTEST             OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS            OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL   OFF CACHE BOOL "" FORCE)

FetchContent_Declare(glslang
    GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
    GIT_TAG        15.1.0
    GIT_SHALLOW    TRUE
    SYSTEM)
FetchContent_MakeAvailable(glslang)

find_program(KAPUT_GLSLANG_EXECUTABLE glslangValidator
    HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
if(KAPUT_GLSLANG_EXECUTABLE)
    message(STATUS "kaputengin: using glslangValidator from ${KAPUT_GLSLANG_EXECUTABLE}")
    set(KAPUT_GLSLANG_COMMAND "${KAPUT_GLSLANG_EXECUTABLE}")
    set(KAPUT_GLSLANG_DEPENDS "")
else()
    message(STATUS "kaputengin: glslangValidator not found, using glslang built from source")
    set(KAPUT_GLSLANG_COMMAND "$<TARGET_FILE:glslang-standalone>")
    set(KAPUT_GLSLANG_DEPENDS glslang-standalone)
endif()

# Wbudowuje plik tekstowy w naglowek C++: "common/frame.glsl" -> "embedded/frame.glsl.h"
# z `inline constexpr std::string_view <var>`. Uzywane dla wspolnych plikow shaderow
# (te same naglowki dostaja shadery silnika przy budowaniu i shadery uzytkownika w locie).
set(KAPUT_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "")
function(kaput_embed_text target file var)
    get_filename_component(name "${file}" NAME)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded/${name}.h")
    add_custom_command(
        OUTPUT "${out}"
        COMMAND ${CMAKE_COMMAND} "-DIN=${CMAKE_CURRENT_SOURCE_DIR}/${file}" "-DOUT=${out}" -DVAR=${var}
                -P "${KAPUT_CMAKE_DIR}/EmbedText.cmake"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${file}" "${KAPUT_CMAKE_DIR}/EmbedText.cmake"
        COMMENT "Embedding ${name}"
        VERBATIM)
    target_sources(${target} PRIVATE "${out}")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endfunction()

# Kompiluje shadery do naglowkow C++ (tablice SPIR-V wbudowane w plik wykonywalny).
# Plik "terrain.vert" -> naglowek "shaders/terrain.vert.h" z tablica kSpv_terrain_vert.
function(kaput_compile_shaders target)
    set(outputs "")
    # Wspolne pliki dolaczane przez #include (np. shaders/common/frame.glsl).
    file(GLOB shared_includes CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/common/*.glsl")
    foreach(src IN LISTS ARGN)
        get_filename_component(name "${src}" NAME)
        string(REPLACE "." "_" var "${name}")
        set(out "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders/${name}.h")
        add_custom_command(
            OUTPUT  "${out}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders"
            COMMAND ${KAPUT_GLSLANG_COMMAND} -V --target-env vulkan1.3 --vn kSpv_${var}
                    -I"${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                    -o "${out}" "${CMAKE_CURRENT_SOURCE_DIR}/${src}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${src}" ${shared_includes} ${KAPUT_GLSLANG_DEPENDS}
            COMMENT "Compiling shader ${name}"
            VERBATIM)
        list(APPEND outputs "${out}")
    endforeach()
    target_sources(${target} PRIVATE ${outputs})
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endfunction()

foreach(dep glfw glm kaput_volk kaput_imgui glslang glslang-standalone glslang-default-resource-limits SPIRV GenericCodeGen MachineIndependent OSDependent)
    if(TARGET ${dep})
        set_target_properties(${dep} PROPERTIES FOLDER "ThirdParty")
    endif()
endforeach()
