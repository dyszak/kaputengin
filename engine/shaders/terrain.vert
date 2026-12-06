#version 450

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;

// 128 bajtow - gwarantowane minimum push constants w Vulkanie.
layout(push_constant) uniform Push {
    mat4 viewProj;    // przestrzen renderowania (wzgledem floating origin), reverse-Z
    vec4 chunkOffset; // xyz: naroznik chunka wzgledem floating origin
    vec4 cameraPos;   // xyz
    vec4 sunDir;      // xyz
    vec4 skyFog;      // rgb: kolor nieba, a: gestosc mgly
} pc;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out float vHeight;

void main() {
    vec3 p = aPosition + pc.chunkOffset.xyz;
    vPos = p;
    vNormal = aNormal;
    vHeight = aPosition.y;
    gl_Position = pc.viewProj * vec4(p, 1.0);
}
