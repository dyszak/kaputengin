#include "kaput/math/LightClusters.h"

#include <algorithm>
#include <cmath>

namespace kaput {
namespace {

struct LightRange {
    std::uint32_t x0, x1, y0, y1, z0, z1; // wlacznie
};

std::uint32_t sliceOf(float depth, float scale, float bias, std::uint32_t slices) {
    const float s = std::floor(std::log(std::max(depth, 1e-4f)) * scale + bias);
    return static_cast<std::uint32_t>(std::clamp(s, 0.0f, static_cast<float>(slices - 1)));
}

std::uint32_t tileOf(float ndc, std::uint32_t tiles) {
    const float t = std::floor((ndc * 0.5f + 0.5f) * static_cast<float>(tiles));
    return static_cast<std::uint32_t>(std::clamp(t, 0.0f, static_cast<float>(tiles - 1)));
}

} // namespace

bool LightClusterGrid::cellOf(const glm::mat4& viewProj, const glm::vec3& cameraPos, const glm::vec3& forward,
                              const glm::vec3& point, std::uint32_t& outCell) const {
    if (cells.empty()) return false;
    const glm::vec4 clip = viewProj * glm::vec4(point, 1.0f);
    if (clip.w <= 1e-6f) return false;
    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
    if (std::abs(ndc.x) > 1.0f || std::abs(ndc.y) > 1.0f) return false;
    const float depth = glm::dot(point - cameraPos, forward);
    outCell = cellIndex(tileOf(ndc.x, tilesX), tileOf(ndc.y, tilesY), sliceOf(depth, depthScale, depthBias, slices));
    return true;
}

void buildLightClusters(const LightClusterDesc& desc, std::span<const glm::vec4> spheres, LightClusterGrid& out) {
    out.tilesX = std::max(desc.tilesX, 1u);
    out.tilesY = std::max(desc.tilesY, 1u);
    out.slices = std::max(desc.slices, 1u);
    const float nearPlane = std::max(desc.nearPlane, 1e-3f);
    const float farPlane = std::max(desc.farPlane, nearPlane * 2.0f);
    out.depthScale = static_cast<float>(out.slices) / std::log(farPlane / nearPlane);
    out.depthBias = -std::log(nearPlane) * out.depthScale;
    const std::size_t cellCount = static_cast<std::size_t>(out.tilesX) * out.tilesY * out.slices;
    out.cells.assign(cellCount, glm::uvec2(0));
    out.indices.clear();
    out.dropped = 0;

    // 1. Zakres klastrow kazdego swiatla (zachowawczo: prostokat ekranu obejmujacy szescian wokol kuli).
    std::vector<LightRange> ranges(spheres.size());
    std::vector<bool> visible(spheres.size(), false);
    for (std::size_t i = 0; i < spheres.size(); ++i) {
        const glm::vec3 center(spheres[i]);
        const float radius = spheres[i].w;
        if (radius <= 0.0f) continue;
        const float depth = glm::dot(center - desc.cameraPos, desc.forward);
        if (depth + radius < nearPlane || depth - radius > farPlane) continue;

        LightRange r{0, out.tilesX - 1, 0, out.tilesY - 1, 0, 0};
        r.z0 = sliceOf(std::max(depth - radius, nearPlane), out.depthScale, out.depthBias, out.slices);
        r.z1 = sliceOf(std::min(depth + radius, farPlane), out.depthScale, out.depthBias, out.slices);
        // Rogi szescianu sa najwyzej radius*sqrt(3) od srodka - jesli wszystkie przed kamera, rzutujemy.
        if (depth - radius * 1.7321f > nearPlane) {
            glm::vec2 lo(1e9f), hi(-1e9f);
            for (int c = 0; c < 8; ++c) {
                const glm::vec3 corner = center + glm::vec3((c & 1) ? radius : -radius, (c & 2) ? radius : -radius,
                                                            (c & 4) ? radius : -radius);
                const glm::vec4 clip = desc.viewProj * glm::vec4(corner, 1.0f);
                const glm::vec2 ndc = glm::vec2(clip) / std::max(clip.w, 1e-6f);
                lo = glm::min(lo, ndc);
                hi = glm::max(hi, ndc);
            }
            if (hi.x < -1.0f || hi.y < -1.0f || lo.x > 1.0f || lo.y > 1.0f) continue; // poza ekranem
            r.x0 = tileOf(lo.x, out.tilesX);
            r.x1 = tileOf(hi.x, out.tilesX);
            r.y0 = tileOf(lo.y, out.tilesY);
            r.y1 = tileOf(hi.y, out.tilesY);
        }
        ranges[i] = r;
        visible[i] = true;
    }

    // 2. Liczniki -> poczatki list (suma prefiksowa) -> wypelnienie.
    for (std::size_t i = 0; i < spheres.size(); ++i) {
        if (!visible[i]) continue;
        const LightRange& r = ranges[i];
        for (std::uint32_t z = r.z0; z <= r.z1; ++z)
            for (std::uint32_t y = r.y0; y <= r.y1; ++y)
                for (std::uint32_t x = r.x0; x <= r.x1; ++x) ++out.cells[out.cellIndex(x, y, z)].y;
    }
    std::uint32_t offset = 0;
    for (glm::uvec2& cell : out.cells) {
        const std::uint32_t count = std::min(cell.y, desc.maxIndices - std::min(offset, desc.maxIndices));
        out.dropped += cell.y - count;
        cell = glm::uvec2(offset, 0);
        offset += count;
    }
    out.indices.assign(offset, 0);
    std::vector<std::uint32_t> capacity(cellCount);
    for (std::size_t c = 0; c < cellCount; ++c)
        capacity[c] = (c + 1 < cellCount ? out.cells[c + 1].x : offset) - out.cells[c].x;
    for (std::size_t i = 0; i < spheres.size(); ++i) {
        if (!visible[i]) continue;
        const LightRange& r = ranges[i];
        for (std::uint32_t z = r.z0; z <= r.z1; ++z)
            for (std::uint32_t y = r.y0; y <= r.y1; ++y)
                for (std::uint32_t x = r.x0; x <= r.x1; ++x) {
                    const std::uint32_t c = out.cellIndex(x, y, z);
                    glm::uvec2& cell = out.cells[c];
                    if (cell.y < capacity[c]) out.indices[cell.x + cell.y++] = static_cast<std::uint32_t>(i);
                }
    }
}

} // namespace kaput
