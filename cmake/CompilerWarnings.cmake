# Wspolne ustawienia kompilatora dla celow projektu.
function(kaput_configure_target target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /MP)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow
            # Struktury Vulkan inicjalizujemy designated initializers - reszta pol celowo = 0.
            -Wno-missing-field-initializers)
    endif()
endfunction()
