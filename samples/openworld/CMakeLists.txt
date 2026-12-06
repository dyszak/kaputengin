add_executable(openworld src/main.cpp)
target_link_libraries(openworld PRIVATE kaput)
kaput_configure_target(openworld)
set_target_properties(openworld PROPERTIES FOLDER "Samples")
