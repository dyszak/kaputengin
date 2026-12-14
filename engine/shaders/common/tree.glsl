// Drzewa i krzewy: wspolne dla tree_cull.comp, tree*.vert/frag (siatki), tree_impostor.* i tree_capture.*.
// Wymaga: frame.glsl, terrain.glsl (meadowGust, kWindDir), GL_EXT_buffer_reference(_uvec2).
//
// Instancje wybiera tree_cull.comp (odleglosc, kadr, kaskady cieni, poziom szczegolowosci); rysowanie posrednie,
// jedno polecenie na kubelek, poczatek kubelka w pc.params.w (bez drawIndirectFirstInstance).

// Wybrane drzewo: pos.xyz = nasada (przestrzen renderowania), pos.w = skala;
// info: x = obrot wokol Y, y = rodzaj, z = odcien 0..1, w = przejscie LOD (dither: > 0 znika, < 0 pojawia sie).
struct TreeDraw {
    vec4 pos;
    vec4 info;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer TreeDraws { TreeDraw draws[]; };

// Rodzaj drzewa (TreeRenderer::kinds): size = (pol szerokosci, min Y, max Y, promien kuli),
// info = (gatunek 0/1/2, mnoznik zasiegu, -, -).
struct TreeKind {
    vec4 size;
    vec4 info;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer TreeKinds { TreeKind kinds[]; };

#ifndef TREE_NO_PUSH
layout(push_constant) uniform Push {
    uvec2 draws;  // TreeDraws (wszystkie kubelki)
    uvec2 kinds;  // TreeKinds
    vec4 params;  // x: wiatr 0..1, y: kaskada cieni (tree_shadow), z: zasieg drzew (m), w: poczatek kubelka
    vec4 tile;    // xy: floating origin modulo kPeriod (pozycja na lace = tile.xy + pozycja.xz)
} pc;
#endif

vec3 treeRotate(vec3 p, float angle) {
    float c = cos(angle), s = sin(angle);
    return vec3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
}

float treeHash(vec3 p) { return fract(sin(dot(p, vec3(12.9898, 78.233, 37.719))) * 43758.5453); }

// Przesuniecie wierzcholka przez wiatr (w przestrzeni swiata). wind = TreeVertex::wind, root = nasada,
// height = wysokosc drzewa (m), local = pozycja w modelu (przeskalowana), t = czas.
// Pien ugina sie z wiatrem (kwadratowo z wysokoscia) i powoli kolysze, galezie drgaja z faza galezi, liscie
// trzepoczą. Sila z tych samych powiewow, co trawa (meadowGust) - fale wiatru ida przez lake i las razem.
vec3 treeWind(vec4 wind, vec3 root, vec3 local, float height, float windStrength, vec2 tile, float t) {
    float hash = treeHash(root);
    float strength = windStrength * (0.35 + 0.65 * meadowGust(tile, t));
    vec3 dir = vec3(kWindDir.x, 0.0, kWindDir.y);
    float sway = strength * (0.75 + 0.25 * sin(t * (0.6 + 0.3 * hash) + hash * 6.2831853)) + 0.08 * sin(t * 0.8 + hash * 9.0);
    vec3 offset = dir * (sway * wind.x * height * 0.03);
    float branch = wind.y * (strength + 0.1);
    offset += (dir * 0.7 + vec3(0.0, 0.45, 0.0)) * (sin(t * (1.6 + hash) + wind.z * 6.2831853) * branch * 0.12);
    if (wind.w >= 1.0) { // liscie i igly
        vec3 f = vec3(sin(t * 6.1 + local.x * 3.1 + local.z * 2.3), sin(t * 5.3 + local.y * 2.7),
                      cos(t * 6.7 + local.z * 3.3 + local.x));
        offset += f * (0.03 * strength + 0.004) * wind.y;
    }
    return offset;
}

// Szum przeplatany (dither przejsc LOD) - staly w pikselu, TAA wygladza.
float treeDither(vec2 fragCoord) { return fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715)))); }
// true = piksel odrzucony przez przejscie LOD (fade z TreeDraw::info.w).
bool treeFadeDiscard(float fade, vec2 fragCoord) {
    float n = treeDither(fragCoord);
    return fade > 0.0 ? n < fade : (fade < 0.0 && n >= -fade);
}

// Rodzaje powierzchni (TreeSurface): 0 kora, 1-2 karty lisci/igiel (alpha test), 3-4 liscie/igly z trojkatow (1.9).
bool treeAlphaTested(float surface) { return surface > 0.5 && surface < 2.5; }
bool treeNeedles(float surface) { return abs(surface - 2.0) < 0.5 || surface > 3.5; }

