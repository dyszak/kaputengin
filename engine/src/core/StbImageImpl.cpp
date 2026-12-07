// Implementacja stb_image (kod zewnetrzny - kompilowany bez ostrzezen, zob. engine/CMakeLists.txt).
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO          // pliki czytamy sami (sciezki Unicode na Windows)
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_BMP
#include <stb_image.h>
