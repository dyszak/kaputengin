#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define TREE_NO_PUSH
#include "common/frame.glsl"
#include "common/terrain.glsl"
#include "common/tree.glsl"
#include "common/cluster.glsl"
#include "common/cluster_resolve.glsl"
#include "common/cluster_shade.glsl"

// Cieniowanie z bufora widocznosci (1.7c): piksel -> wpis listy + trojkat; atrybuty odtworzone barycentrycznie
// z promienia kamery przez srodek piksela (bez interpolacji sprzetowej), glebia z bufora (gl_FragDepth - test
// z terenem i reszta sceny w przebiegu glownym).

layout(location = 0) out vec4 outColor;

ClusterVertex clusterVertex(MeshCluster cl, uint corner) {
    uint local = clusterTriangleByte(ClusterTriangles(pc.triangles), cl.triangleOffset + corner);
    return ClusterVertices(pc.vertices).v[ClusterVertexIndices(pc.indices).idx[cl.vertexOffset + local]];
}

void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    uvec2 v = ClusterVisRead(pc.vis).px[p.y * uint(pc.params.y) + p.x];
    if (v.x == 0u) discard;
    uint item = (v.x >> kClusterVisTriangleBits) - 1u;
    uint tri = v.x & ((1u << kClusterVisTriangleBits) - 1u);
    float depth = uintBitsToFloat(v.y);
    uvec2 entry = ClusterState(pc.state).items[uint(pc.params.x) + item];
    MeshCluster cl = MeshClusters(pc.clusters).clusters[entry.y];
    ClusterInstance inst = ClusterInstances(pc.instances).inst[entry.x & kClusterInstanceMask];
    ClusterVertex v0 = clusterVertex(cl, tri * 3u);
    ClusterVertex v1 = clusterVertex(cl, tri * 3u + 1u);
    ClusterVertex v2 = clusterVertex(cl, tri * 3u + 2u);
    vec3 p0 = clusterToWorld(inst, v0.a.xyz);
    vec3 e1 = clusterToWorld(inst, v1.a.xyz) - p0;
    vec3 e2 = clusterToWorld(inst, v2.a.xyz) - p0;

    // Promien kamery przez srodek piksela (ta sama macierz z jitterem co rasteryzacja) -> barycentryczne.
    vec3 cam = frame.cameraPos.xyz;
    vec3 dir = kaputUnproject(gl_FragCoord.xy * frame.viewport.zw, depth) - cam;
    vec3 pv = cross(dir, e2);
    float det = dot(e1, pv);
    vec3 tv = cam - p0;
    float invDet = abs(det) > 1e-20 ? 1.0 / det : 0.0;
    float b1 = clamp(dot(tv, pv) * invDet, 0.0, 1.0);
    float b2 = clamp(dot(dir, cross(tv, e1)) * invDet, 0.0, 1.0 - b1);
    vec3 b = vec3(1.0 - b1 - b2, b1, b2);

    vec3 pos = p0 + e1 * b.y + e2 * b.z;
    vec3 n = normalize(clusterRotate(inst.rotation, v0.b.xyz * b.x + v1.b.xyz * b.y + v2.b.xyz * b.z));
    if (dot(cross(e1, e2), tv) < 0.0) n = -n; // tyl (karty lisci dwustronne) - jak gl_FrontFacing
    vec2 uv = vec2(v0.a.w, v0.b.w) * b.x + vec2(v1.a.w, v1.b.w) * b.y + vec2(v2.a.w, v2.b.w) * b.z;
    vec4 extra = v0.c * b.x + v1.c * b.y + v2.c * b.z;
    vec4 info = clusterInfo(inst, entry.y, cl, extra, pc.params.z, ClusterGroups(pc.groups));
    if (clusterDebugMode(pc.params.z, 3.0) && item >= uint(pc.params.w)) info.w = float(kClusterDebugSoftware);
    if (clusterDebugMode(pc.params.z, kClusterDebugTriangles)) info.w = float(clusterTriangleDebug(entry.y, tri));
    if (clusterDebugMode(pc.params.z, kClusterDebugOverdraw)) {
        uint pixels = uint(pc.params.y) * uint(frame.viewport.y);
        info.w = float(clusterOverdrawDebug(ClusterOverdraw(clusterAddressOffset(pc.vis, pixels * 8u)).count[p.y * uint(pc.params.y) + p.x]));
    }
    outColor = clusterShade(pos, n, uv, extra, info, pc.params.z);
    gl_FragDepth = depth;
}
