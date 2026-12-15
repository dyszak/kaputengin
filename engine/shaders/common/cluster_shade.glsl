// Material klastrow (cluster.frag - rysowanie bezposrednie, cluster_resolve.frag - z bufora widocznosci):
// drzewa (extra = TreeVertex::wind: kora / liscie i igly z trojkatow) albo matowy (extra.w < 0: Party, kolor = info.xyz z
// ClusterInstance::params). mode: 1 = kolor klastra,
// 2 = kolor poziomu hierarchii. Wymaga frame/terrain/tree.glsl.

// Cien drzewa: probka przesunieta ku sloncu o blad uproszczenia drzew w mapie cieni (frame.foliageParams.x).
float treeShadow(vec3 pos, vec3 n) { return kaputSunShadowOffset(pos, n, frame.foliageParams.x) * cloudShadow(pos); }

float clusterSurface(vec4 extra) { return extra.w < 0.0 ? -1.0 : floor(extra.w + 0.001); }

// Kolor wyjsciowy (kaputOutput); pos = przestrzen renderowania, n = normalna zwrocona do kamery.
vec4 clusterShade(vec3 pos, vec3 n, vec2 uv, vec4 extra, vec4 info, float mode) {
    float surface = clusterSurface(extra);
    float leaf = surface >= 1.0 ? treeLeafIndex(uv) : 0.0;
    if (mode > 0.5) {
        uint h = uint(info.w);
        vec3 c = vec3(float(h & 31u), float((h >> 5) & 31u), float((h >> 10) & 31u)) / 31.0 * 0.8 + 0.2;
        return kaputOutput(toGamma(toLinear(c) * (0.35 + 0.65 * max(dot(n, normalize(frame.sunDir.xyz)), 0.0))), 1.0);
    }
    vec3 lit;
    if (surface < 0.0) {
        lit = toLinear(shade(info.xyz, n, pos, 0.8, 0.0)); // jak domyslny wyglad Partu (mesh.frag)
    } else if (surface < 0.5) {
        float ao = clamp(fract(extra.w) / 0.9, 0.0, 1.0);
        lit = toLinear(shadeShadowed(treeAlbedo(info.x, surface, uv, info.y, leaf), n, pos, 0.85, 0.0,
                                     dot(n, frame.sunDir.xyz) > 0.0 ? treeShadow(pos, n) : 0.0)) * ao;
    } else {
        float ao = clamp(fract(extra.w) / 0.9, 0.0, 1.0);
        vec3 c = treeAlbedo(info.x, surface, uv, info.y, leaf);
        lit = treeShadeLeaves(c, n, pos, ao, treeNeedles(surface) ? 0.7 : 0.8, treeShadow(pos, n));
    }
    return kaputOutput(applyFog(toGamma(lit), pos), 1.0);
}
