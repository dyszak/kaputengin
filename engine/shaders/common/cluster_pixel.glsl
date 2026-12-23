// Odtworzenie piksela z bufora widocznosci (1.7c/1.8b): cluster_resolve.frag i materialy uzytkownika w klastrach
// (shader generowany w locie, kaput/shader). Piksel -> wpis listy + trojkat; atrybuty barycentrycznie z promienia
// kamery przez srodek piksela (bez interpolacji sprzetowej), glebia z bufora.
// Wymaga: frame.glsl, cluster.glsl, cluster_resolve.glsl (pc), cluster_wind.glsl.

struct ClusterPixel {
    uint item;    // wpis listy kadru (od pc.params.x)
    uint tri;
    float depth;  // reverse-Z z bufora widocznosci (gl_FragDepth)
    uvec2 entry;  // x instancja, y klaster
    MeshCluster cl;
    ClusterInstance inst;
    vec3 pos;     // przestrzen renderowania
    vec3 normal;  // swiat, zwrocona do kamery
    vec2 uv;
    vec4 extra;
    vec3 local;   // uklad siatki
    vec3 localNormal;
    vec3 bary;    // wspolrzedne barycentryczne w trojkacie (wierzcholki: clusterPixelVertex(cl, tri * 3 + i))
    bool voxel;   // 1.10: piksel woksela (entry = wpis paczki cegielek, tri = woksel, cl = klaster 0 - bez znaczenia)
};

ClusterVertex clusterPixelVertex(MeshCluster cl, uint corner) {
    uint local = clusterTriangleByte(ClusterTriangles(pc.triangles), cl.triangleOffset + corner);
    return ClusterVertices(pc.vertices).v[ClusterVertexIndices(pc.indices).idx[cl.vertexOffset + local]];
}

// Woksel (1.10, cluster_voxel.comp): ten sam marsz promienia co przy zapisie -> woksel trafienia; pozycja z glebi,
// normalna i powierzchnia z danych woksela; uv.x = skrot woksela (kolor liscia jak treeLeafIndex), extra.w =
// powierzchnia + AO * 0.9 jak wierzcholki drzew.
void clusterResolveVoxel(uvec2 v, inout ClusterPixel px) {
    ClusterState st = ClusterState(pc.state);
    uint entry = (v.x & ~kClusterVisVoxel) - 1u;
    px.voxel = true;
    px.item = entry;
    px.depth = uintBitsToFloat(v.y);
    px.entry = st.items[st.voxelPool.w + entry * 2u];
    px.inst = ClusterInstances(pc.instances).inst[px.entry.x & kClusterInstanceMask];
    px.cl = MeshClusters(pc.clusters).clusters[0];
    vec3 cam = frame.cameraPos.xyz;
    vec3 dir = kaputViewRay(gl_FragCoord.xy * frame.viewport.zw);
    float t;
    uint brickIndex, bit;
    uint bits = 0u;
    if (voxelMarch(pc.voxels, px.inst, px.entry.y, cam, dir, t, brickIndex, bit)) {
        VoxelBrick brick = voxelBricks(pc.voxels).bricks[brickIndex];
        bits = voxelData(pc.voxels).voxels[voxelDataIndex(brick, bit)];
    } else { // rozbieznosc numeryczna na brzegu bryly - liscie zwrocone do kamery
        brickIndex = 0u;
        bit = 0u;
        bits = 0xFF000000u | (3u << 28);
    }
    px.tri = bit;
    px.pos = kaputUnproject(gl_FragCoord.xy * frame.viewport.zw, px.depth);
    px.local = clusterToLocal(px.inst, px.pos);
    px.localNormal = voxelNormal(bits);
    px.normal = normalize(clusterNormalToWorld(px.inst, px.localNormal));
    if (bits == (0xFF000000u | (3u << 28))) px.normal = normalize(-dir);
    uint surface = voxelSurface(bits);
    px.extra = vec4(0.0, 0.0, 0.0, surface == 15u ? -1.0 : float(surface) + voxelAo(bits) * 0.9);
    px.uv = vec2((float(clusterHash(brickIndex * 64u + bit) & 63u) + 0.5) / 64.0, 0.5);
    px.bary = vec3(1.0, 0.0, 0.0);
}

