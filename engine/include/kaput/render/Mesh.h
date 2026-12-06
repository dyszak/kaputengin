#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaput {

struct VertexAttribute {
    std::uint32_t location;
    int components; // liczba floatow
    std::uint32_t offset;
};

// Siatka na GPU (VAO + VBO + EBO). Tylko przenoszenie, bez kopiowania.
class Mesh {
public:
    Mesh() = default;
    ~Mesh();

    Mesh(Mesh&& other) noexcept;
    Mesh& operator=(Mesh&& other) noexcept;
    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;

    void upload(const void* vertexData, std::size_t vertexBytes, std::uint32_t stride,
                std::span<const VertexAttribute> attributes, std::span<const std::uint32_t> indices);
    void draw() const;

    [[nodiscard]] std::uint32_t indexCount() const { return m_indexCount; }

private:
    void release();

    std::uint32_t m_vao = 0;
    std::uint32_t m_vbo = 0;
    std::uint32_t m_ebo = 0;
    std::uint32_t m_indexCount = 0;
};

} // namespace kaput
