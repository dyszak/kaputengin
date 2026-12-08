// Trawa: wspolne dla grass.vert (rysowanie), grass_velocity.vert (wektory ruchu TAA) i grass_shadow.vert (cienie).
// Wymaga: frame.glsl, terrain.glsl, GL_EXT_buffer_reference(_uvec2).
//
// Zdzblo (wg "Procedural Grass in Ghost of Tsushima", GDC 2022) to krzywa Beziera 3. stopnia: nasada P0, czubek P3
// (wysokosc + pochylenie "tilt" w kierunku "facing"), P1 nad nasada (zdzblo wychodzi z ziemi pionowo), P2
// odsuniety od prostej nasada-czubek o "bend" (luk). Ksztalt statyczny liczy grass_cull.comp (kepy, losowosc,
// uginanie przez obiekty), wiatr i kolysanie - tutaj, z czasu (te same zdzbla dla t i t - dt w wektorach ruchu).

struct Blade {
    vec4 root;   // xyz: nasada (przestrzen renderowania), w: wysokosc (m)
    vec4 shape;  // xy: kierunek pochylenia (xz, jednostkowy), z: tilt 0..1, w: bend
    vec4 look;   // x: szerokosc u nasady (m), y: losowa 0..1, z: kepa 0..1 (kolor), w: przygniecenie 0..1
    vec4 ground; // xy: pozycja w swiecie modulo okres (jak vTile terenu), z: normalna gruntu (packSnorm2x16 xz), w: -
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Blades { Blade blades[]; };

layout(push_constant) uniform Push {
    uvec2 blades; // adres bufora zdzbel
    uint base;    // pierwszy element poziomu szczegolowosci
    uint verts;   // wierzcholkow na zdzblo
    vec4 params;  // x: wiatr 0..1, y: zasieg trawy (m), z: kaskada cieni (grass_shadow.vert)
} pc;

Blade grassBlade() { return Blades(pc.blades).blades[pc.base + uint(gl_InstanceIndex)]; }

vec3 grassGroundNormal(Blade b) {
    vec2 xz = unpackSnorm2x16(floatBitsToUint(b.ground.z));
    return vec3(xz.x, sqrt(max(1.0 - dot(xz, xz), 0.0)), xz.y);
}

// Kierunek i sila wiatru: szum przesuwany z wiatrem (powiewy - fale na lace) + staly podmuch.
const vec2 kWindDir = vec2(0.8, 0.6);
float grassWind(vec2 tile, float t) {
    float gust = wnoise(tile - kWindDir * t * 5.0, 18.0) * 0.7 + wnoise(tile - kWindDir * t * 9.0, 6.0) * 0.3;
    return pc.params.x * (0.2 + 0.8 * smoothstep(0.25, 0.85, gust));
}

vec3 bezier(vec3 p0, vec3 p1, vec3 p2, vec3 p3, float u) {
    float v = 1.0 - u;
    return v * v * v * p0 + 3.0 * v * v * u * p1 + 3.0 * v * u * u * p2 + u * u * u * p3;
}
vec3 bezierTangent(vec3 p0, vec3 p1, vec3 p2, vec3 p3, float u) {
    float v = 1.0 - u;
    return 3.0 * v * v * (p1 - p0) + 6.0 * v * u * (p2 - p1) + 3.0 * u * u * (p3 - p2);
}

// Wierzcholek gl_VertexIndex zdzbla b w chwili t. Zdzblo: (segmenty - 1) czworokatow + trojkat na czubku;
// wierzcholkow = 6 * (segmenty - 1) + 3 (15, 9 lub 3). h = polozenie na zdzble 0..1 (0 = nasada),
// side = strona 0..1 (w poprzek), faceNormal = normalna plaszczyzny zdzbla (bez zaokraglenia).
vec3 grassVertex(Blade b, float t, out vec3 normal, out vec3 faceNormal, out float h, out float side) {
    vec3 root = b.root.xyz;
    float height = b.root.w;
    float hash = b.look.y;
    vec2 facing = b.shape.xy;
    float tilt = b.shape.z;
    float bend = b.shape.w;
    float pressed = b.look.w;

    // Wiatr: kieruje zdzbla z wiatrem, pochyla i wygina mocniej, gdy wieje (fale jasnosci na lace).
    float wind = grassWind(b.ground.xy, t) * (1.0 - pressed);
    facing = normalize(mix(facing, kWindDir, clamp(wind * 0.85, 0.0, 0.85)) + vec2(1e-4, 0.0));
    tilt = clamp(tilt + wind * 0.45, 0.0, 0.95);
    bend = bend + wind * 0.2;

    vec3 f3 = vec3(facing.x, 0.0, facing.y);
    vec3 across = vec3(-facing.y, 0.0, facing.x);
    vec3 p0 = root;
    vec3 p3 = root + f3 * (height * tilt) + vec3(0.0, height * sqrt(1.0 - tilt * tilt), 0.0);
    vec3 axis = p3 - p0;
    vec3 perp = normalize(cross(across, axis)); // w gore i do tylu (luk)
    vec3 p1 = root + vec3(0.0, height * 0.33 * (1.0 - 0.5 * tilt), 0.0);
    vec3 p2 = mix(p0, p3, 0.66) + perp * (bend * height);

    // Kolysanie: sinus z faza z losowej zdzbla i polozenia na zdzble (fala biegnie ku czubkowi).
    float amp = height * (0.025 + 0.06 * wind);
    float phase = hash * 6.2831853 + t * (1.7 + 1.5 * wind);
    p2 += f3 * (sin(phase - 0.7) * amp * 0.6);
    p3 += f3 * (sin(phase - 1.4) * amp) - vec3(0.0, abs(sin(phase - 1.4)) * amp * 0.3, 0.0);

    // Wierzcholek: polozenie na krzywej (gesciej ku czubkowi, gdzie zdzblo sie wygina) i strona.
    int segments = (int(pc.verts) - 3) / 6 + 1;
    int quadVerts = (segments - 1) * 6;
    int vi = gl_VertexIndex;
    float level;
    if (vi < quadVerts) {
        int q = vi / 6, k = vi - q * 6;
        const ivec2 corners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1), ivec2(0, 0), ivec2(1, 1), ivec2(0, 1));
        side = float(corners[k].x);
        level = float(q + corners[k].y);
    } else {
        int k = vi - quadVerts;
        side = k == 2 ? 0.5 : float(k);
        level = k == 2 ? float(segments) : float(segments - 1);
    }
    float s = level / float(segments);
    h = 1.0 - pow(1.0 - s, 1.35);

    vec3 center = bezier(p0, p1, p2, p3, h);
    vec3 tangent = normalize(bezierTangent(p0, p1, p2, p3, max(h, 0.02)));
    float width = b.look.x * (1.0 - h * h * 0.8) * (s >= 1.0 ? 0.0 : 1.0); // zweza sie ku czubkowi
    vec3 pos = center + across * ((side - 0.5) * width);

    faceNormal = normalize(cross(across, tangent));
    // Zaokraglenie: normalne odchylone na boki (zdzblo wyglada na wypukle bez dodatkowych wierzcholkow).
    normal = normalize(faceNormal + across * ((side - 0.5) * 1.2));

    // Zdzblo widziane z boku jest nitka: przesuwamy wierzcholki w poprzek kierunku patrzenia (pelniejsza laka,
    // mniej bardzo cienkich trojkatow).
    vec3 view = normalize(frame.cameraPos.xyz - center);
    float edgeOn = 1.0 - abs(dot(faceNormal, view));
    vec3 viewAcross = normalize(cross(view, tangent) + vec3(1e-5));
    viewAcross *= sign(dot(viewAcross, across) + 1e-5);
    pos += viewAcross * ((side - 0.5) * width * edgeOn * edgeOn * 0.5);
    return pos;
}
