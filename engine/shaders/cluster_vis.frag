#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
#define TREE_NO_PUSH
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"
#include "common/cluster.glsl"
#include "common/cluster_draw.glsl"
#include "common/cluster_shade.glsl"

// Bufor widocznosci klastrow (1.7c): bez zalacznikow - piksel = atomicMax(glebia << 32 | id trojkata) w buforze
// (ta sama sciezka przyjmie raster programowy, 1.7d). Karty lisci: alpha test jak w cieniach.

layout(buffer_reference, std430, buffer_reference_align = 8) buffer ClusterVisWrite { uint64_t px[]; };

layout(location = 2) in vec2 vUv;
layout(location = 3) in vec4 vExtra;
layout(location = 4) flat in vec4 vInfo;
layout(location = 5) flat in uint vVisId;

void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    uint index = p.y * uint(pc.params.w) + p.x;
    if (clusterDebugMode(pc.params.z, kClusterDebugOverdraw)) {
        uint pixels = uint(pc.params.w) * uint(frame.viewport.y);
        atomicAdd(ClusterOverdraw(clusterAddressOffset(pc.vis, pixels * 8u)).count[index], 1u);
    }
    float surface = clusterSurface(vExtra);
    if (treeAlphaTested(surface) && !treeLeafCovered(vUv, surface, vInfo.z)) return;
    uint64_t value = (uint64_t(floatBitsToUint(gl_FragCoord.z)) << 32) | uint64_t(vVisId);
    ClusterVisWrite vis = ClusterVisWrite(pc.vis);
    if (vis.px[index] >= value) return; // tanszy odczyt przed atomikiem (las: duzo nakladania)
    atomicMax(vis.px[index], value);
}
