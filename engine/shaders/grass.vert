#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/grass.glsl"

// Trawa, etap 2: jedno zdzblo = jedna instancja (wybrane przez grass_cull.comp), ksztalt i wiatr - grass.glsl.

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vGround;
layout(location = 3) out vec2 vTile;
layout(location = 4) out vec2 vBlade; // x: wysokosc na zdzble 0..1, y: losowa 0..1

void main() {
    Blade b = grassBlade();
    float h;
    vec3 pos = grassVertex(b, frame.time.x, vNormal, h);
    vPos = pos;
    vGround = b.ground.xyz;
    vTile = b.info.xy;
    vBlade = vec2(h, b.info.w);
    gl_Position = frame.viewProj * vec4(pos, 1.0);
}
