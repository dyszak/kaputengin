#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/shadow_page_clip.glsl"
#include "common/cluster.glsl"
#include "common/cluster_wind.glsl"
#include "common/cluster_draw.glsl"

// Klastry w stronach wirtualnej mapy cieni (1.12): jak cluster.vert, wpis listy = (instancja, klaster | strona puli << 21).
void main() {
    uvec2 item = ClusterState(pc.state).items[uint(pc.params.x) + uint(gl_InstanceIndex)];
    MeshCluster cl = MeshClusters(pc.clusters).clusters[item.y & kClusterPageClusterMask];
    if (uint(gl_VertexIndex) / 3u >= cl.triangleCount) {
        shadowPageDegenerate();
        return;
    }
    ClusterInstance inst = ClusterInstances(pc.instances).inst[item.x & kClusterInstanceMask];
    uint local = clusterTriangleByte(ClusterTriangles(pc.triangles), cl.triangleOffset + uint(gl_VertexIndex));
    ClusterVertex v = ClusterVertices(pc.vertices).v[ClusterVertexIndices(pc.indices).idx[cl.vertexOffset + local]];
    shadowPageVertex(item.y >> kClusterPageShift, clusterVertexWorld(inst, v, frame.time.x));
}
