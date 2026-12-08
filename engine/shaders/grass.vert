#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"

// Trawa, etap 2: jedno zdzblo = jedna instancja (wybrane przez grass_cull.comp), ksztalt i wiatr liczone tutaj.
// Zdzblo: (segmenty - 1) czworokatow + trojkat na czubku; wierzcholkow = 6 * (segmenty - 1) + 3 (15, 9 lub 3).

struct Blade {
    vec4 root;   // xyz: nasada (przestrzen renderowania), w: wysokosc (m)
    vec4 ground; // xyz: normalna gruntu, w: szerokosc u nasady (m)
    vec4 info;   // xy: pozycja w swiecie modulo okres, z: kat obrotu, w: losowa 0..1
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Blades { Blade blades[]; };

layout(push_constant) uniform Push {
    uvec2 blades; // adres bufora zdzbel
    uint base;    // pierwszy element poziomu szczegolowosci
    uint verts;   // wierzcholkow na zdzblo
    vec4 params;  // x: wiatr 0..1, y: zasieg trawy (m)
} pc;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vGround;
layout(location = 3) out vec2 vTile;
layout(location = 4) out vec2 vBlade; // x: wysokosc na zdzble 0..1, y: losowa 0..1

void main() {
    Blade b = Blades(pc.blades).blades[pc.base + uint(gl_InstanceIndex)];
    vec3 root = b.root.xyz;
    float height = b.root.w;
    float width = b.ground.w;
    vec2 tile = b.info.xy;
    float r = b.info.w;
    vec3 facing = vec3(cos(b.info.z), 0.0, sin(b.info.z));
    vec3 side = vec3(-facing.z, 0.0, facing.x);
    float lean = mix(0.1, 0.45, fract(r * 7.31 + 0.17));

    // Wiatr: powiewy (szum przesuwany z wiatrem) + drobne drganie kazdego zdzbla.
    const vec2 windDir = vec2(0.8, 0.6);
    float t = frame.time.x;
    float gust = wnoise(tile - windDir * t * 7.0, 18.0);
    float flutter = sin(t * 3.1 + r * 6.2831853 + dot(tile, vec2(0.7, 0.5))) * 0.5 + 0.5;
    vec2 windBend = windDir * pc.params.x * (gust * 0.9 + 0.15 * flutter) + facing.xz * lean;

    int segments = (int(pc.verts) - 3) / 6 + 1;
    int quadVerts = (segments - 1) * 6;
    int vi = gl_VertexIndex;
    float level;
    float sideCoord;
    if (vi < quadVerts) {
        int q = vi / 6, k = vi - q * 6;
        const ivec2 corners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1), ivec2(0, 0), ivec2(1, 1), ivec2(0, 1));
        sideCoord = float(corners[k].x);
        level = float(q + corners[k].y);
    } else {
        int k = vi - quadVerts;
        sideCoord = k == 2 ? 0.5 : float(k);
        level = k == 2 ? float(segments) : float(segments - 1);
    }
    float h = level / float(segments); // 0 = nasada, 1 = czubek

    // Krzywa: wygiecie rosnie z kwadratem wysokosci; mocno pochylone zdzblo jest nizsze.
    float bendLen = length(windBend);
    vec2 bend = windBend * h * h;
    vec3 center = root + vec3(bend.x, 0.0, bend.y) * height +
                  vec3(0.0, h * height * (1.0 - 0.35 * min(bendLen * bendLen, 1.0)), 0.0);
    float w = width * (1.0 - h * h * 0.85) * (h >= 1.0 ? 0.0 : 1.0);
    vec3 pos = center + side * (sideCoord - 0.5) * w;

    // Normalna: prostopadla do zdzbla (pochylona wg wygiecia), zaokraglona w poprzek.
    vec3 tangent = normalize(vec3(windBend.x * 2.0 * h, 1.0, windBend.y * 2.0 * h));
    vec3 n = normalize(cross(side, tangent));
    n = normalize(n + side * (sideCoord - 0.5) * 0.8);

    vPos = pos;
    vNormal = n;
    vGround = b.ground.xyz;
    vTile = tile;
    vBlade = vec2(h, r);
    gl_Position = frame.viewProj * vec4(pos, 1.0);
}
