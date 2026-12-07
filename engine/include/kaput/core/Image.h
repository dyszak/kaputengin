#pragma once

// Obrazy (tekstury materialow): odczyt PNG/JPG/TGA/BMP przez stb_image do RGBA8. Bez GPU - testowane w tests/.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kaput {

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba; // width * height * 4, pierwszy wiersz = dol obrazu (v = 0, jak UV)
};

// Rozszerzenia plikow, ktore umiemy wczytac (z kropka, male litery).
[[nodiscard]] bool isImageFile(const std::filesystem::path& path);
[[nodiscard]] std::optional<Image> decodeImage(std::span<const std::uint8_t> bytes, std::string* error = nullptr);
[[nodiscard]] std::optional<Image> loadImage(const std::filesystem::path& path, std::string* error = nullptr);

} // namespace kaput
