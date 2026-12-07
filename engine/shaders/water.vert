#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// Siatka wody (x, z w -1..1) wokol kamery na poziomie morza.
layout(location = 0) in vec2 aGrid;

layout(push_constant) uniform Push {
    vec4 center; // xyz: srodek siatki wzgledem floating origin (y = poziom wody), w = polowa rozmiaru (m)
    vec4 tile;   // xy: srodek w swiecie modulo okres fal (dokladny)
    vec4 color;  // rgb = kolor wody (gleboka), a = przezroczystosc
} pc;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec2 vTile;

float waveHeight(vec2 p, float t) {
    return 0.10 * sin(dot(p, vec2(0.21, 0.12)) + t * 1.3) + 0.06 * sin(dot(p, vec2(-0.17, 0.29)) + t * 1.7) +
           0.04 * sin(dot(p, vec2(0.41, -0.33)) + t * 2.3);
}

void main() {
    // Gestsza siatka blisko kamery: kwadratowe rozlozenie wierzcholkow.
    vec2 g = sign(aGrid) * aGrid * aGrid;
    vec2 local = g * pc.center.w;
    vTile = local + pc.tile.xy;
    vec3 p = pc.center.xyz + vec3(local.x, 0.0, local.y);
    float fade = 1.0 - smoothstep(60.0, 200.0, length(local));
    p.y += waveHeight(vTile, frame.time.x) * fade;
    vPos = p;
    gl_Position = frame.viewProj * vec4(p, 1.0);
}
