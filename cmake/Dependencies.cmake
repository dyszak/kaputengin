# Zaleznosci zewnetrzne pobierane automatycznie przy konfiguracji (FetchContent).
include(FetchContent)

# Niektore starsze projekty deklaruja bardzo stare cmake_minimum_required.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)

# --- GLFW: okno, kontekst OpenGL, wejscie -----------------------------------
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

# --- GLM: matematyka (wektory, macierze, double precision) ------------------
set(GLM_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE
    SYSTEM)

FetchContent_MakeAvailable(glfw glm)

foreach(dep glfw glm)
    if(TARGET ${dep})
        set_target_properties(${dep} PROPERTIES FOLDER "ThirdParty")
    endif()
endforeach()
