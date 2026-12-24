// Wierzcholek obiektu w stronie puli cieni (1.12): pozycja w atlasie i obciecie do strony. Wymaga: frame.glsl.
out gl_PerVertex {
    vec4 gl_Position;
    float gl_ClipDistance[4];
};

void shadowPageVertex(uint page, vec3 renderPos) {
    vec4 view = kaputPages.views[page];
    KaputShadowLevel level = kaputPages.levels[uint(view.z)];
    vec2 atlas = vec2(dot(level.x.xyz, renderPos) + level.x.w, dot(level.y.xyz, renderPos) + level.y.w) + view.xy;
    vec2 corner = vec2(page % kaputPages.pool.y, page / kaputPages.pool.y) * float(kShadowPageSize);
    vec2 inside = atlas - corner;
    gl_ClipDistance[0] = inside.x;
    gl_ClipDistance[1] = inside.y;
    gl_ClipDistance[2] = float(kShadowPageSize) - inside.x;
    gl_ClipDistance[3] = float(kShadowPageSize) - inside.y;
    gl_Position = vec4(atlas / vec2(kaputPages.pool.zw) * 2.0 - 1.0,
                       dot(kaputPages.depthRow.xyz, renderPos) + kaputPages.depthRow.w, 1.0);
}
void shadowPageDegenerate() {
    gl_Position = vec4(0.0, 0.0, -2.0, 1.0);
    for (int i = 0; i < 4; ++i) gl_ClipDistance[i] = -1.0;
}
