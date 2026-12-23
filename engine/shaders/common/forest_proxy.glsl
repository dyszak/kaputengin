// Daleki las bez instancji (ROADMAP 1.11) - regula wyboru i maska wezlow, jak world/ForestProxy.h (test CPU: kazde
// miejsce ma dokladnie jedna postac). Format danych i marsz promienia: common/cluster.glsl.
// Wymaga: cluster.glsl.

const uint kForestProxyLevels = 3u;

// rule: x = od tej odleglosci wystarcza kolumna 2 m, y = min(zasieg cieni, zasieg drzew), z = zasieg drzew (m).
// world::forestProxyDistances (camera wzgledem naroznika chunka).
vec2 forestProxyDistances(vec3 camera, uint level, uvec2 cell, float margin, vec2 heights) {
    float size = 32.0 * float(1u << level);
    vec3 lo = vec3(float(cell.x) * size - margin, heights.x, float(cell.y) * size - margin);
    vec3 hi = vec3(float(cell.x + 1u) * size + margin, heights.y, float(cell.y + 1u) * size + margin);
    return vec2(length(clamp(camera, lo, hi) - camera), length(max(abs(lo - camera), abs(hi - camera))));
}
bool forestProxyAllowed(vec3 rule, uint level, uint finest, vec2 distances) {
    if (level >= kForestProxyLevels) return false;
    float required = level <= finest ? rule.x : rule.x * float(1u << level);
    if (distances.x > rule.y && distances.x >= required) return true;
    return level <= finest && distances.y > rule.z;
}
bool forestProxyDrawn(vec3 rule, vec3 camera, uint level, uvec2 cell, uint finest, float margin, vec2 heights) {
    return forestProxyAllowed(rule, level, finest, forestProxyDistances(camera, level, cell, margin, heights)) &&
           !forestProxyAllowed(rule, level + 1u, finest, forestProxyDistances(camera, level + 1u, cell / 2u, margin, heights));
}
bool forestProxyHidesTrees(vec3 rule, vec3 camera, uvec2 cell, uint finest, float margin, vec2 heights) {
    if (finest >= kForestProxyLevels) return false;
    float d = forestProxyDistances(camera, finest, cell >> finest, margin + 32.0, heights).x;
    return d > rule.y && d >= rule.x;
}

// world::forestProxyOccupied: mask = komorki 32 m chunka z koronami.
bool forestProxyOccupied(uvec2 mask, uint level, uvec2 cell) {
    uint n = 1u << level;
    for (uint j = 0u; j < n; ++j)
        for (uint i = 0u; i < n; ++i) {
            uint bit = (cell.y * n + j) * 8u + cell.x * n + i;
            if (((bit < 32u ? mask.x >> bit : mask.y >> (bit - 32u)) & 1u) != 0u) return true;
        }
    return false;
}
