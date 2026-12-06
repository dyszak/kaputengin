#pragma once

#include <glm/glm.hpp>
#include <string>
#include <string_view>
#include <unordered_map>

namespace kaput {

class Shader {
public:
    Shader() = default;
    Shader(std::string_view vertexSource, std::string_view fragmentSource);
    ~Shader();

    Shader(Shader&& other) noexcept;
    Shader& operator=(Shader&& other) noexcept;
    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

    void bind() const;
    [[nodiscard]] bool valid() const { return m_program != 0; }

    void set(std::string_view name, int value);
    void set(std::string_view name, float value);
    void set(std::string_view name, const glm::vec3& value);
    void set(std::string_view name, const glm::mat4& value);

private:
    int location(std::string_view name);
    void release();

    unsigned m_program = 0;
    std::unordered_map<std::string, int> m_locations;
};

} // namespace kaput
