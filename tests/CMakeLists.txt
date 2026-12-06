add_executable(kaput_tests engine_tests.cpp)
target_link_libraries(kaput_tests PRIVATE kaput_core)
kaput_configure_target(kaput_tests)
set_target_properties(kaput_tests PROPERTIES FOLDER "Tests")

add_test(NAME kaput_tests COMMAND kaput_tests)
