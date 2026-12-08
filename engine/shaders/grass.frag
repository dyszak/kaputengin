#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"
#include "common/terrain.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec3 vGround;
layout(location = 3) in vec2 vTile;
layout(location = 4) in vec2 vBlade;

// Warstwy terenu jak w terrain.frag (kolor trawy = kolor ziemi pod zdzblem).
layout(set = 1, binding = 0) uniform sampler2D texGrass;

layout(push_constant) uniform Push {
    uvec2 blades;
    uint base;
    uint verts;
    vec4 params; // x: wiatr, y: zasieg trawy (m)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    // Kolor ziemi pod zdzblem (ta sama tekstura i laty, co teren), u nasady ciemniej (przyslanianie
    // w gestwinie), ku czubkowi jasniej i bardziej zolto.
    vec3 base = terrainGrassColor(texGrass, textureSize(texGrass, 0).x > 1 /* brak pliku = biala 1x1 */, vTile);
    float h = vBlade.x;
    float r = vBlade.y;
    vec3 c = base * mix(0.8, 1.15, r);
    // Czesc zdzbel suchsza (zolta) i ciemniejsza (niebiesko-zielona) - laka nie jest jednolita.
    c *= mix(vec3(1.0), vec3(1.3, 1.15, 0.55), smoothstep(0.82, 1.0, fract(r * 13.7)) * 0.7);
    c *= mix(vec3(1.0), vec3(0.8, 0.95, 0.9), smoothstep(0.75, 1.0, fract(r * 7.9)) * 0.6);
    c = mix(c * 0.62, c * vec3(1.22, 1.18, 0.95), smoothstep(0.0, 1.0, h));

    // Normalna: zdzblo dwustronne; mieszana z normalna gruntu (miekkie, "lakowe" swiatlo).
    vec3 n = normalize(gl_FrontFacing ? vNormal : -vNormal);
    vec3 v = normalize(frame.cameraPos.xyz - vPos);
    if (dot(n, v) < 0.0) n = -n;
    n = normalize(mix(n, vGround, 0.45));

    vec3 lit = toLinear(shade(c, n, vPos, 0.75, 0.0));

    // Swiatlo przechodzace przez zdzblo (pod slonce swieci na zolto-zielono).
    vec3 l = normalize(frame.sunDir.xyz);
    float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
    float back = pow(clamp(dot(-v, l), 0.0, 1.0), 3.0);
    float sun = (1.0 - ambient) * max(l.y, 0.0) * shadowFactor(vPos, vGround);
    lit += toLinear(c * vec3(1.0, 1.1, 0.6)) * toLinear(sunColor()) * sun * (back * 0.9 + 0.15) * h;

    // Daleko trawa przechodzi w kolor terenu pod nia - bez widocznej granicy zasiegu.
    float dist = length(vPos - frame.cameraPos.xyz);
    float fade = smoothstep(pc.params.y * 0.45, pc.params.y * 0.95, dist);
    if (fade > 0.0) lit = mix(lit, toLinear(shade(base, vGround, vPos, 0.9, 0.0)), fade);

    outColor = kaputOutput(applyFog(toGamma(lit), vPos), 1.0);
}
