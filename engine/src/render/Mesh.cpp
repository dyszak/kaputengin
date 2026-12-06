#include "kaput/render/Mesh.h"

#include "kaput/render/GL.h"

#include <utility>

namespace kaput {

Mesh::~Mesh() { release(); }

Mesh::Mesh(Mesh&& other) noexcept
    : m_vao(std::exchange(other.m_vao, 0u)), m_vbo(std::exchange(other.m_vbo, 0u)),
      m_ebo(std::exchange(other.m_ebo, 0u)), m_indexCount(std::exchange(other.m_indexCount, 0u)) {}

Mesh& Mesh::operator=(Mesh&& other) noexcept {
    if (this != &other) {
        release();
        m_vao = std::exchange(other.m_vao, 0u);
        m_vbo = std::exchange(other.m_vbo, 0u);
        m_ebo = std::exchange(other.m_ebo, 0u);
        m_indexCount = std::exchange(other.m_indexCount, 0u);
    }
    return *this;
}

void Mesh::release() {
    if (m_ebo) gl::DeleteBuffers(1, &m_ebo);
    if (m_vbo) gl::DeleteBuffers(1, &m_vbo);
    if (m_vao) gl::DeleteVertexArrays(1, &m_vao);
    m_vao = m_vbo = m_ebo = m_indexCount = 0;
}

void Mesh::upload(const void* vertexData, std::size_t vertexBytes, std::uint32_t stride,
                  std::span<const VertexAttribute> attributes, std::span<const std::uint32_t> indices) {
    release();

    gl::GenVertexArrays(1, &m_vao);
    gl::GenBuffers(1, &m_vbo);
    gl::GenBuffers(1, &m_ebo);

    gl::BindVertexArray(m_vao);
    gl::BindBuffer(gl::ARRAY_BUFFER, m_vbo);
    gl::BufferData(gl::ARRAY_BUFFER, static_cast<gl::GLsizeiptr>(vertexBytes), vertexData, gl::STATIC_DRAW);
    gl::BindBuffer(gl::ELEMENT_ARRAY_BUFFER, m_ebo);
    gl::BufferData(gl::ELEMENT_ARRAY_BUFFER, static_cast<gl::GLsizeiptr>(indices.size_bytes()), indices.data(),
                   gl::STATIC_DRAW);

    for (const auto& a : attributes) {
        gl::EnableVertexAttribArray(a.location);
        gl::VertexAttribPointer(a.location, a.components, gl::FLOAT, gl::FALSE_, static_cast<gl::GLsizei>(stride),
                                reinterpret_cast<const void*>(static_cast<std::uintptr_t>(a.offset)));
    }
    gl::BindVertexArray(0);

    m_indexCount = static_cast<std::uint32_t>(indices.size());
}

void Mesh::draw() const {
    if (!m_vao || m_indexCount == 0) return;
    gl::BindVertexArray(m_vao);
    gl::DrawElements(gl::TRIANGLES, static_cast<gl::GLsizei>(m_indexCount), gl::UNSIGNED_INT, nullptr);
}

} // namespace kaput
