# cmake -DIN=<plik> -DOUT=<naglowek> -DVAR=<nazwa> -P EmbedText.cmake
file(READ "${IN}" content)
set(delim "KAPUT_EMBED")
file(WRITE "${OUT}" "#pragma once\n// Wygenerowane z ${IN} - nie edytuj.\n#include <string_view>\ninline constexpr std::string_view ${VAR} = R\"${delim}(${content})${delim}\";\n")
