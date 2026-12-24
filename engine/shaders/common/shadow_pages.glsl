// Strony wirtualnej mapy cieni w compute (1.12): ktore strony rysowane w tej klatce dotyka cien obiektu.
// Dolacz przed frame.glsl: #define KAPUT_SHADOW_PAGES_ACCESS (zapis flag stron). Wymaga: frame.glsl.
#ifndef KAPUT_SHADOW_PAGES_GLSL
#define KAPUT_SHADOW_PAGES_GLSL

bool shadowPagesActive() { return frame.shadowParams.x > 1.5; }
float shadowPageTexel(uint level) { return kaputPages.params.y * float(1u << level); }
vec2 shadowPagePoint(uint level, vec3 p) {
    KaputShadowLevel l = kaputPages.levels[level];
    return vec2(dot(l.x.xyz, p) + l.x.w, dot(l.y.xyz, p) + l.y.w);
}

// Strony okna (obciete do niego) pod kolem promienia radius tekseli wokol t; razem z obwodka strony. false = poza oknem.
bool shadowPageRect(vec2 t, float radius, out ivec4 rect) {
    float reach = radius + float(kShadowPageBorder);
    vec2 a = floor((t - reach) / float(kShadowPageContent)), b = floor((t + reach) / float(kShadowPageContent));
    rect = ivec4(max(a, vec2(0.0)), min(b, vec2(kShadowWindow - 1u)));
    return rect.x <= rect.z && rect.y <= rect.w;
}
// Bity kolumn a..b wiersza (64 bity).
uvec2 shadowRowMask(int a, int b) {
    uvec2 hi = uvec2(b >= 31 ? 0xFFFFFFFFu : (1u << uint(b + 1)) - 1u, b < 32 ? 0u : (b >= 63 ? 0xFFFFFFFFu : (1u << uint(b - 31)) - 1u));
    uvec2 lo = uvec2(a >= 32 ? 0xFFFFFFFFu : (1u << uint(a)) - 1u, a <= 32 ? 0u : (1u << uint(a - 32)) - 1u);
    return hi & ~lo;
}
bool shadowRectDrawn(uint level, ivec4 rect) {
    // Najpierw bloki 8 x 8 stron: jeden odczyt na poziom.
    ivec4 b = rect >> 3;
    uvec2 blocks = kaputPages.blocks[level];
    uint columns = ((1u << uint(b.z + 1)) - 1u) & ~((1u << uint(b.x)) - 1u);
    bool any8 = false;
    for (int y = b.y; y <= b.w; ++y) any8 = any8 || (((y < 4 ? blocks.x : blocks.y) >> uint((y & 3) * 8)) & columns) != 0u;
    if (!any8) return false;
    if (rect.w - rect.y > 24) return true; // duzy obiekt - zachowawczo
    uvec2 mask = shadowRowMask(rect.x, rect.z);
    for (int y = rect.y; y <= rect.w; ++y)
        if (any(notEqual(kaputPages.drawn[level * kShadowWindow + uint(y)] & mask, uvec2(0u)))) return true;
    return false;
}

// Poziomy (bity), w ktorych cien kuli (przestrzen renderowania) dotyka rysowanej strony. Obiekty mniejsze od teksela - bez.
// levels: maska poziomow, ktore w ogole wchodza w gre.
uint shadowPageLevels(vec3 c, float r, uint levels) {
    uint result = 0u;
    for (uint left = kaputPages.counters.w & levels; left != 0u; left &= left - 1u) {
        uint k = uint(findLSB(left));
        float radius = r / shadowPageTexel(k);
        if (radius < 0.5) break; // dalej tylko grubsze poziomy
        ivec4 rect;
        if (shadowPageRect(shadowPagePoint(k, c), radius, rect) && shadowRectDrawn(k, rect)) result |= 1u << k;
    }
    return result;
}

uint shadowPageLevels(vec3 c, float r) { return shadowPageLevels(c, r, 0xFFFFFFFFu); }

