add_executable(sandbox src/main.cpp)
target_link_libraries(sandbox PRIVATE kaput)
kaput_configure_target(sandbox)
set_target_properties(sandbox PROPERTIES
    FOLDER "Game"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

if(MSVC)
    set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT sandbox)
endif()
