#pragma once

// Minimalny, wlasny loader OpenGL 3.3 core (bez zewnetrznych generatorow typu glad).
// Funkcje sa w przestrzeni nazw kaput::gl, np. gl::Clear(...) zamiast glClear(...).
// Nowa funkcja = jedna linijka w KAPUT_GL_FUNCTIONS.

#include <cstddef>

#if defined(_WIN32)
#define KAPUT_GLAPI __stdcall
#else
#define KAPUT_GLAPI
#endif

namespace kaput::gl {

using GLenum = unsigned int;
using GLbitfield = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLfloat = float;
using GLboolean = unsigned char;
using GLchar = char;
using GLubyte = unsigned char;
using GLsizeiptr = std::ptrdiff_t;

// clang-format off
inline constexpr GLenum DEPTH_BUFFER_BIT     = 0x00000100;
inline constexpr GLenum COLOR_BUFFER_BIT     = 0x00004000;
inline constexpr GLenum TRIANGLES            = 0x0004;
inline constexpr GLenum LESS                 = 0x0201;
inline constexpr GLenum LEQUAL               = 0x0203;
inline constexpr GLenum BACK                 = 0x0405;
inline constexpr GLenum FRONT_AND_BACK       = 0x0408;
inline constexpr GLenum CULL_FACE            = 0x0B44;
inline constexpr GLenum DEPTH_TEST           = 0x0B71;
inline constexpr GLenum UNSIGNED_INT         = 0x1405;
inline constexpr GLenum FLOAT                = 0x1406;
inline constexpr GLenum RENDERER             = 0x1F01;
inline constexpr GLenum VERSION              = 0x1F02;
inline constexpr GLenum LINE                 = 0x1B01;
inline constexpr GLenum FILL                 = 0x1B02;
inline constexpr GLenum MULTISAMPLE          = 0x809D;
inline constexpr GLenum ARRAY_BUFFER         = 0x8892;
inline constexpr GLenum ELEMENT_ARRAY_BUFFER = 0x8893;
inline constexpr GLenum STATIC_DRAW          = 0x88E4;
inline constexpr GLenum FRAGMENT_SHADER      = 0x8B30;
inline constexpr GLenum VERTEX_SHADER        = 0x8B31;
inline constexpr GLenum COMPILE_STATUS       = 0x8B81;
inline constexpr GLenum LINK_STATUS          = 0x8B82;
inline constexpr GLenum INFO_LOG_LENGTH      = 0x8B84;
inline constexpr GLboolean FALSE_            = 0;
inline constexpr GLboolean TRUE_             = 1;

#define KAPUT_GL_FUNCTIONS(X) \
    X(void, Clear, (GLbitfield mask)) \
    X(void, ClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a)) \
    X(void, Viewport, (GLint x, GLint y, GLsizei width, GLsizei height)) \
    X(void, Enable, (GLenum cap)) \
    X(void, Disable, (GLenum cap)) \
    X(void, CullFace, (GLenum mode)) \
    X(void, DepthFunc, (GLenum func)) \
    X(void, PolygonMode, (GLenum face, GLenum mode)) \
    X(const GLubyte*, GetString, (GLenum name)) \
    X(GLenum, GetError, ()) \
    X(void, DrawElements, (GLenum mode, GLsizei count, GLenum type, const void* indices)) \
    X(void, GenVertexArrays, (GLsizei n, GLuint* arrays)) \
    X(void, BindVertexArray, (GLuint array)) \
    X(void, DeleteVertexArrays, (GLsizei n, const GLuint* arrays)) \
    X(void, GenBuffers, (GLsizei n, GLuint* buffers)) \
    X(void, BindBuffer, (GLenum target, GLuint buffer)) \
    X(void, BufferData, (GLenum target, GLsizeiptr size, const void* data, GLenum usage)) \
    X(void, DeleteBuffers, (GLsizei n, const GLuint* buffers)) \
    X(void, VertexAttribPointer, (GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void* pointer)) \
    X(void, EnableVertexAttribArray, (GLuint index)) \
    X(GLuint, CreateShader, (GLenum type)) \
    X(void, ShaderSource, (GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length)) \
    X(void, CompileShader, (GLuint shader)) \
    X(void, GetShaderiv, (GLuint shader, GLenum pname, GLint* params)) \
    X(void, GetShaderInfoLog, (GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog)) \
    X(void, DeleteShader, (GLuint shader)) \
    X(GLuint, CreateProgram, ()) \
    X(void, AttachShader, (GLuint program, GLuint shader)) \
    X(void, LinkProgram, (GLuint program)) \
    X(void, GetProgramiv, (GLuint program, GLenum pname, GLint* params)) \
    X(void, GetProgramInfoLog, (GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog)) \
    X(void, DeleteProgram, (GLuint program)) \
    X(void, UseProgram, (GLuint program)) \
    X(GLint, GetUniformLocation, (GLuint program, const GLchar* name)) \
    X(void, Uniform1i, (GLint location, GLint v0)) \
    X(void, Uniform1f, (GLint location, GLfloat v0)) \
    X(void, Uniform3f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2)) \
    X(void, UniformMatrix4fv, (GLint location, GLsizei count, GLboolean transpose, const GLfloat* value))
// clang-format on

#define KAPUT_GL_DECLARE(ret, name, params) \
    using PFN_##name = ret(KAPUT_GLAPI*) params; \
    extern PFN_##name name;
KAPUT_GL_FUNCTIONS(KAPUT_GL_DECLARE)
#undef KAPUT_GL_DECLARE

using Proc = void (*)();
using LoadProc = Proc (*)(const char* name);

// Laduje wszystkie funkcje. Wymaga aktywnego kontekstu. Zwraca false, jesli czegos brakuje.
bool load(LoadProc getProcAddress);

} // namespace kaput::gl