// Daleki las (1.11): powtorzony marsz przez kolumny wezla; instancja zastepcza niesie gatunek i odcien (material 0,
// bez wiatru i ruchu).
void clusterResolveForestProxy(uint head, uvec2 v, inout ClusterPixel px) {
    uint chunk = (head & 0x7FFFFFFFu) >> 7, node = head & 127u;
    ForestProxyChunk ch = ForestProxyChunks(ClusterState(pc.state).proxyInfo.xy).chunks[chunk];
    px.voxel = true;
    px.item = (v.x & ~kClusterVisVoxel) - 1u;
    px.depth = uintBitsToFloat(v.y);
    px.entry = uvec2(0u, node);
    px.cl = MeshClusters(pc.clusters).clusters[0];
    vec3 cam = frame.cameraPos.xyz;
    vec3 dir = kaputViewRay(gl_FragCoord.xy * frame.viewport.zw);
    ForestProxyHit hit;
    ForestProxySurface s;
    if (forestProxyMarch(ch, node, cam, dir, hit)) s = forestProxySurface(hit, ForestProxyData(ch.data).nodes[node].range);
    else s = ForestProxySurface(normalize(-dir), 3.0, 0.8, 3.0, 0.5, vec2(0.5)); // rozbieznosc numeryczna
    float one = 1.0;
    px.inst = ClusterInstance(vec4(ch.offset.xyz, 1.0), vec4(0.0, 0.0, 0.0, 1.0),
                              uvec4(0u, uvec3(floatBitsToUint(one))), vec4(s.species, s.tint, 0.0, 0.0));
    px.tri = hit.hash & 63u;
    px.pos = kaputUnproject(gl_FragCoord.xy * frame.viewport.zw, px.depth);
    px.local = px.pos - ch.offset.xyz;
    px.normal = s.normal;
    px.localNormal = s.normal;
    px.extra = vec4(0.0, 0.0, 0.0, s.surface + s.ao * 0.9);
    px.uv = s.uv;
    px.bary = vec3(1.0, 0.0, 0.0);
}

bool clusterResolvePixel(out ClusterPixel px) {
    uvec2 p = uvec2(gl_FragCoord.xy);
    uvec2 v = ClusterVisRead(pc.vis).px[p.y * uint(pc.params.y) + p.x];
    if (v.x == 0u) return false;
    if (clusterVisIsVoxel(v.x)) {
        ClusterState st = ClusterState(pc.state);
        uint head = st.items[st.voxelPool.w + ((v.x & ~kClusterVisVoxel) - 1u) * 2u].x;
        if ((head & kForestProxyEntry) != 0u) {
            clusterResolveForestProxy(head, v, px);
            return true;
        }
        clusterResolveVoxel(v, px);
        return true;
    }
    px.voxel = false;
    px.item = (v.x >> kClusterVisTriangleBits) - 1u;
    px.tri = v.x & ((1u << kClusterVisTriangleBits) - 1u);
    px.depth = uintBitsToFloat(v.y);
    px.entry = ClusterState(pc.state).items[uint(pc.params.x) + px.item];
    px.cl = MeshClusters(pc.clusters).clusters[px.entry.y];
    px.inst = ClusterInstances(pc.instances).inst[px.entry.x & kClusterInstanceMask];
    ClusterVertex v0 = clusterPixelVertex(px.cl, px.tri * 3u);
    ClusterVertex v1 = clusterPixelVertex(px.cl, px.tri * 3u + 1u);
    ClusterVertex v2 = clusterPixelVertex(px.cl, px.tri * 3u + 2u);
    // Pozycje jak przy rasteryzacji (z wiatrem drzew, cluster_wind.glsl).
    vec3 p0 = clusterVertexWorld(px.inst, v0, frame.time.x);
    vec3 e1 = clusterVertexWorld(px.inst, v1, frame.time.x) - p0;
    vec3 e2 = clusterVertexWorld(px.inst, v2, frame.time.x) - p0;

    // Promien kamery przez srodek piksela (ta sama macierz z jitterem co rasteryzacja) -> barycentryczne.
    vec3 cam = frame.cameraPos.xyz;
    vec3 dir = kaputUnproject(gl_FragCoord.xy * frame.viewport.zw, px.depth) - cam;
    vec3 pv = cross(dir, e2);
    float det = dot(e1, pv);
    vec3 tv = cam - p0;
    float invDet = abs(det) > 1e-20 ? 1.0 / det : 0.0;
    float b1 = clamp(dot(tv, pv) * invDet, 0.0, 1.0);
    float b2 = clamp(dot(dir, cross(tv, e1)) * invDet, 0.0, 1.0 - b1);
    vec3 b = vec3(1.0 - b1 - b2, b1, b2);
    px.bary = b;

    px.pos = p0 + e1 * b.y + e2 * b.z;
    px.localNormal = normalize(v0.b.xyz * b.x + v1.b.xyz * b.y + v2.b.xyz * b.z);
    px.normal = normalize(clusterNormalToWorld(px.inst, px.localNormal));
    px.extra = v0.c * b.x + v1.c * b.y + v2.c * b.z;
    // Tyl trojkata (jak gl_FrontFacing; kolejnosc wierzcholkow zgodna z normalnymi): normalna ku kamerze. Bez lisci
    // drzew (extra.w >= 1): ich normalna jest wygladzona na zewnatrz korony (bryla) i zostaje.
    if (px.extra.w < 1.0 && dot(cross(e1, e2), tv) < 0.0) {
        px.normal = -px.normal;
        px.localNormal = -px.localNormal;
    }
    px.uv = vec2(v0.a.w, v0.b.w) * b.x + vec2(v1.a.w, v1.b.w) * b.y + vec2(v2.a.w, v2.b.w) * b.z;
    px.local = v0.a.xyz * b.x + v1.a.xyz * b.y + v2.a.xyz * b.z;
    return true;
}
