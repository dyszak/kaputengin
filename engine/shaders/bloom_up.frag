#version 450
// Bloom: powiekszenie mniejszego poziomu filtrem namiotowym 3x3 i dodanie (mieszanie addytywne) do wiekszego.
layout(set = 0, binding = 0) uniform sampler2D src;

layout(push_constant) uniform Push {
    vec4 params; // xy = promien filtra (uv)
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 r = pc.params.xy;
    vec3 c = texture(src, vUv).rgb * 4.0;
    c += (texture(src, vUv + vec2(-r.x, 0)).rgb + texture(src, vUv + vec2(r.x, 0)).rgb +
          texture(src, vUv + vec2(0, -r.y)).rgb + texture(src, vUv + vec2(0, r.y)).rgb) * 2.0;
    c += texture(src, vUv + vec2(-r.x, -r.y)).rgb + texture(src, vUv + vec2(r.x, -r.y)).rgb +
         texture(src, vUv + vec2(-r.x, r.y)).rgb + texture(src, vUv + vec2(r.x, r.y)).rgb;
    outColor = vec4(c / 16.0, 1.0);
}
