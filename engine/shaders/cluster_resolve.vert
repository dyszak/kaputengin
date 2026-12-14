#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/cluster.glsl"
#include "common/cluster_resolve.glsl"

// Kafel 16 x 16 z klastrami (instancja = wpis listy kafli) jako prostokat w NDC.

void main() {
    uint tile = ClusterTiles(pc.tiles).tiles[gl_InstanceIndex];
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 0), vec2(1, 1), vec2(0, 1));
    vec2 px = (vec2(tile & 0xFFFFu, tile >> 16) + corners[gl_VertexIndex]) * float(kClusterTileSize);
    vec2 uv = min(px * frame.viewport.zw, vec2(1.0));
    gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0); // viewport z ujemna wysokoscia
    // Przebieg materialu / wektorow ruchu: kafle bez jego pikseli odpadaja (zdegenerowany prostokat).
    uvec2 size = uvec2(uint(pc.params.y), uint(frame.viewport.y));
    bool masked = pc.params.z < 0.5 || pc.material.x == kClusterVelocityPass;
    if (masked &&
        (clusterTileMasks(pc.tiles, size).mask[gl_InstanceIndex] & clusterPassBit(pc.material.x)) == 0u)
        gl_Position = vec4(0.0, 0.0, 0.0, 0.0);
}
