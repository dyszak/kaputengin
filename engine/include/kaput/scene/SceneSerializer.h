#pragma once

#include "kaput/scene/Scene.h"

#include <filesystem>
#include <string>

namespace kaput::scene {

// Zapis/odczyt sceny do JSON (pliki *.kscene). Format jest czytelny dla czlowieka
// i nadaje sie do kontroli wersji (git diff). Opis formatu: docs/SCENE_FORMAT.md.
class SceneSerializer {
public:
    static constexpr int kFormatVersion = 1;

    [[nodiscard]] static std::string toJson(const Scene& scene);
    // Czysci scene i wczytuje dane. Przy bledzie zwraca false i wypelnia error.
    static bool fromJson(Scene& scene, const std::string& json, std::string* error = nullptr);

    static bool saveToFile(const Scene& scene, const std::filesystem::path& path, std::string* error = nullptr);
    static bool loadFromFile(Scene& scene, const std::filesystem::path& path, std::string* error = nullptr);

    // Biblioteka materialow: plik *.kmat (JSON) z jednym materialem - docs/SHADERS.md.
    [[nodiscard]] static std::string materialToKmat(const std::string& name, const MaterialComponent& material);
    static bool materialFromKmat(const std::string& text, std::string& name, MaterialComponent& material,
                                 std::string* error = nullptr);
};

} // namespace kaput::scene
