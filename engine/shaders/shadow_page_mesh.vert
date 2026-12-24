#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/shadow_page_clip.glsl"

// Part klasyczny w stronach cieni (1.12): tylko pozycja (jak shadow_mesh.vert), instancja = strona z listy obiektu.
layout(location = 0) in vec3 aPosition;
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer PageList { uint pages[]; };
layout(push_constant) uniform Push {
    mat4 model;
    uvec2 list; // poczatek odcinka obiektu
} pc;

void main() {
    shadowPageVertex(PageList(pc.list).pages[gl_InstanceIndex], (pc.model * vec4(aPosition, 1.0)).xyz);
}
