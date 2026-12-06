cmake_minimum_required(VERSION 3.25)

project(kaputengin
    VERSION 0.2.0
    DESCRIPTION "Silnik gier 3D z obsluga otwartego swiata"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

option(KAPUT_BUILD_EDITOR  "Buduj edytor Kaput Studio"        ON)
option(KAPUT_BUILD_SAMPLES "Buduj przyklady (samples/)"       ON)
option(KAPUT_BUILD_TESTS   "Buduj testy jednostkowe"          ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Dependencies)

find_package(Threads REQUIRED)

add_subdirectory(engine)

if(KAPUT_BUILD_EDITOR)
    add_subdirectory(editor)
endif()

if(KAPUT_BUILD_SAMPLES)
    add_subdirectory(samples)
endif()

if(KAPUT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
