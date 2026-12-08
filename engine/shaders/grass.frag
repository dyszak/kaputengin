#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"
#include "common/terrain.glsl"

// Cieniowanie zdzbla (wg Ghost of Tsushima): kolor zmienia sie wzdluz zdzbla (ciemna nasada, jasny czubek)
// i lekko miedzy kepami (plamy na lace, nie szum pojedynczych zdzbel), polysk z zylka wzdluz srodka,
// przyslanianie u nasady, przeswitywanie pod slonce. W oddali normalne ida ku normalnej gruntu, a polysk maleje
// (inaczej polyskliwe, falujace zdzbla migocza).

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec3 vGround;
layout(location = 3) in vec2 vTile;
layout(location = 4) in vec4 vBlade; // x: polozenie na zdzble 0..1, y: losowa, z: kepa 0..1, w: strona 0..1

// Warstwy terenu jak w terrain.frag (kolor trawy = kolor ziemi pod zdzblem).
layout(set = 1, binding = 0) uniform sampler2D texGrass;

layout(push_constant) uniform Push {
    uvec2 blades;
    uint base;
    uint verts;
    vec4 params; // x: wiatr, y: zasieg trawy (m)
    vec4 lod;    // z: cienie trawy wlaczone (common/grass.glsl)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 base = terrainGrassColor(texGrass, textureSize(texGrass, 0).x > 1 /* brak pliku = biala 1x1 */, vTile);
    float h = vBlade.x;
    float r = vBlade.y;
    float tone = vBlade.z;
    float side = vBlade.w;

    // Kolor: odcien kepy (subtelny - "malowana" laka), wzdluz zdzbla od ciemnej nasady do jasnego, cieplejszego czubka.
    vec3 c = base * mix(0.92, 1.08, r);
    c *= meadowTint(tone);
    c = mix(c * 0.62, c * vec3(1.35, 1.3, 0.85), smoothstep(0.0, 1.0, h));
    // Zylka wzdluz srodka (jasniejsza, bardziej polyskliwa) i ciemniejsze brzegi.
    float across = abs(side - 0.5) * 2.0;
    float vein = 1.0 - smoothstep(0.0, 0.25, across);
    c *= mix(0.92, 1.06, vein);
    // Przyslanianie: nasada w gestwinie dostaje mniej swiatla.
    float ao = mix(0.4, 1.0, smoothstep(0.0, 0.75, h));

    float dist = length(vPos - frame.cameraPos.xyz);
    float far = smoothstep(8.0, 45.0, dist);
    vec3 n = normalize(gl_FrontFacing ? vNormal : -vNormal);
    vec3 v = normalize(frame.cameraPos.xyz - vPos);
    if (dot(n, v) < 0.0) n = -n;
    n = normalize(mix(n, vGround, mix(0.4, 0.75, far)));
    float roughness = mix(mix(0.42, 0.3, vein), 0.85, far);

    // Cien rzucany przez inne zdzbla: blisko z mapy cieni (cienie trawy), dalej - i bez cieni trawy - przyblizony
    // wysokoscia na zdzble (nasada w cieniu gestwiny, czubek w sloncu), wiec granica cieni trawy nie tworzy pierscienia.
    float selfShadow = mix(0.3, 1.0, smoothstep(0.05, 0.85, h));
    // Jak grassShadowReach (common/grass.glsl).
    float realShadows = pc.lod.z > 0.5 ? 1.0 - smoothstep(0.4, 0.75, dist / max(min(frame.cascadeSplits.y, pc.params.y), 1.0)) : 0.0;
    float sunVisibility = shadowFactor(vPos, vGround) * mix(selfShadow, 1.0, realShadows);

    vec3 lit = toLinear(shadeShadowed(c, n, vPos, roughness, 0.0, sunVisibility)) * ao;

    // Swiatlo przechodzace przez zdzblo: slabe u grubej nasady, mocne przy cienkim czubku; najsilniej pod slonce.
    vec3 l = normalize(frame.sunDir.xyz);
    float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
    float back = pow(clamp(dot(-v, l), 0.0, 1.0), 3.0);
    float sun = (1.0 - ambient) * max(l.y, 0.0) * sunVisibility;
    float translucency = mix(0.15, 1.0, h * h);
    lit += toLinear(c * vec3(1.05, 1.15, 0.55)) * toLinear(sunColor()) * sun * (back * 1.2 + 0.25) * translucency;

    // Daleko trawa przechodzi w teren pod nia (ten sam wyglad laki, terrain.frag) - bez widocznej granicy zasiegu.
    float fade = smoothstep(pc.params.y * 0.45, pc.params.y * 0.95, dist);
    if (fade > 0.0) {
        float grazing = 1.0 - abs(dot(v, vGround));
        vec3 meadow = meadowLook(vTile, frame.time.x, pc.params.x, grazing) * terrainGrassShade(1.0, dist, pc.params.y);
        lit = mix(lit, toLinear(shade(base, vGround, vPos, 0.9, 0.0)) * meadow, fade);
    }

    outColor = kaputOutput(applyFog(toGamma(lit), vPos), 1.0);
}
