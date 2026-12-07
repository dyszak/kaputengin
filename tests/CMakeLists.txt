add_executable(kaput_tests engine_tests.cpp)
target_link_libraries(kaput_tests PRIVATE kaput_core)
# Repozytorium (assets/materials - test wbudowanej biblioteki materialow)
target_compile_definitions(kaput_tests PRIVATE KAPUT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
kaput_configure_target(kaput_tests)
set_target_properties(kaput_tests PROPERTIES FOLDER "Tests")

add_test(NAME kaput_tests COMMAND kaput_tests)
