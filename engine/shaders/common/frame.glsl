// Wspolne dane klatki i oswietlenie. Dolaczaj przez:
//   #extension GL_GOOGLE_include_directive : require
//   #include "common/frame.glsl"
// Odpowiada strukturze kaput::FrameUniforms (render/Renderer.h).
// To stabilne API takze dla przyszlych wlasnych shaderow uzytkownika (docs/SHADERS.md):
// pola tylko dopisujemy na koncu, nie zmieniamy istniejacych.

layout(set = 0, binding = 0) uniform FrameData {
    mat4 viewProj;  // przestrzen renderowania (wzgledem floating origin), reverse-Z
    vec4 cameraPos; // xyz
    vec4 sunDir;    // xyz = kierunek do slonca, w = swiatlo otoczenia
    vec4 skyFog;    // rgb = kolor nieba, a = gestosc mgly
    vec4 time;      // x = sekundy od startu, y = czas klatki (dt)
    vec4 origin;    // xyz = floating origin: pozycja w swiecie = pozycja renderowania + origin
} frame;

vec3 applyLighting(vec3 albedo, vec3 normal) {
    float ambient = frame.sunDir.w;
    float diffuse = max(dot(normalize(normal), normalize(frame.sunDir.xyz)), 0.0);
    return albedo * (ambient + (1.0 - ambient) * diffuse);
}

vec3 applyFog(vec3 color, vec3 renderPos) {
    float d = length(renderPos - frame.cameraPos.xyz);
    float fog = 1.0 - exp(-pow(d * frame.skyFog.a, 2.0));
    return mix(color, frame.skyFog.rgb, clamp(fog, 0.0, 1.0));
}