// Cien lasu w grubych stronach (1.12b): od poziomu kaputPages.prevCamera.w rzucaja go kolumny koron chunka (tree_cull.comp,
// etap 6), na drobniejszych - drzewa. Chunk bez kolumn (jeszcze niewypieczone) nie rzuca tam nic: tysiace jego drzew
// przepelnilyby liste instancji; po wypieczeniu strony sa rysowane od nowa. Wybor zalezy od poziomu strony, nie od kamery.
uint shadowForestLevel() { return uint(kaputPages.prevCamera.w); }
uint shadowTreeLevels(bool forestTree) { return forestTree ? (1u << shadowForestLevel()) - 1u : 0xFFFFFFFFu; }

// Kolo (teksele poziomu) naprawde dotyka strony (z obwodka), a nie tylko jej prostokata.
bool shadowCircleOnPage(vec2 t, float radius, ivec2 page) {
    vec2 lo = vec2(page) * float(kShadowPageContent) - float(kShadowPageBorder);
    vec2 d = t - clamp(t, lo, lo + float(kShadowPageSize));
    return dot(d, d) <= radius * radius;
}

uint shadowWindowSlot(uint level, ivec2 page) { return kaputShadowSlot(level, page + kaputPages.levels[level].origin.xy); }

void shadowPageFlag(uint slot, uint flags) {
    if ((kaputPages.table[slot] & flags) != flags) atomicOr(kaputPages.table[slot], flags);
}

// Rysowana strona (wzgledem okna)? Numer strony puli i miejsce w tablicy.
bool shadowPageDrawn(uint level, ivec2 page) {
    uvec2 row = kaputPages.drawn[level * kShadowWindow + uint(page.y)];
    return (((page.x < 32 ? row.x : row.y) >> uint(page.x & 31)) & 1u) != 0u;
}
uint shadowPhysicalPage(uint slot) { return (kaputPages.table[slot] & kShadowPageMask) - 1u; }

// Strony okna pod rzutem pudelka (srodek c, polowy h; przestrzen renderowania).
bool shadowBoxRect(uint level, vec3 c, vec3 h, out ivec4 rect) {
    KaputShadowLevel l = kaputPages.levels[level];
    vec2 t = shadowPagePoint(level, c);
    vec2 reach = vec2(dot(abs(l.x.xyz), h), dot(abs(l.y.xyz), h)) + float(kShadowPageBorder);
    rect = ivec4(max(floor((t - reach) / float(kShadowPageContent)), vec2(0.0)),
                 min(floor((t + reach) / float(kShadowPageContent)), vec2(kShadowWindow - 1u)));
    return rect.x <= rect.z && rect.y <= rect.w;
}

// Obiekt nie zmiescil sie na liscie: strona niepelna - w tej klatce czytany grubszy poziom, w nastepnej od nowa.
void shadowPageOverflow(uint slot) {
    shadowPageFlag(slot, kShadowPageHole | kShadowPageStale);
    atomicOr(kaputPages.state.y, 1u);
}

// Tresc stron pod kula przestala byc aktualna (np. obiekt przekroczyl swoj zasieg rysowania) - narysuje je nastepna klatka.
void shadowPagesInvalidate(vec3 c, float r, uint levels) {
    for (uint k = 0u; k < kaputPages.control.z; ++k) {
        ivec4 rect;
        if (((levels >> k) & 1u) == 0u || !shadowPageRect(shadowPagePoint(k, c), r / shadowPageTexel(k), rect)) continue;
        for (int y = rect.y; y <= rect.w; ++y)
            for (int x = rect.x; x <= rect.z; ++x) {
                uint slot = shadowWindowSlot(k, ivec2(x, y));
                if ((kaputPages.table[slot] & kShadowPageMask) != 0u) shadowPageFlag(slot, kShadowPageStale);
            }
    }
}

void shadowPagesInvalidate(vec3 c, float r) { shadowPagesInvalidate(c, r, 0xFFFFFFFFu); }

#endif
