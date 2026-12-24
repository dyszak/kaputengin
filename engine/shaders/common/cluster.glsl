// Wirtualna geometria (ROADMAP 1.7): zasoby klastrowe na GPU - uklad = geometry::ClusterMesh (std430),
// pula wszystkich zasobow z indeksami juz przesunietymi na globalne (ClusterRenderer::rebuildPool).
// Wymaga: GL_EXT_buffer_reference(_uvec2).

struct MeshCluster {
    vec4 bounds;       // sfera do odrzucania (uklad siatki)
    vec4 lodSphere;    // sfera bledu klastra
    vec4 parentSphere; // sfera bledu rodzica
    float lodError;
    float parentError;
    uint vertexOffset;   // w ClusterVertexIndices
    uint triangleOffset; // bajt w ClusterTriangles
    uint vertexCount;
    uint triangleCount;
    uint group;
    int refined;
    vec4 cone;           // xyz os, w cos odciecia
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer MeshClusters { MeshCluster clusters[]; };

struct ClusterGroup {
    vec4 sphere;
    float error;
    uint clusterOffset;
    uint clusterCount;
    int depth;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ClusterGroups { ClusterGroup groups[]; };

struct ClusterNode {
    vec4 sphere;
    float error;
    int group;
    uint childOffset;
    uint childCount;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ClusterNodes { ClusterNode nodes[]; };

// Wierzcholek puli: a = (pozycja, uv.x), b = (normalna, uv.y), c = dane dodatkowe (drzewa: TreeVertex::wind).
struct ClusterVertex {
    vec4 a;
    vec4 b;
    vec4 c;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ClusterVertices { ClusterVertex v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer ClusterVertexIndices { uint idx[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer ClusterTriangles { uint bytes[]; };

// Zasob: korzenie BVH grup (nodes[rootNode .. rootNode + levelCount)), sfera calej siatki, flagi.
struct ClusterAsset {
    vec4 bounds;
    uint rootNode;
    uint levelCount;
    uint flags;  // 1 = odrzucanie stozkiem normalnych (siatki jednostronne), 2 = liscie (grubsze ciecie w cieniach)
    uint voxels; // 1.10: woksele zasobu - pierwszy poziom w puli | liczba poziomow << 24 (0 = brak)
    vec4 extra;  // x = wysokosc drzewa dla wiatru (clusterWindBounds), 0 = bez danych wiatru
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ClusterAssets { ClusterAsset assets[]; };

// Instancja (przestrzen renderowania, co klatke z CPU): pozycja + skala, obrot (kwaternion xyzw),
// x = zasob, params = dane materialu (drzewa: gatunek, odcien, ziarno).
struct ClusterInstance {
    vec4 posScale;
    vec4 rotation;
    uvec4 info;
    vec4 params;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ClusterInstances { ClusterInstance inst[]; };

vec3 clusterRotate(vec4 q, vec3 v) {
    vec3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}
// info.x: zasob (21 bitow) + flagi; info.yzw: skala w osiach (bity float); posScale.w: najwieksza skala.
const uint kClusterMeshMask = 0x001FFFFFu, kClusterInstanceFineShadow = 0x00200000u, kClusterInstanceWind = 0x00400000u, kClusterInstanceMoving = 0x00800000u,
           kClusterInstanceSmallCull = 0x40000000u, kClusterInstanceHidden = 0x80000000u;
uint clusterMesh(ClusterInstance i) { return i.info.x & kClusterMeshMask; }
// 1.8c: instancja ruszyla sie od poprzedniej klatki - poprzednia transformacja w ClusterPrevInstances (wektory ruchu).
bool clusterMoving(ClusterInstance i) { return (i.info.x & kClusterInstanceMoving) != 0u; }
// 1.12b: cien tylko w drobnych stronach - w grubych rzucaja go kolumny koron chunka (shadowTreeLevels).
bool clusterFineShadow(ClusterInstance i) { return (i.info.x & kClusterInstanceFineShadow) != 0u; }
// 1.9c: drzewo na wietrze (common/cluster_wind.glsl) - wierzcholki z TreeVertex::wind w ClusterVertex::c.
bool clusterWindInstance(ClusterInstance i) { return (i.info.x & kClusterInstanceWind) != 0u; }
// Bity 24..29: przebieg materialu uzytkownika (1..63, MeshRenderer), 0 = wbudowany (clusterShade).
uint clusterMaterial(ClusterInstance i) { return (i.info.x >> 24) & 63u; }
// Przebiegi po kaflach (cluster_resolve.vert): bit maski kafla. Materialy - bity 0..30, wektory ruchu - bit 31.
const uint kClusterVelocityPass = 64u;
uint clusterMaterialBit(uint material) { return 1u << (material % 31u); }
uint clusterPassBit(uint pass) { return pass == kClusterVelocityPass ? 0x80000000u : clusterMaterialBit(pass); }

// Dodatkowe dane instancji (bufor za instancjami): poprzednia transformacja (ta sama przestrzen renderowania co
// biezaca; wektory ruchu) i blok parametrow materialu tylko dla tej instancji (1.8d).
struct ClusterInstanceExtra {
    vec4 prevPosition; // xyz; w: blok parametrow (bity uint; 0 = parametry materialu, n = blok n - 1)
    vec4 prevRotation;
    vec4 prevScale;    // xyz
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ClusterInstanceExtras { ClusterInstanceExtra inst[]; };
const uint kClusterParamBlockSize = 256u; // bajty na blok parametrow (MeshRenderer)
uint clusterParamBlock(ClusterInstanceExtra e) { return floatBitsToUint(e.prevPosition.w); }
vec3 clusterScale(ClusterInstance i) { return uintBitsToFloat(i.info.yzw); }
// Niejednorodna skala: blad w ukladzie siatki razy (max / min skali) ogranicza blad na ekranie z gory.
float clusterAnisotropy(ClusterInstance i) {
    vec3 s = clusterScale(i);
    return i.posScale.w / min(s.x, min(s.y, s.z));
}
vec3 clusterToWorld(ClusterInstance i, vec3 p) { return i.posScale.xyz + clusterRotate(i.rotation, p * clusterScale(i)); }
vec3 clusterNormalToWorld(ClusterInstance i, vec3 n) { return clusterRotate(i.rotation, n / clusterScale(i)); }
vec3 clusterToLocal(ClusterInstance i, vec3 p) {
    return clusterRotate(vec4(-i.rotation.xyz, i.rotation.w), p - i.posScale.xyz) / clusterScale(i);
}

const float kClusterTerminalError = 3.0e38;

// Jak geometry::clusterProjectedError (uklad siatki, kamera w ukladzie siatki).
float clusterProjectedError(vec4 sphere, float error, vec3 camera, float proj, float znear) {
    if (error >= kClusterTerminalError) return kClusterTerminalError;
    float d = length(sphere.xyz - camera) - sphere.w;
    return error / max(d, znear) * (proj * 0.5);
}

uint clusterTriangleByte(ClusterTriangles t, uint offset) { return (t.bytes[offset >> 2] >> ((offset & 3u) * 8u)) & 0xFFu; }

// Adres (lo, hi) + przesuniecie w bajtach, z przeniesieniem.
uvec2 clusterAddressOffsetEarly(uvec2 a, uint bytes) {
    uint lo = a.x + bytes;
    return uvec2(lo, a.y + (lo < a.x ? 1u : 0u));
}

uint clusterHash(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}

// Wpis listy rysowania: x = instancja, y = klaster. Kolejki wezlow: bit kClusterNoView w x - instancja rysowana
// wokselami (1.10), trojkaty tylko do cieni.
const uint kClusterInstanceMask = 0x0FFFFFFFu, kClusterNoView = 0x10000000u;
// 1.12: galaz hierarchii potrzebna tylko kadrowi (cieniom wystarcza grubsza) - razem z kClusterNoView kadr i cienie maja
// osobne powody zejscia nizej.
const uint kClusterNoShadow = 0x20000000u;
// Wpis listy cieni ze stronami (cluster_page.vert): klaster (21 bitow) | strona puli << 21.
const uint kClusterPageShift = 21u, kClusterPageClusterMask = 0x1FFFFFu;
const uint kClusterListMain = 0u, kClusterListShadow = 1u, kClusterListSecond = 5u, kClusterListOccluded = 6u;
const uint kClusterShadowBackCommand = 6u; // polecenie drugiej polowy listy kaskady k: 6 + k
const uint kClusterSoftwareRow = 512u;     // grupy rastra programowego w wierszu dispatchu (limit 65535 na os)
const uint kClusterSoftwareCommand = 10u;  // raster programowy (1.7d): klastry w drugiej polowie listy kadru

// Stan wyboru (ClusterRenderer): polecenia rysowania, naglowki kolejek (dispatch posredni), listy.
const uint kClusterStages = 24u;
layout(buffer_reference, std430, buffer_reference_align = 16) buffer ClusterState {
    uvec4 commands[11];            // VkDrawIndirectCommand: 0 kadr (raster sprzetowy, 1. polowa listy kadru), 1-4
                                   // kaskady cieni (strona slonca), 5 kadr po przebiegu 2 Hi-Z, 6-9 kaskady cieni
                                   // (strona cienia), 10 = dispatch rastra programowego {grupy w wierszu,
                                   // wiersze, 1, liczba klastrow} (2. polowa listy kadru)
    uvec4 queues[kClusterStages];  // {grupy X, 1, 1, liczba}: wezly BVH etapu
    uvec4 occluded;                // {grupy X, 1, 1, liczba}: klastry zasloniete w przebiegu 1
    uvec4 counters;                // x klastry rysowane, y trojkaty, z zasloniete po przebiegu 2, w odwiedzone wezly
    uvec4 counters2;               // x instancje w kadrze/cieniach, y klastry w cieniach, z trojkaty w kaskadach,
                                   // w klastry rastra programowego
    uvec4 generated;               // {grupy X, 1, 1, liczba}: instancje generowane na GPU (1.9b)
    uvec4 generatedInfo;           // x: indeks pierwszej, y: pojemnosc, z: przepelnienia (kClusterOverflow*)
    uvec4 voxelDispatch;           // 1.10: {grupy X, grupy Y, 1, zarezerwowane wpisy} - grupa = 2 wpisy po 32 piksele
    uvec4 voxelInfo;               // x: pojemnosc listy wpisow, y: prog (rozmiar woksela, ulamek wysokosci ekranu,
                                   // bity float), z: 0 = wylaczone, inaczej 1 + najdrobniejszy poziom wokseli
                                   // | najdrobniejszy dla odslonietych << 8 | ile oktantow odslonietych << 16 (1.10c),
                                   // w: instancje rysowane wokselami
    uvec4 voxelPool;               // xy: adres puli wokseli (VoxelPool), z: liczba wpisow (koniec udanych), w: pierwszy
                                   // element items listy wpisow (wpis = 2 elementy)
    uvec4 proxyInfo;               // 1.11: xy adres listy chunkow dalekiego lasu (ForestProxyChunks), z: wezly w kadrze,
                                   // w: ich wpisy (promienie / 32)
    uvec2 items[];                 // [0,Q) [Q,2Q) kolejki; potem kadr (D), cienie (4 x S), przebieg 2 (D), zasloniete (O),
                                   // wpisy wokseli (2 x V)
};

// Przepelnione listy w klatce (bity generatedInfo.z; ClusterRenderStats::overflow - diagnostyka migania).
const uint kClusterOverflowQueue = 1u, kClusterOverflowView = 2u, kClusterOverflowShadow = 4u, kClusterOverflowOccluded = 8u,
           kClusterOverflowVoxels = 32u;

// Woksele dla daleka (1.10, geometry::VoxelMesh): pula wszystkich zasobow (ClusterRenderer::rebuildPool) - naglowek
// z przesunieciami sekcji, poziomy (przesuniecia juz globalne), siatki cegielek, cegielki 4^3, woksele.
struct VoxelLevel {
    vec4 origin;      // xyz: naroznik siatki (uklad siatki zasobu), w: rozmiar woksela
    uvec4 dims;       // xyz: cegielki w osiach, w: ciasne pudelko obecnych wokseli - poczatek (x | y << 10 | z << 20)
    uint gridOffset;  // indeks w siatce (VoxelGrid)
    uint brickOffset; // pierwsza cegielka poziomu
    uint brickCount;
    uint occupiedEnd; // koniec ciasnego pudelka (jak dims.w)
};
vec3 voxelUnpack(uint v) { return vec3(uvec3(v & 1023u, (v >> 10) & 1023u, v >> 20)); }
vec3 voxelBoxLo(VoxelLevel l) { return voxelUnpack(l.dims.w); } // w wokselach poziomu
vec3 voxelBoxHi(VoxelLevel l) { return voxelUnpack(l.occupiedEnd); }
struct VoxelBrick {
    uint maskLo, maskHi; // obecne woksele (bit = x + 4y + 16z)
    uint dataOffset;     // pierwszy woksel (kolejno obecne)
    uint position;       // x | y << 10 | z << 20 (cegielki)
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer VoxelPool {
    uvec4 sections; // bajty od poczatku puli: x siatka, y cegielki, z woksele, w liczba poziomow
    VoxelLevel levels[];
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer VoxelBricks { VoxelBrick bricks[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer VoxelData { uint voxels[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer VoxelGrid { uint cells[]; };
const uint kVoxelEmpty = 0xFFFFFFFFu;  // pusta komorka siatki cegielek
const uint kVoxelEntryPixels = 32u;    // piksele prostokata instancji na wpis (osnowa; grupa cluster_voxel.comp = 2 wpisy):
                                       // maly prostokat (drzewo ~20-40 px) nie zostawia polowy grupy bezczynnej
VoxelGrid voxelGrid(uvec2 pool) { return VoxelGrid(clusterAddressOffsetEarly(pool, VoxelPool(pool).sections.x)); }
VoxelBricks voxelBricks(uvec2 pool) { return VoxelBricks(clusterAddressOffsetEarly(pool, VoxelPool(pool).sections.y)); }
VoxelData voxelData(uvec2 pool) { return VoxelData(clusterAddressOffsetEarly(pool, VoxelPool(pool).sections.z)); }
// Woksel (geometry::encodeVoxel): normalna oktaedrycznie 2 x 8 bitow, krycie 8, AO 4, powierzchnia 4 (15 = bez drzew).
vec3 voxelNormal(uint bits) {
    vec2 e = vec2(float(bits & 255u), float((bits >> 8) & 255u)) / 255.0 * 2.0 - 1.0;
    vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}
float voxelOpacity(uint bits) { return float((bits >> 16) & 255u) / 255.0; }
float voxelAo(uint bits) { return float((bits >> 24) & 15u) / 15.0; }
uint voxelSurface(uint bits) { return bits >> 28; }
// Numer woksela w danych cegielki (bit obecny w masce).
uint voxelDataIndex(VoxelBrick b, uint bit) {
    uint below = bit < 32u ? bitCount(b.maskLo & ((1u << bit) - 1u))
                           : bitCount(b.maskLo) + bitCount(b.maskHi & ((1u << (bit - 32u)) - 1u));
    return b.dataOffset + below;
}
bool voxelPresent(VoxelBrick b, uint bit) { return ((bit < 32u ? b.maskLo >> bit : b.maskHi >> (bit - 32u)) & 1u) != 0u; }

// Promien przez poziom wokseli instancji (cluster_voxel.comp, odtworzenie piksela - te same dane, ten sam wynik;
// referencja CPU: geometry::voxelRaycast). Swiat: cam + dir * t; siatka (jednostka = woksel): g0 + gd * t. DDA po
// cegielkach (puste pomijane w calosci), w cegielce DDA po komorkach; obecny woksel = pelna komorka (wypiekanie
// zostawia woksel z prawdopodobienstwem rownym kryciu - wzor usrednia TAA), tylko maski - bez odczytu danych.
bool voxelMarchBrick(VoxelBrick brick, vec3 o, vec3 gd, vec3 inv, float tEnter, float tExit, out float tHit,
                     out uint hitBit) {
    ivec3 cell = clamp(ivec3(floor(o + gd * tEnter)), ivec3(0), ivec3(3));
    ivec3 stp = ivec3(sign(gd));
    vec3 tNext = (vec3(cell) + vec3(greaterThan(gd, vec3(0.0))) - o) * inv;
    vec3 tDelta = abs(inv);
    float t = tEnter;
    for (int it = 0; it < 10; ++it) {
        uint bit = uint(cell.x + 4 * cell.y + 16 * cell.z);
        if (voxelPresent(brick, bit)) {
            tHit = t;
            hitBit = bit;
            return true;
        }
        t = min(min(tNext.x, tNext.y), tNext.z);
        if (t >= tExit) break;
        if (tNext.x <= tNext.y && tNext.x <= tNext.z) {
            cell.x += stp.x;
            tNext.x += tDelta.x;
        } else if (tNext.y <= tNext.z) {
            cell.y += stp.y;
            tNext.y += tDelta.y;
        } else {
            cell.z += stp.z;
            tNext.z += tDelta.z;
        }
        if (any(lessThan(cell, ivec3(0))) || any(greaterThan(cell, ivec3(3)))) break;
    }
    return false;
}
// tNear: wejscie w siatke poziomu (do wczesnego odrzucenia wg bufora widocznosci).
bool voxelRayBox(VoxelLevel level, ClusterInstance inst, vec3 cam, vec3 dir, out vec3 g0, out vec3 gd, out vec3 inv,
                 out float t0, out float t1) {
    float vs = level.origin.w;
    g0 = (clusterToLocal(inst, cam) - level.origin.xyz) / vs;
    gd = clusterRotate(vec4(-inst.rotation.xyz, inst.rotation.w), dir) / clusterScale(inst) / vs;
    inv = 1.0 / mix(gd, vec3(1e-20), equal(gd, vec3(0.0)));
    vec3 ta = (voxelBoxLo(level) - g0) * inv, tb = (voxelBoxHi(level) - g0) * inv;
    vec3 tmin = min(ta, tb), tmax = max(ta, tb);
    t0 = max(max(tmin.x, tmin.y), max(tmin.z, 0.0));
    t1 = min(min(tmax.x, tmax.y), tmax.z);
    return t1 > t0;
}
bool voxelMarch(uvec2 poolAddr, ClusterInstance inst, uint levelIndex, vec3 cam, vec3 dir, out float tHit,
                out uint brickIndex, out uint hitBit) {
    VoxelLevel level = VoxelPool(poolAddr).levels[levelIndex];
    vec3 g0, gd, inv;
    float t0, t1;
    tHit = 0.0;
    brickIndex = 0u;
    hitBit = 0u;
    if (!voxelRayBox(level, inst, cam, dir, g0, gd, inv, t0, t1)) return false;
    ivec3 dims = ivec3(level.dims.xyz);
    vec3 b0 = g0 * 0.25, invB = inv * 4.0;
    ivec3 bc = clamp(ivec3(floor(b0 + gd * 0.25 * t0)), ivec3(0), dims - 1);
    ivec3 stp = ivec3(sign(gd));
    vec3 tNext = (vec3(bc) + vec3(greaterThan(gd, vec3(0.0))) - b0) * invB;
    vec3 tDelta = abs(invB);
    VoxelGrid grid = voxelGrid(poolAddr);
    VoxelBricks bricks = voxelBricks(poolAddr);
    float tEnter = t0;
    for (int it = 0; it < 96; ++it) {
        float tExit = min(min(min(tNext.x, tNext.y), tNext.z), t1);
        uint cell = grid.cells[level.gridOffset + uint(bc.x + dims.x * (bc.y + dims.y * bc.z))];
        if (cell != kVoxelEmpty) {
            uint bi = level.brickOffset + cell;
            if (voxelMarchBrick(bricks.bricks[bi], g0 - vec3(bc * 4), gd, inv, tEnter, tExit, tHit, hitBit)) {
                brickIndex = bi;
                return true;
            }
        }
        if (tExit >= t1) break;
        if (tNext.x <= tNext.y && tNext.x <= tNext.z) {
            bc.x += stp.x;
            tNext.x += tDelta.x;
        } else if (tNext.y <= tNext.z) {
            bc.y += stp.y;
            tNext.y += tDelta.y;
        } else {
            bc.z += stp.z;
            tNext.z += tDelta.z;
        }
        if (any(lessThan(bc, ivec3(0))) || any(greaterThanEqual(bc, dims))) break;
        tEnter = tExit;
    }
    return false;
}


// Kolory podgladu rastra (tryb 3; 5 bitow na kanal jak w clusterShade): programowy - czerwony, sprzetowy - niebieski.
const uint kClusterDebugSoftware = 31u | (6u << 5) | (4u << 10), kClusterDebugHardware = 4u | (12u << 5) | (31u << 10);

// Dane materialu wierzcholka/piksela: x gatunek, y odcien, z ziarno lisci, w kolor podgladu (mode: 1 hash klastra,
// 2 poziom hierarchii, 3 raster - tu sprzetowy, programowy nadpisuje cluster_resolve).
vec4 clusterInfo(ClusterInstance inst, uint clusterIndex, MeshCluster cl, vec4 extra, float mode, ClusterGroups groups) {
    uint key = mode > 1.5 ? uint(groups.groups[cl.group].depth) * 0x9E3779B9u : clusterIndex;
    uint debug = abs(mode - 3.0) < 0.5 ? kClusterDebugHardware : clusterHash(key) & 0xFFFFu;
    return vec4(inst.params.x, inst.params.y, extra.z * 7.0 + inst.params.z, float(debug));
}

// Bufor widocznosci (1.7c): piksel = 64 bity, hi = glebia reverse-Z (bity float), lo = ((wpis listy kadru + 1) << 7)
// | trojkat; 0 = pusty. Zapis atomicMax (cluster_vis.frag; potem tez raster programowy), odczyt jako uvec2 (lo, hi).
layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer ClusterVisRead { uvec2 px[]; };
const uint kClusterVisTriangleBits = 7u;
uint clusterVisId(uint item, uint tri) { return ((item + 1u) << kClusterVisTriangleBits) | tri; }
// 1.10: piksel woksela (cluster_voxel.comp) - bit 31 | (wpis + 1); woksel odtwarza ponowny marsz promienia.
const uint kClusterVisVoxel = 0x80000000u;
uint clusterVisVoxelId(uint entry) { return kClusterVisVoxel | (entry + 1u); }
bool clusterVisIsVoxel(uint lo) { return (lo & kClusterVisVoxel) != 0u; }
// Kolor podgladu wokseli (tryby 1-4): pomaranczowy.
const uint kClusterDebugVoxel = 31u | (18u << 5) | (3u << 10);

// Podglad 5 (overdraw): licznik rasteryzowanych fragmentow na piksel - zaraz za buforem widocznosci (uint).
layout(buffer_reference, std430, buffer_reference_align = 4) buffer ClusterOverdraw { uint count[]; };
uvec2 clusterAddressOffset(uvec2 a, uint bytes) { return clusterAddressOffsetEarly(a, bytes); }
const float kClusterDebugTriangles = 4.0, kClusterDebugOverdraw = 5.0;
bool clusterDebugMode(float mode, float m) { return abs(mode - m) < 0.5; }
// Kolor podgladu trojkata (5 bitow na kanal).
uint clusterTriangleDebug(uint cluster, uint tri) { return clusterHash(cluster * 128u + tri + 0x51ED27u) & 0xFFFFu; }
// Mapa ciepla overdraw: 1 niebieski, 2-3 zielony, 4-7 zolty, 8+ czerwony (5 bitow na kanal).
uint clusterOverdrawDebug(uint count) {
    float t = clamp(log2(max(float(count), 1.0)) / 3.0, 0.0, 1.0);
    vec3 c = t < 0.5 ? mix(vec3(0.1, 0.2, 1.0), vec3(0.1, 1.0, 0.2), t * 2.0)
                     : mix(vec3(1.0, 1.0, 0.1), vec3(1.0, 0.1, 0.05), t * 2.0 - 1.0);
    uvec3 q = uvec3(round(c * 31.0));
    return q.r | (q.g << 5) | (q.b << 10);
}

// Kafle 16 x 16 z klastrami (cluster_classify.comp -> cluster_resolve): polecenie rysowania + lista kafli.
const uint kClusterTileSize = 16u;
layout(buffer_reference, std430, buffer_reference_align = 16) buffer ClusterTiles {
    uvec4 command; // VkDrawIndirectCommand {6, liczba kafli, 0, 0}
    uint tiles[];  // x | y << 16; za nimi (clusterTileMasks) maski materialow kafli
};
layout(buffer_reference, std430, buffer_reference_align = 4) buffer ClusterTileMasks { uint mask[]; };
// Maski materialow (clusterMaterialBit) wpisow listy kafli: zaraz za tiles[capacity], capacity = kafle ekranu.
ClusterTileMasks clusterTileMasks(uvec2 tiles, uvec2 size) {
    uvec2 count = (size + kClusterTileSize - 1u) / kClusterTileSize;
    return ClusterTileMasks(clusterAddressOffset(tiles, 16u + count.x * count.y * 4u));
}

// Daleki las bez instancji (1.11, world/ForestProxy.h, forest_proxy_bake.comp): kolumny korony chunka 256 m. Wezel =
// 16 x 16 kolumn po 2 / 4 / 8 m (poziomy 0-2: wezly 0-63, 64-79, 80-83), strona = 256 kolumn. Wezly w kadrze ida na
// liste wpisow wokseli (tree_cull.comp): items[2e].x = kForestProxyEntry | chunk << 7 | wezel - ten sam marsz do
// bufora widocznosci (cluster_voxel.comp) i odtworzenie piksela (cluster_pixel.glsl).
const uint kForestProxyNodes = 84u, kForestProxyEntry = 0x80000000u;
struct ForestProxyNode {
    float base;  // m od naroznika chunka; [base, base + range] - ciasny zakres kolumn
    float range;
    uint page;   // strona + 1, 0 = pusty
    uint pad;
};
layout(buffer_reference, std430, buffer_reference_align = 16) buffer ForestProxyData {
    ForestProxyNode nodes[kForestProxyNodes];
    uint columns[]; // world::encodeForestColumn
};
struct ForestProxyChunk {
    vec4 offset; // xyz: naroznik chunka (przestrzen renderowania), w: najdrobniejszy poziom w buforze (3 = brak)
    uvec2 data;  // ForestProxyData
    ivec2 coord;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer ForestProxyChunks { ForestProxyChunk chunks[]; };

// Wezly w stronach cieni (1.12b): items = (chunk << 7 | wezel, strona puli); draw = VkDrawIndirectCommand.
layout(buffer_reference, std430, buffer_reference_align = 16) buffer ForestPageList {
    uvec4 draw;
    uvec2 items[];
};

void forestProxyNodeCell(uint node, out uint level, out uvec2 cell) {
    level = node < 64u ? 0u : node < 80u ? 1u : 2u;
    uint i = node - (level == 0u ? 0u : level == 1u ? 64u : 80u), side = 3u - level;
    cell = uvec2(i & ((1u << side) - 1u), i >> side);
}

struct ForestProxyHit {
    float t;      // cam + dir * t
    uint bits;    // kolumna
    uint hash;    // skrot kolumny i warstwy (kolor)
    float height; // m nad podstawa wezla
    vec2 side;    // normalna sciany kolumny (xz), 0 = trafienie z gory / z dolu
};
// Poczatek korony (ulamek wysokosci drzewa; TreeGeometry.cpp: crownBase) - kolumna z pniem nizej to kora.
const float kForestCrownBase[8] = float[8](0.29, 0.34, 0.37, 0.6, 0.13, 0.0, 0.0, 1.0);
float forestCrownBottom(uint bits, float bottom, float top) {
    return (bits >> 31) != 0u ? mix(bottom, top, kForestCrownBase[(bits >> 24) & 7u]) : bottom;
}
// Porowatosc korony z boku: warstwa kolumny (wysokosc = szerokosc kolumny, liczona od gory) jest pelna z
// prawdopodobienstwem 1 - exp(-gestosc * szerokosc); warstwa na wierzchu zawsze (krycie z gory jest w obecnosci kolumn).
const float kForestSideDensity = 0.8; // 1/m
bool forestProxyBox(ForestProxyChunk ch, uint node, ForestProxyNode n, vec3 cam, vec3 dir, out vec3 o, out vec3 inv,
                    out float t0, out float t1, out vec2 side) {
    uint level;
    uvec2 cell;
    forestProxyNodeCell(node, level, cell);
    float size = 32.0 * float(1u << level);
    o = cam - ch.offset.xyz - vec3(float(cell.x) * size, n.base, float(cell.y) * size);
    inv = 1.0 / mix(dir, vec3(1e-20), equal(dir, vec3(0.0)));
    vec3 ta = -o * inv, tb = (vec3(size, n.range, size) - o) * inv;
    vec3 tmin = min(ta, tb), tmax = max(ta, tb);
    t0 = max(max(tmin.x, tmin.z), max(tmin.y, 0.0));
    t1 = min(min(tmax.x, tmax.z), tmax.y);
    side = t0 <= max(tmin.y, 0.0) ? vec2(0.0) : tmin.x > tmin.z ? vec2(-sign(dir.x), 0.0) : vec2(0.0, -sign(dir.z));
    return t1 > t0;
}
bool forestProxyMarch(ForestProxyChunk ch, uint node, vec3 cam, vec3 dir, out ForestProxyHit hit) {
    hit = ForestProxyHit(0.0, 0u, 0u, 0.0, vec2(0.0));
    ForestProxyData data = ForestProxyData(ch.data);
    ForestProxyNode n = data.nodes[node];
    if (n.page == 0u) return false;
    vec3 o, inv;
    float t, t1;
    vec2 side;
    if (!forestProxyBox(ch, node, n, cam, dir, o, inv, t, t1, side)) return false;
    uint level;
    uvec2 cell;
    forestProxyNodeCell(node, level, cell);
    float width = 2.0 * float(1u << level);
    float fill = 1.0 - exp(-kForestSideDensity * width);
    ivec2 col = clamp(ivec2(floor((o.xz + dir.xz * t) / width)), ivec2(0), ivec2(15));
    ivec2 stp = ivec2(sign(dir.xz));
    vec2 tNext = ((vec2(col) + vec2(greaterThan(dir.xz, vec2(0.0)))) * width - o.xz) * inv.xz;
    vec2 tDelta = abs(inv.xz) * width;
    uvec2 world = uvec2(ch.coord * int(128u >> level)) + cell * 16u; // kolumna swiata (skrot)
    uint first = (n.page - 1u) * 256u;
    for (int it = 0; it < 32; ++it) {
        float te = min(min(tNext.x, tNext.y), t1);
        uint bits = data.columns[first + uint(col.x + 16 * col.y)];
        uint thickness = (bits >> 8) & 63u;
        if (thickness != 0u) {
            float top = float(bits & 255u) / 255.0 * n.range;
            float bottom = max(top - float(thickness) / 63.0 * n.range, 0.0);
            float ya = o.y + dir.y * t, yb = o.y + dir.y * te;
            if (min(ya, yb) <= top && max(ya, yb) >= bottom) {
                float th = t;
                vec2 face = side;
                if (ya > top) { th = (top - o.y) * inv.y; face = vec2(0.0); }
                else if (ya < bottom) { th = (bottom - o.y) * inv.y; face = vec2(0.0); }
                float y = clamp(o.y + dir.y * th, bottom, top);
                float trunkTop = (bits >> 31) != 0u ? forestCrownBottom(bits, bottom, top) : bottom;
                uint key = (world.x + uint(col.x)) * 0x8DA6B343u ^ (world.y + uint(col.y)) * 0xD8163841u;
                int s = ya > top ? 0 : int((top - y) / width);
                for (int k = 0; k < 8; ++k) {
                    uint h = clusterHash(key ^ uint(s) * 0x9E3779B9u);
                    if (s <= 0 || y < trunkTop || float(h & 0xFFFFu) < fill * 65536.0) {
                        hit = ForestProxyHit(th, bits, h, y, face);
                        return true;
                    }
                    // Nastepna warstwa na drodze promienia w tej kolumnie.
                    if (dir.y == 0.0) break;
                    y = top - float(dir.y < 0.0 ? s + 1 : s) * width;
                    s += dir.y < 0.0 ? 1 : -1;
                    th = (y - o.y) * inv.y;
                    if (th >= te || y < bottom) break;
                    face = vec2(0.0);
                }
            }
        }
        if (te >= t1) break;
        t = te;
        if (tNext.x <= tNext.y) {
            col.x += stp.x;
            tNext.x += tDelta.x;
            side = vec2(-float(stp.x), 0.0);
        } else {
            col.y += stp.y;
            tNext.y += tDelta.y;
            side = vec2(0.0, -float(stp.y));
        }
        if (any(lessThan(col, ivec2(0))) || any(greaterThan(col, ivec2(15)))) break;
    }
    return false;
}

// Powierzchnia trafienia: normalna i AO jak w wokselach drzew (elipsoida korony), extra.w = powierzchnia + AO * 0.9.
struct ForestProxySurface {
    vec3 normal;
    float surface; // 0 kora, 3 liscie, 4 igly (TreeSurface)
    float ao;
    float species; // ClusterInstance::params.x
    float tint;
    vec2 uv;
};
const float kForestProxyAo = 0.85; // promien wchodzi w korone wokseli glebiej niz na powierzchnie kolumny
ForestProxySurface forestProxySurface(ForestProxyHit hit, float range) {
    float top = float(hit.bits & 255u) / 255.0 * range;
    float bottom = max(top - float((hit.bits >> 8) & 63u) / 63.0 * range, 0.0);
    float crown = forestCrownBottom(hit.bits, bottom, top);
    uint type = (hit.bits >> 24) & 7u;
    ForestProxySurface s;
    s.species = 3.0 + float(type);
    s.tint = float((hit.bits >> 27) & 15u) / 15.0;
    s.uv = vec2((float(hit.hash >> 26) + 0.5) / 64.0, 0.5);
    vec2 nxz = vec2(float((hit.bits >> 14) & 31u), float((hit.bits >> 19) & 31u)) / 15.0 - 1.0;
    float rho2 = min(dot(nxz, nxz), 1.0);
    if (type == 7u || ((hit.bits >> 31) != 0u && hit.height < crown)) { // martwe drzewo, pien
        s.surface = 0.0;
        s.ao = type == 7u ? 0.8 : 0.5;
        s.normal = normalize(vec3(hit.side.x, dot(hit.side, hit.side) > 0.5 ? 0.0 : 1.0, hit.side.y));
        return s;
    }
    float u = clamp(2.0 * (hit.height - crown) / max(top - crown, 0.1) - 1.0, -1.0, 1.0); // -1 dol korony, 1 gora
    float ny = sqrt(1.0 - rho2);
    s.normal = normalize(vec3(nxz.x, ny * u, nxz.y) + vec3(hit.side.x, 0.0, hit.side.y) * ny * sqrt(1.0 - u * u) + vec3(0.0, 1e-4, 0.0));
    s.surface = type == 3u || type == 4u ? 4.0 : 3.0;
    s.ao = kForestProxyAo * (0.3 + 0.7 * (rho2 + (1.0 - rho2) * u * u));
    return s;
}
