// Material drzew geometrycznych (geometry/TreeGeometry, wirtualna geometria): kolor kory i lisci, oswietlenie
// lisci. Uzywaja go cluster.frag, cluster_resolve.frag i cluster_shade.glsl. Wiatr: common/cluster_wind.glsl.
// Wymaga: frame.glsl, terrain.glsl (wnoise).
// (1.9c: usuniete karty lisci z alpha testem, siatki LOD i impostory - zostaly tylko liscie z trojkatow.)

// Rodzaje powierzchni (TreeSurface): 0 kora, 3 liscie, 4 igly (z trojkatow; 1-2 = dawne karty, nieuzywane).
bool treeNeedles(float surface) { return surface > 3.5; }

// Numer liscia (odcien): geometria - z uv.x (TreeGeometry: kolejne liscie maja rozne uv.x).
float treeLeafIndex(vec2 uv) { return floor(uv.x * 64.0); }

// Kolor (gamma) powierzchni drzewa: kora albo liscie/igly gatunku, z odcieniem drzewa (tint) i liscia.
// Gatunki geometryczne (species >= 3, TreeGeometry: dab, buk, brzoza, sosna, swierk, krzew, mlode, martwy).
vec3 treeAlbedoGeometric(int type, float surface, vec2 uv, float tint, float leaf) {
    if (surface < 0.5) {
        float streak = wnoise(vec2(uv.x * 18.0, uv.y * 2.0), 3.0) * 0.6 + wnoise(vec2(uv.x * 41.0, uv.y * 6.0), 3.0) * 0.4;
        if (type == 2) { // brzoza: biala z czarnymi przetarciami
            float marks = smoothstep(0.62, 0.7, wnoise(vec2(uv.x * 6.0, uv.y * 9.0), 3.0));
            return mix(vec3(0.78, 0.76, 0.70), vec3(0.12, 0.11, 0.10), marks) * mix(0.85, 1.05, streak);
        }
        vec3 bark = type == 0 ? vec3(0.42, 0.37, 0.31)          // dab: ciemna, spekana
                  : type == 1 ? vec3(0.62, 0.61, 0.56)          // buk: gladka szara
                  : type == 3 ? vec3(0.60, 0.38, 0.24)          // sosna: rudawa
                  : type == 4 ? vec3(0.45, 0.35, 0.27)          // swierk
                  : type == 7 ? vec3(0.58, 0.55, 0.50)          // martwy: wyblakly
                  : vec3(0.47, 0.39, 0.29);                     // krzew, mlode
        float rough = type == 1 ? 0.25 : 0.6;
        return bark * mix(1.0 - rough, 1.0 + rough * 0.25, streak);
    }
    vec3 a, b;
    if (type == 0) { a = vec3(0.22, 0.38, 0.09); b = vec3(0.34, 0.45, 0.12); }      // dab
    else if (type == 1) { a = vec3(0.27, 0.45, 0.10); b = vec3(0.40, 0.53, 0.13); } // buk
    else if (type == 2) { a = vec3(0.34, 0.52, 0.13); b = vec3(0.50, 0.58, 0.16); } // brzoza
    else if (type == 3) { a = vec3(0.18, 0.32, 0.12); b = vec3(0.26, 0.38, 0.13); } // sosna
    else if (type == 4) { a = vec3(0.10, 0.24, 0.12); b = vec3(0.15, 0.30, 0.13); } // swierk
    else { a = vec3(0.28, 0.47, 0.12); b = vec3(0.40, 0.54, 0.14); }                // krzew, mlode
    float l = fract(sin(leaf * 12.9898 + tint * 78.233) * 43758.5453);
    vec3 c = mix(a, b, clamp(tint * 0.7 + l * 0.5 - 0.1, 0.0, 1.0));
    return c * mix(0.85, 1.1, l) * mix(0.9, 1.05, uv.y); // jasniejszy ku czubkowi liscia
}

// Kolor (gamma): species = kTreeTypeShaderBase (3) + TreeType.
vec3 treeAlbedo(float species, float surface, vec2 uv, float tint, float leaf) {
    return treeAlbedoGeometric(int(max(species - 3.0, 0.0) + 0.5), surface, uv, tint, leaf);
}

// Oswietlenie lisci: PBR + swiatlo przechodzace przez liscie pod slonce (jak trawa).
// sunVisibility: cien (shadowFactor).
vec3 treeShadeLeaves(vec3 c, vec3 n, vec3 pos, float ao, float roughness, float sunVisibility) {
    vec3 lit = toLinear(shadeShadowed(c, n, pos, roughness, 0.0, dot(n, frame.sunDir.xyz) > 0.0 ? sunVisibility : 0.0)) * ao;
    vec3 v = normalize(frame.cameraPos.xyz - pos);
    vec3 l = normalize(frame.sunDir.xyz);
    float ambient = pow(clamp(frame.sunDir.w, 0.0, 1.0), 2.2);
    float back = pow(clamp(dot(-v, l), 0.0, 1.0), 4.0);
    float sun = (1.0 - ambient) * max(l.y, 0.0) * sunVisibility;
    lit += toLinear(c * vec3(1.0, 1.15, 0.6)) * toLinear(sunColor()) * sun * (back * 0.9 + 0.12) * mix(0.4, 1.0, ao);
    return lit;
}
