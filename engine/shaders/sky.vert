#version 450

// Trojkat na caly ekran na glebokosci 0 (reverse-Z: nieskonczenie daleko) - rysuje sie tylko tam,
// gdzie nic nie ma (test GREATER_OR_EQUAL z buforem wyczyszczonym do 0).
layout(location = 0) out vec2 vNdc;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
    vNdc = p;
    gl_Position = vec4(p, 0.0, 1.0);
}
