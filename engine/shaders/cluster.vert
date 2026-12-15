#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/cluster.glsl"
#include "common/cluster_wind.glsl"

// Klastry wirtualnej geometrii (rasteryzacja sprzetowa, bez bufora indeksow): instancja polecenia = wpis listy
// (instancja, klaster), wierzcholek = trojkat gl_VertexIndex / 3 klastra (128 x 3 wierzcholki na klaster;
// nadmiar - zdegenerowane trojkaty). Cienie: pc.params.y = kaskada (osobna lista na kaskade).

#include "common/cluster_draw.glsl"

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec2 vUv;
layout(location = 3) out vec4 vExtra;
layout(location = 4) flat out vec4 vInfo; // x: gatunek, y: odcien, z: ziarno lisci, w: kolor podgladu (hash)
layout(location = 5) flat out uint vVisId; // bufor widocznosci: wpis listy + trojkat

void main() {
    uvec2 item = ClusterState(pc.state).items[uint(pc.params.x) + uint(gl_InstanceIndex)];
    MeshCluster cl = MeshClusters(pc.clusters).clusters[item.y];
    uint tri = uint(gl_VertexIndex) / 3u;
    int cascade = int(pc.params.y);
    if (tri >= cl.triangleCount) {
        gl_Position = vec4(0.0, 0.0, -2.0, 1.0); // trojkat o zerowym polu (wszystkie wierzcholki tu)
        vPos = vec3(0.0); vNormal = vec3(0.0, 1.0, 0.0); vUv = vec2(0.0); vExtra = vec4(0.0); vInfo = vec4(0.0); vVisId = 0u;
        return;
    }
    ClusterInstance inst = ClusterInstances(pc.instances).inst[item.x & kClusterInstanceMask];
    uint local = clusterTriangleByte(ClusterTriangles(pc.triangles), cl.triangleOffset + uint(gl_VertexIndex));
    uint vi = ClusterVertexIndices(pc.indices).idx[cl.vertexOffset + local];
    ClusterVertex v = ClusterVertices(pc.vertices).v[vi];
    vec3 pos = clusterVertexWorld(inst, v, frame.time.x);
    vPos = pos;
    vNormal = clusterNormalToWorld(inst, v.b.xyz);
    vUv = vec2(v.a.w, v.b.w);
    vExtra = v.c;
    vInfo = clusterInfo(inst, item.y, cl, v.c, pc.params.z, ClusterGroups(pc.groups));
    if (clusterDebugMode(pc.params.z, kClusterDebugTriangles)) vInfo.w = float(clusterTriangleDebug(item.y, tri));
    vVisId = clusterVisId(uint(gl_InstanceIndex), tri);
    gl_Position = cascade >= 0 ? frame.shadowMatrices[cascade] * vec4(pos, 1.0) : frame.viewProj * vec4(pos, 1.0);
}
