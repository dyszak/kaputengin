#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define KAPUT_GRASS_PAGES
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/shadow_page_clip.glsl"
#include "common/grass.glsl"

// Zdzblo w stronie cieni (1.12): ksztalt jak grass_shadow.vert, para (zdzblo, strona) z grass_page.comp.
void main() {
    uvec2 item = GrassPageList(pc.pages).items[uint(pc.lod.w) * kGrassPagePairs + uint(gl_InstanceIndex)];
    Blade b = Blades(pc.blades).blades[item.x];
    vec3 n, fn;
    float h, side;
    vec3 pos = grassVertex(b, frame.time.x, n, fn, h, side);
    float reach = grassShadowReach(length(b.root.xyz - frame.cameraPos.xyz), pc.params.y);
    shadowPageVertex(item.y, b.root.xyz + (pos - b.root.xyz) * reach);
}
