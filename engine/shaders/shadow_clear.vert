#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/frame.glsl"

// Czyszczenie stron puli cieni przed rysowaniem: prostokat strony z glebia 0 (reverse-Z: nic nie zaslania), test ALWAYS.
void main() {
    uint page = kaputPages.drawList[gl_InstanceIndex];
    const vec2 corners[6] = vec2[6](vec2(0.0), vec2(1.0, 0.0), vec2(1.0), vec2(0.0), vec2(1.0), vec2(0.0, 1.0));
    vec2 tile = vec2(page % kaputPages.pool.y, page / kaputPages.pool.y) + corners[gl_VertexIndex];
    gl_Position = vec4(tile * float(kShadowPageSize) / vec2(kaputPages.pool.zw) * 2.0 - 1.0, 0.0, 1.0);
}
