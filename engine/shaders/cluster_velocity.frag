#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "common/frame.glsl"
#include "common/cluster.glsl"
#include "common/cluster_resolve.glsl"
#include "common/cluster_wind.glsl"
#include "common/cluster_pixel.glsl"

// Wektory ruchu ruchomych instancji klastrow (1.8c, TAA) i drzew na wietrze (1.9c): piksel z bufora widocznosci,
// ten sam punkt siatki w poprzedniej transformacji instancji (pc.groups = ClusterInstanceExtras), z wiatrem w chwili
// poprzedniej klatki (wierzcholki trojkata, potem barycentrycznie) i w poprzedniej kamerze.
// Kafle tylko z ruchomymi instancjami / drzewami (bit 31 maski kafla). Jak velocity.frag: zasloniete wg koncowej glebi pomijane.

layout(location = 0) out vec2 outVelocity;

void main() {
    ClusterPixel px;
    // Woksele (1.10): bez wiatru, tylko ruch kamery (jak tlo).
    if (!clusterResolvePixel(px) || px.voxel || !(clusterMoving(px.inst) || clusterWindInstance(px.inst))) discard;
    float scene = texelFetch(kaputSceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    if (px.depth < scene * 0.997 - 1e-7) discard; // zasloniety (Part klasyczny, woda)
    ClusterInstanceExtra prev = ClusterInstanceExtras(pc.groups).inst[px.entry.x & kClusterInstanceMask];
    vec3 prevPos = prev.prevPosition.xyz + clusterRotate(prev.prevRotation, px.local * prev.prevScale.xyz);
    if (clusterWindInstance(px.inst)) {
        float t0 = frame.time.x - frame.time.y;
        vec3 w = vec3(0.0);
        for (uint i = 0u; i < 3u; ++i) {
            ClusterVertex v = clusterPixelVertex(px.cl, px.tri * 3u + i);
            w += clusterWindOffset(px.inst, v.c, v.a.xyz, t0) * px.bary[i];
        }
        prevPos += w;
    }
    vec4 cur = frame.viewProj * vec4(px.pos, 1.0);
    vec4 old = frame.prevViewProj * vec4(prevPos, 1.0);
    if (old.w <= 0.0) { outVelocity = vec2(9.0); return; } // za kamera - historia niewazna
    vec2 jitterUv = vec2(frame.taaParams.x, -frame.taaParams.y) * 0.5;
    vec2 c = vec2(cur.x / cur.w * 0.5 + 0.5, 0.5 - cur.y / cur.w * 0.5) - jitterUv;
    vec2 p = vec2(old.x / old.w * 0.5 + 0.5, 0.5 - old.y / old.w * 0.5);
    outVelocity = p - c;
}
