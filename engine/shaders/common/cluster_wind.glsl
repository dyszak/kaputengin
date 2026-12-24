// Wiatr drzew w wirtualnej geometrii (1.9c): ugiecie wierzcholka instancji z ClusterInstance::wind (bit
// kClusterInstanceWind). Te same wzory co treeWind (common/tree.glsl): pien ugina sie z wiatrem (kwadratowo
// z wysokoscia) i kolysze, galezie drgaja z faza galezi, liscie trzepoca; sila z powiewow (fale jak meadowGust).
// Wspolne dla cluster.vert, rastra programowego, odtworzenia piksela (cluster_pixel.glsl - te same pozycje co przy
// rasteryzacji) i wektorow ruchu (czas poprzedniej klatki), osadzone tez w materialach uzytkownika.
// Wymaga: frame.glsl, cluster.glsl.
//
// ClusterVertex::c = TreeVertex::wind, z wind.x w metrach (geometry::buildTreeClusterMesh: h^2 x wysokosc drzewa).

const vec2 kClusterWindDir = vec2(0.8, 0.6); // jak kWindDir (terrain.glsl)

float clusterWindNoise(vec2 p) { // szum wartosci 0..1
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    uvec2 c = uvec2(ivec2(i));
    float a = float(clusterHash(c.x * 0x8DA6B343u ^ c.y * 0xD8163841u) & 0xFFFFu);
    float b = float(clusterHash((c.x + 1u) * 0x8DA6B343u ^ c.y * 0xD8163841u) & 0xFFFFu);
    float d = float(clusterHash(c.x * 0x8DA6B343u ^ (c.y + 1u) * 0xD8163841u) & 0xFFFFu);
    float e = float(clusterHash((c.x + 1u) * 0x8DA6B343u ^ (c.y + 1u) * 0xD8163841u) & 0xFFFFu);
    return mix(mix(a, b, u.x), mix(d, e, u.x), u.y) * (1.0 / 65535.0);
}

// Powiew 0..1 w punkcie swiata (xz) w chwili t: duze, wolne fale.
float clusterGust(vec2 world, float t) {
    float g = clusterWindNoise((world - kClusterWindDir * (t * 3.5)) / 24.0) * 0.75 +
              clusterWindNoise((world - kClusterWindDir * (t * 5.0)) / 9.0) * 0.25;
    return smoothstep(0.25, 0.85, g);
}

// Sila powiewu nad instancja i kolysanie pnia w chwili t.
float clusterWindSway(ClusterInstance inst, float t, out float strength) {
    float hash = fract(inst.params.z * 0.6180340 + inst.params.y * 0.37);
    vec2 world = inst.posScale.xz + frame.origin.xz;
    strength = frame.windParams.x * (0.35 + 0.65 * clusterGust(world, t));
    return strength * (0.75 + 0.25 * sin(t * (0.6 + 0.3 * hash) + hash * 6.2831853)) + 0.08 * sin(t * 0.8 + hash * 9.0);
}

// Przesuniecie (przestrzen swiata) wierzcholka o pozycji local (uklad siatki) i danych wiatru wind w chwili t.
vec3 clusterWindOffset(ClusterInstance inst, vec4 wind, vec3 local, float t) {
    if (!clusterWindInstance(inst) || frame.windParams.x <= 0.0 || wind.x + wind.y <= 0.0) return vec3(0.0);
    float hash = fract(inst.params.z * 0.6180340 + inst.params.y * 0.37);
    float strength;
    float sway = clusterWindSway(inst, t, strength);
    vec3 dir = vec3(kClusterWindDir.x, 0.0, kClusterWindDir.y);
    float scale = inst.posScale.w;
    vec3 offset = dir * (sway * wind.x * scale * 0.03);
    float branch = wind.y * (strength + 0.1);
    offset += (dir * 0.7 + vec3(0.0, 0.45, 0.0)) * (sin(t * (1.6 + hash) + wind.z * 6.2831853) * branch * 0.12);
    if (wind.w >= 1.0) { // liscie i igly
        vec3 p = local * scale;
        vec3 f = vec3(sin(t * 6.1 + p.x * 3.1 + p.z * 2.3), sin(t * 5.3 + p.y * 2.7), cos(t * 6.7 + p.z * 3.3 + p.x));
        offset += f * (0.03 * strength + 0.004) * wind.y;
    }
    return offset;
}

// Pozycja wierzcholka puli w przestrzeni renderowania (z wiatrem) w chwili t.
vec3 clusterVertexWorld(ClusterInstance inst, ClusterVertex v, float t) {
    return clusterToWorld(inst, v.a.xyz) + clusterWindOffset(inst, v.c, v.a.xyz, t);
}

// Najwieksze wychylenie (m) wierzcholka instancji na wietrze - zapas sfer odrzucania. top = wysokosc zasobu
// (uklad siatki), sila wiatru <= frame.windParams.x: pien (sway <= sila + 0.08) * 0.03 * wysokosc + galezie + liscie.
float clusterWindReach(ClusterInstance inst, float top) {
    if (!clusterWindInstance(inst) || frame.windParams.x <= 0.0) return 0.0;
    float w = frame.windParams.x;
    return (w + 0.08) * 0.03 * top * inst.posScale.w + 0.12 * (w + 0.1) + 0.06 * w + 0.01;
}

// Ciasniejszy obrys klastra w chwili t (cienie w malych stronach): przesuwa srodek c o ugiecie pnia na wysokosci klastra i
// zwraca zapas promienia (roznica ugiecia w klastrze, galezie, liscie). bounds = sfera klastra (uklad siatki), height =
// wysokosc drzewa (ClusterAsset::extra.x; ugiecie wierzcholka = y^2 / height, TreeGeometry).
float clusterWindBounds(ClusterInstance inst, float height, vec4 bounds, float t, inout vec3 c) {
    if (!clusterWindInstance(inst) || frame.windParams.x <= 0.0) return 0.0;
    float strength;
    float bend = clusterWindSway(inst, t, strength) * 0.03 * inst.posScale.w;
    float h = max(height, 0.1);
    float low = clamp(bounds.y - bounds.w, 0.0, h), high = clamp(bounds.y + bounds.w, 0.0, h);
    float a = low * low / h, b = high * high / h;
    c += vec3(kClusterWindDir.x, 0.0, kClusterWindDir.y) * (bend * 0.5 * (a + b));
    return abs(bend) * 0.5 * (b - a) + 0.1 * (strength + 0.1) + 1.7321 * (0.03 * strength + 0.004) + 0.005;
}
