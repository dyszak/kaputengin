#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
#include "common/frame.glsl"
#include "common/cluster.glsl"
#include "common/cluster_draw.glsl"

// Bufor widocznosci klastrow (1.7c): bez zalacznikow - piksel = atomicMax(glebia << 32 | id trojkata) w buforze
// (ta sama sciezka przyjmie raster programowy, 1.7d). Bez alpha testu (liscie z trojkatow, 1.9c).

layout(buffer_reference, std430, buffer_reference_align = 8) buffer ClusterVisWrite { uint64_t px[]; };

layout(location = 5) flat in uint vVisId;

void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    uint index = p.y * uint(pc.params.w) + p.x;
    if (clusterDebugMode(pc.params.z, kClusterDebugOverdraw)) {
        uint pixels = uint(pc.params.w) * uint(frame.viewport.y);
        atomicAdd(ClusterOverdraw(clusterAddressOffset(pc.vis, pixels * 8u)).count[index], 1u);
    }
    uint64_t value = (uint64_t(floatBitsToUint(gl_FragCoord.z)) << 32) | uint64_t(vVisId);
    ClusterVisWrite vis = ClusterVisWrite(pc.vis);
    if (vis.px[index] >= value) return; // tanszy odczyt przed atomikiem (las: duzo nakladania)
    atomicMax(vis.px[index], value);
}
