#include "kaput/core/Image.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstring>
#include <fstream>

#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include <stb_image.h>

namespace kaput {

bool isImageFile(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
}

std::optional<Image> decodeImage(std::span<const std::uint8_t> bytes, std::string* error) {
    if (bytes.empty() || bytes.size() > static_cast<std::size_t>(INT_MAX)) {
        if (error) *error = "pusty albo za duzy plik";
        return std::nullopt;
    }
    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 4);
    if (!pixels) {
        if (error) *error = stbi_failure_reason() ? stbi_failure_reason() : "nieznany format";
        return std::nullopt;
    }
    Image image;
    image.width = static_cast<std::uint32_t>(w);
    image.height = static_cast<std::uint32_t>(h);
    image.rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    // Odwracamy wiersze: v = 0 na dole obrazu (jak UV prymitywow, os Y w gore).
    const std::size_t row = static_cast<std::size_t>(w) * 4;
    for (int y = 0; y < h; ++y)
        std::memcpy(image.rgba.data() + static_cast<std::size_t>(h - 1 - y) * row, pixels + static_cast<std::size_t>(y) * row, row);
    stbi_image_free(pixels);
    return image;
}

std::optional<Image> loadImage(const std::filesystem::path& path, std::string* error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error) *error = "nie mozna otworzyc pliku";
        return std::nullopt;
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return decodeImage(bytes, error);
}

} // namespace kaput
