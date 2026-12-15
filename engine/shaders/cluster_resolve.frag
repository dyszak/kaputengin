#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"
#include "common/cluster.glsl"
#include "common/cluster_resolve.glsl"
#include "common/cluster_wind.glsl"
#include "common/cluster_pixel.glsl"
#include "common/cluster_shade.glsl"

// Cieniowanie z bufora widocznosci (1.7c): wbudowane materialy (drzewa, matowy kolor Partu). Piksele instancji
// z materialem uzytkownika (clusterMaterial != 0) cieniuja ich przebiegi (MeshRenderer, 1.8b) - tu pominiete,
// chyba ze wlaczony podglad.

layout(location = 0) out vec4 outColor;

void main() {
    ClusterPixel px;
    if (!clusterResolvePixel(px)) discard;
    if (pc.params.z < 0.5 && clusterMaterial(px.inst) != 0u) discard;
    uvec2 p = uvec2(gl_FragCoord.xy);
    vec4 info = clusterInfo(px.inst, px.entry.y, px.cl, px.extra, pc.params.z, ClusterGroups(pc.groups));
    if (clusterDebugMode(pc.params.z, 3.0) && !px.voxel && px.item >= uint(pc.params.w)) info.w = float(kClusterDebugSoftware);
    if (clusterDebugMode(pc.params.z, kClusterDebugTriangles)) info.w = float(clusterTriangleDebug(px.entry.y, px.tri));
    if (px.voxel && pc.params.z > 0.5) info.w = float(kClusterDebugVoxel); // woksele (1.10): pomaranczowe
    if (clusterDebugMode(pc.params.z, kClusterDebugOverdraw)) {
        uint pixels = uint(pc.params.y) * uint(frame.viewport.y);
        info.w = float(clusterOverdrawDebug(ClusterOverdraw(clusterAddressOffset(pc.vis, pixels * 8u)).count[p.y * uint(pc.params.y) + p.x]));
    }
    outColor = clusterShade(px.pos, px.normal, px.uv, px.extra, info, pc.params.z);
    gl_FragDepth = px.depth;
}