// Liscie na karcie: 7 elips; srodek z haszu calkowitego (bez sin - tanio w cieniach i buforze widocznosci),
// obrot a = seed * 6 + i * 2.4 przez obracanie o staly kat (jeden cos/sin na karte).
const int kTreeLeaves = 7;
uint treeLeafHash(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
float treeLeafEllipse(vec2 uv, uint h, vec2 rot) {
    vec2 c = vec2(float(h & 0xFFFFu), float(h >> 16)) * (0.66 / 65535.0) + 0.17;
    vec2 d = uv - c;
    d = vec2(rot.x * d.x - rot.y * d.y, rot.y * d.x + rot.x * d.y) / vec2(0.12, 0.21);
    return 1.0 - dot(d, d);
}
const vec2 kTreeLeafStep = vec2(-0.7373937, 0.6754632); // cos(2.4), sin(2.4)
vec2 treeLeafRotate(vec2 r) { return vec2(r.x * kTreeLeafStep.x - r.y * kTreeLeafStep.y, r.y * kTreeLeafStep.x + r.x * kTreeLeafStep.y); }

// Ksztalt na karcie (uv 0..1): liscie - kilka elips wokol losowych punktow; igly - galazka z igielkami po obu
// stronach. Zwraca > 0 wewnatrz; leaf = numer liscia (odcien).
float treeLeafMask(vec2 uv, float surface, float seed, out float leaf) {
    leaf = 0.0;
    if (surface > 2.5) { leaf = floor(uv.x * 64.0); return 1.0; } // geometria: lisc = trojkaty, odcien z uv.x
    if (surface < 1.5) {
        float m = -1.0;
        uint h0 = treeLeafHash(floatBitsToUint(seed));
        vec2 rot = vec2(cos(seed * 6.0), sin(seed * 6.0));
        for (int i = 0; i < kTreeLeaves; ++i) {
            float e = treeLeafEllipse(uv, treeLeafHash(h0 + uint(i) * 0x9E3779B9u), rot);
            if (e > m) { m = e; leaf = float(i); }
            rot = treeLeafRotate(rot);
        }
        return m;
    }
    // Dwie warstwy cienkich igiel skosnie od osi, kazdy rzad o losowej dlugosci (postrzepiony brzeg, bez "grzebienia").
    float across = abs(uv.x - 0.5) * 2.0;           // 0 na osi galazki
    float reach = (1.0 - uv.y * 0.45) * 0.95;       // igly krotsze ku koncowi
    float stem = 0.035 - across;
    float best = -1.0;
    for (int layer = 0; layer < 2; ++layer) {
        float t = uv.y * 34.0 + float(layer) * 0.5 - across * (layer == 0 ? 2.6 : 1.7);
        float id = floor(t);
        float h = fract(sin((id + seed * 17.0 + float(layer) * 91.0) * 12.9898) * 43758.5453);
        float len = reach * mix(0.55, 1.0, h);
        float w = 0.2 * (1.0 - across / max(len, 1e-3)) + 0.05; // igla zweza sie ku czubkowi
        float m = min(w - abs(fract(t) - 0.5), (len - across) * 0.5);
        if (m > best) { best = m; leaf = id; }
    }
    return max(stem, best);
}

// Sam alpha test (cienie, bufor widocznosci, wektory ruchu): to samo co treeLeafMask(...) >= 0, ale liscie
// koncza na pierwszej trafionej elipsie.
bool treeLeafCovered(vec2 uv, float surface, float seed) {
    if (surface > 2.5) return true;
    if (surface < 1.5) {
        uint h0 = treeLeafHash(floatBitsToUint(seed));
        vec2 rot = vec2(cos(seed * 6.0), sin(seed * 6.0));
        for (int i = 0; i < kTreeLeaves; ++i) {
            if (treeLeafEllipse(uv, treeLeafHash(h0 + uint(i) * 0x9E3779B9u), rot) >= 0.0) return true;
            rot = treeLeafRotate(rot);
        }
        return false;
    }
    float leaf;
    return treeLeafMask(uv, surface, seed, leaf) >= 0.0;
}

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

vec3 treeAlbedo(float species, float surface, vec2 uv, float tint, float leaf) {
    if (species > 2.5) return treeAlbedoGeometric(int(species - 3.0 + 0.5), surface, uv, tint, leaf);
    if (surface < 0.5) {
        vec3 bark = species > 0.5 && species < 1.5 ? vec3(0.36, 0.25, 0.18) : vec3(0.34, 0.31, 0.27);
        float streak = wnoise(vec2(uv.x * 18.0, uv.y * 2.0), 3.0) * 0.6 + wnoise(vec2(uv.x * 41.0, uv.y * 6.0), 3.0) * 0.4;
        return bark * mix(0.6, 1.15, streak);
    }
    vec3 c;
    if (species < 0.5) c = mix(vec3(0.20, 0.36, 0.11), vec3(0.33, 0.42, 0.13), tint);      // liesciaste
    else if (species < 1.5) c = mix(vec3(0.10, 0.22, 0.13), vec3(0.15, 0.27, 0.13), tint); // iglaste
    else c = mix(vec3(0.22, 0.38, 0.12), vec3(0.36, 0.43, 0.14), tint);                   // krzewy
    float l = fract(sin(leaf * 12.9898 + tint * 78.233) * 43758.5453);
    return c * mix(0.82, 1.15, l);
}

// Oswietlenie lisci: PBR + swiatlo przechodzace przez liscie pod slonce (jak trawa).
// sunVisibility: cien (siatki: shadowFactor; impostory - tylko cien chmur, plaszczyzna lezy w koronie).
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

#if !defined(TREE_NO_PUSH) && defined(TREE_VERTEX) // shadery wierzcholkow (#define TREE_VERTEX)
TreeDraw treeDraw() { return TreeDraws(pc.draws).draws[uint(pc.params.w + 0.5) + uint(gl_InstanceIndex)]; }
TreeKind treeKind(uint kind) { return TreeKinds(pc.kinds).kinds[kind]; }

// Wierzcholek siatki drzewa d w chwili t (przestrzen renderowania): obrot, skala, wiatr.
vec3 treeVertex(vec3 position, vec4 wind, TreeDraw d, float t) {
    TreeKind k = treeKind(uint(d.info.y));
    vec3 local = treeRotate(position * d.pos.w, d.info.x);
    return d.pos.xyz + local + treeWind(wind, d.pos.xyz, local, k.size.z * d.pos.w, pc.params.x, pc.tile.xy + d.pos.xz, t);
}
// Ziarno ksztaltu lisci na karcie: faza galezi + drzewo.
float treeSeed(vec4 wind, TreeDraw d) { return wind.z * 7.0 + treeHash(d.pos.xyz); }
#endif
