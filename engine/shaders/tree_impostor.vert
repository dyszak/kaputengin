#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_VERTEX
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"

// Impostor: plaski czworokat obracany wokol pionu ku kamerze; obraz z atlasu z dwoch najblizszych z 8
// kierunkow przechwycenia (wg kata patrzenia w przestrzeni drzewa), mieszanych plynnie.

layout(location = 0) in vec3 inPosition; // naroznik: x -1..1, y 0..1

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec2 vUv;
layout(location = 2) flat out vec4 vViews; // x, y: kierunki (0..7), z: mieszanie, w: rodzaj
layout(location = 3) flat out vec4 vInfo;  // x: obrot, y: gatunek, z: odcien, w: przejscie LOD
layout(location = 4) out vec3 vShadePos;   // punkt cieniowania: przed korona od strony slonca (nie we wlasnym cieniu)

void main() {
    TreeDraw d = treeDraw();
    TreeKind k = treeKind(uint(d.info.y));
    float scale = d.pos.w;
    vec3 toCamera = frame.cameraPos.xyz - d.pos.xyz;
    vec3 flat3 = normalize(vec3(toCamera.x, 0.0, toCamera.z) + vec3(1e-4, 0.0, 0.0));
    vec3 right = normalize(cross(-flat3, vec3(0.0, 1.0, 0.0)));
    vec3 local = treeRotate(flat3, -d.info.x); // kierunek do kamery w przestrzeni drzewa
    float azimuth = atan(local.x, local.z);
    float view = mod(azimuth / (6.2831853 / 8.0), 8.0);
    float i0 = floor(view);

    vec2 corner = inPosition.xy;
    float y = mix(k.size.y, k.size.z, corner.y) * scale;
    vec3 pos = d.pos.xyz + right * (corner.x * k.size.x * scale) + vec3(0.0, y, 0.0);
    // Wiatr: korona lekko sie kolysze (jak pien siatki).
    vec4 wind = vec4(corner.y * corner.y, 0.0, 0.0, 0.0);
    pos += treeWind(wind, d.pos.xyz, pos - d.pos.xyz, k.size.z * scale, pc.params.x, pc.tile.xy + d.pos.xz, frame.time.x);

    vPos = pos;
    // Plaszczyzna impostora przecina korone - cien siatki drzewa padalby na nia; cieniujemy z brzegu korony.
    vShadePos = pos + normalize(frame.sunDir.xyz) * (k.size.x * scale);
    vUv = vec2(corner.x * 0.5 + 0.5, 1.0 - corner.y);
    vViews = vec4(i0, mod(i0 + 1.0, 8.0), view - i0, d.info.y);
    vInfo = vec4(d.info.x, k.info.x, d.info.z, d.info.w);
    gl_Position = frame.viewProj * vec4(pos, 1.0);
}
