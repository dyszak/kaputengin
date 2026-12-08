#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/grass.glsl"

// Cienie trawy: zdzbla (te same, co w kadrze) do bliskich kaskad mapy cieni (GraphicsSettings::grassShadows).

void main() {
    Blade b = grassBlade();
    vec3 n, fn;
    float h, side;
    vec3 pos = grassVertex(b, frame.time.x, n, fn, h, side);
    // Dalej cien maleje razem ze zdzblem (grassShadowReach) - bez ostrej granicy cieni na gruncie.
    float reach = grassShadowReach(length(b.root.xyz - frame.cameraPos.xyz), pc.params.y);
    pos = b.root.xyz + (pos - b.root.xyz) * reach;
    gl_Position = frame.shadowMatrices[int(pc.params.z)] * vec4(pos, 1.0);
}
