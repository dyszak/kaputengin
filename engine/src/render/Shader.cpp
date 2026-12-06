#include "kaput/render/Shader.h"

#include "kaput/core/Log.h"
#include "kaput/render/GL.h"

#include <glm/gtc/type_ptr.hpp>
#include <stdexcept>
#include <utility>

namespace kaput {
namespace {

gl::GLuint compile(gl::GLenum type, std::string_view source) {
    const gl::GLuint shader = gl::CreateShader(type);
    const gl::GLchar* src = source.data();
    const auto len = static_cast<gl::GLint>(source.size());
    gl::ShaderSource(shader, 1, &src, &len);
    gl::CompileShader(shader);

    gl::GLint ok = 0;
    gl::GetShaderiv(shader, gl::COMPILE_STATUS, &ok);
    if (!ok) {
        gl::GLint logLen = 0;
        gl::GetShaderiv(shader, gl::INFO_LOG_LENGTH, &logLen);
        std::string info(static_cast<std::size_t>(logLen > 1 ? logLen : 1), '\0');
        gl::GetShaderInfoLog(shader, logLen, nullptr, info.data());
        gl::DeleteShader(shader);
        log::error("Shader compile error ({}):\n{}", type == gl::VERTEX_SHADER ? "vertex" : "fragment", info);
        throw std::runtime_error("Shader compilation failed");
    }
    return shader;
}

} // namespace

Shader::Shader(std::string_view vertexSource, std::string_view fragmentSource) {
    const gl::GLuint vs = compile(gl::VERTEX_SHADER, vertexSource);
    gl::GLuint fs = 0;
    try {
        fs = compile(gl::FRAGMENT_SHADER, fragmentSource);
    } catch (...) {
        gl::DeleteShader(vs);
        throw;
    }

    m_program = gl::CreateProgram();
    gl::AttachShader(m_program, vs);
    gl::AttachShader(m_program, fs);
    gl::LinkProgram(m_program);
    gl::DeleteShader(vs);
    gl::DeleteShader(fs);

    gl::GLint ok = 0;
    gl::GetProgramiv(m_program, gl::LINK_STATUS, &ok);
    if (!ok) {
        gl::GLint logLen = 0;
        gl::GetProgramiv(m_program, gl::INFO_LOG_LENGTH, &logLen);
        std::string info(static_cast<std::size_t>(logLen > 1 ? logLen : 1), '\0');
        gl::GetProgramInfoLog(m_program, logLen, nullptr, info.data());
        release();
        log::error("Shader link error:\n{}", info);
        throw std::runtime_error("Shader linking failed");
    }
}

Shader::~Shader() { release(); }

Shader::Shader(Shader&& other) noexcept
    : m_program(std::exchange(other.m_program, 0u)), m_locations(std::move(other.m_locations)) {}

Shader& Shader::operator=(Shader&& other) noexcept {
    if (this != &other) {
        release();
        m_program = std::exchange(other.m_program, 0u);
        m_locations = std::move(other.m_locations);
    }
    return *this;
}

void Shader::release() {
    if (m_program) gl::DeleteProgram(m_program);
    m_program = 0;
    m_locations.clear();
}

void Shader::bind() const { gl::UseProgram(m_program); }

int Shader::location(std::string_view name) {
    auto it = m_locations.find(std::string(name));
    if (it != m_locations.end()) return it->second;
    const std::string key(name);
    const int loc = gl::GetUniformLocation(m_program, key.c_str());
    m_locations.emplace(key, loc);
    return loc;
}

void Shader::set(std::string_view name, int value) { gl::Uniform1i(location(name), value); }
void Shader::set(std::string_view name, float value) { gl::Uniform1f(location(name), value); }
void Shader::set(std::string_view name, const glm::vec3& v) { gl::Uniform3f(location(name), v.x, v.y, v.z); }
void Shader::set(std::string_view name, const glm::mat4& m) {
    gl::UniformMatrix4fv(location(name), 1, gl::FALSE_, glm::value_ptr(m));
}

} // namespace kaput
