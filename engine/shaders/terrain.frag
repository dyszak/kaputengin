#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in float vHeight;
layout(location = 3) in vec2 vTile;

layout(push_constant) uniform Push {
    vec4 chunkOffset;
    vec4 tile;
    vec4 layers;
} pc;

// Warstwy terenu (assets/textures/terrain/*.png) - mieszane wg wysokosci i nachylenia (splatting).
layout(set = 1, binding = 0) uniform sampler2D texGrass;
layout(set = 1, binding = 1) uniform sampler2D texRock;
layout(set = 1, binding = 2) uniform sampler2D texSand;
layout(set = 1, binding = 3) uniform sampler2D texSnow;

layout(location = 0) out vec4 outColor;

// Skala na stokach: rzut z trzech osi (bez rozciagania na stromych scianach).
vec3 rockLayer(vec3 p, vec3 n, vec3 fallback) {
    if (pc.layers.y < 0.5) return fallback;
    vec3 w = pow(abs(n), vec3(4.0));
    w /= (w.x + w.y + w.z);
    vec3 x = texture(texRock, p.zy / 9.0).rgb;
    vec3 y = texture(texRock, p.xz / 9.0).rgb;
    vec3 z = texture(texRock, p.xy / 9.0).rgb;
    return x * w.x + y * w.y + z * w.z;
}

void main() {
    vec3 n = normalize(vNormal);
    float slope = 1.0 - n.y;

    const vec3 water = vec3(0.10, 0.28, 0.45);
    const vec3 sand  = vec3(0.76, 0.70, 0.50);
    const vec3 grass = vec3(0.25, 0.45, 0.18);
    const vec3 rock  = vec3(0.42, 0.40, 0.38);
    const vec3 snow  = vec3(0.92, 0.94, 0.97);

    vec3 cSand = pc.layers.z > 0.5 ? texture(texSand, vTile / 6.0).rgb : sand;
    vec3 cGrass = pc.layers.x > 0.5 ? mix(texture(texGrass, vTile / 6.0).rgb, texture(texGrass, vTile / 41.0).rgb, 0.4)
                                    : grass;
    vec3 cRock = rockLayer(vec3(vTile.x, vHeight, vTile.y), n, rock);
    vec3 cSnow = pc.layers.w > 0.5 ? texture(texSnow, vTile / 8.0).rgb : snow;

    vec3 c;
    float roughness = 0.9;
    if (vHeight < 0.0 && pc.tile.z < 0.5) { // bez wody: dno zaznaczone kolorem wody (jak dawniej)
        c = mix(water, water * 0.5, clamp(-vHeight / 80.0, 0.0, 1.0));
    } else {
        c = mix(cSand, cGrass, smoothstep(2.0, 10.0, vHeight));
        c = mix(c, cRock, smoothstep(0.25, 0.45, slope));
        c = mix(c, cSnow, smoothstep(170.0, 230.0, vHeight) * (1.0 - smoothstep(0.35, 0.6, slope)));
        if (vHeight < 0.0) c *= mix(0.85, 0.45, clamp(-vHeight / 30.0, 0.0, 1.0)); // dno pod woda
        roughness = mix(0.95, 0.55, smoothstep(170.0, 230.0, vHeight)); // snieg lekko blyszczy
    }

    outColor = kaputOutput(applyFog(shade(c, n, vPos, roughness, 0.0), vPos), 1.0);
}
