#include "kaput/render/TerrainRenderer.h"

#include "kaput/math/Frustum.h"
#include "kaput/render/GL.h"

#include <array>
#include <cstddef>

namespace kaput {
namespace {

constexpr const char* kVertexShader = R"glsl(
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;

uniform mat4 uViewProj;
uniform vec3 uChunkOffset; // naroznik chunka wzgledem floating origin

out vec3 vPos;
out vec3 vNormal;
out float vHeight;

void main() {
    vec3 p = aPosition + uChunkOffset;
    vPos = p;
    vNormal = aNormal;
    vHeight = aPosition.y;
    gl_Position = uViewProj * vec4(p, 1.0);
}
)glsl";

constexpr const char* kFragmentShader = R"glsl(
#version 330 core
in vec3 vPos;
in vec3 vNormal;
in float vHeight;

uniform vec3 uCameraPos;
uniform vec3 uSunDir;
uniform vec3 uSkyColor;
uniform float uFogDensity;

out vec4 fragColor;

void main() {
    vec3 n = normalize(vNormal);
    float slope = 1.0 - n.y;

    const vec3 water = vec3(0.10, 0.28, 0.45);
    const vec3 sand  = vec3(0.76, 0.70, 0.50);
    const vec3 grass = vec3(0.25, 0.45, 0.18);
    const vec3 rock  = vec3(0.42, 0.40, 0.38);
    const vec3 snow  = vec3(0.92, 0.94, 0.97);

    vec3 c;
    if (vHeight < 0.0) {
        c = mix(water, water * 0.5, clamp(-vHeight / 80.0, 0.0, 1.0));
    } else {
        c = mix(sand, grass, smoothstep(2.0, 10.0, vHeight));
        c = mix(c, rock, smoothstep(0.25, 0.45, slope));
        c = mix(c, snow, smoothstep(170.0, 230.0, vHeight) * (1.0 - smoothstep(0.35, 0.6, slope)));
    }

    float diffuse = max(dot(n, normalize(uSunDir)), 0.0);
    vec3 lit = c * (0.35 + 0.65 * diffuse);

    float d = length(vPos - uCameraPos);
    float fog = 1.0 - exp(-pow(d * uFogDensity, 2.0));
    fragColor = vec4(mix(lit, uSkyColor, clamp(fog, 0.0, 1.0)), 1.0);
}
)glsl";

constexpr std::array<VertexAttribute, 2> kTerrainLayout{{
    {0, 3, static_cast<std::uint32_t>(offsetof(world::TerrainVertex, position))},
    {1, 3, static_cast<std::uint32_t>(offsetof(world::TerrainVertex, normal))},
}};

} // namespace

TerrainRenderer::TerrainRenderer(double chunkSize)
    : m_chunkSize(chunkSize), m_shader(kVertexShader, kFragmentShader) {}

void TerrainRenderer::onChunkReady(world::ChunkMeshData&& data) {
    Entry& e = m_chunks[data.coord];
    e.mesh.upload(data.vertices.data(), data.vertices.size() * sizeof(world::TerrainVertex),
                  sizeof(world::TerrainVertex), kTerrainLayout, data.indices);
    e.origin = world::chunkOrigin(data.coord, m_chunkSize);
    e.minY = data.minY;
    e.maxY = data.maxY;
    e.lod = data.lod;
}

void TerrainRenderer::onChunkUnloaded(world::ChunkCoord coord) { m_chunks.erase(coord); }

void TerrainRenderer::render(const TerrainRenderParams& p) {
    gl::Enable(gl::DEPTH_TEST);
    gl::DepthFunc(gl::LESS);
    gl::Enable(gl::CULL_FACE);
    gl::CullFace(gl::BACK);
    if (p.wireframe) gl::PolygonMode(gl::FRONT_AND_BACK, gl::LINE);

    m_shader.bind();
    m_shader.set("uViewProj", p.viewProj);
    m_shader.set("uCameraPos", p.cameraPos);
    m_shader.set("uSunDir", p.sunDirection);
    m_shader.set("uSkyColor", p.skyColor);
    m_shader.set("uFogDensity", p.fogDensity);

    const Frustum frustum = Frustum::fromMatrix(p.viewProj);
    const auto cs = static_cast<float>(m_chunkSize);

    m_stats = {};
    m_stats.chunks = m_chunks.size();
    for (auto& [coord, e] : m_chunks) {
        // Roznica liczona w double, dopiero wynik (maly) trafia do float.
        const glm::vec3 offset(e.origin - p.floatingOrigin);
        const glm::vec3 min = offset + glm::vec3(0.0f, e.minY, 0.0f);
        const glm::vec3 max = offset + glm::vec3(cs, e.maxY, cs);
        if (!frustum.intersectsAabb(min, max)) continue;

        m_shader.set("uChunkOffset", offset);
        e.mesh.draw();
        ++m_stats.drawnChunks;
        m_stats.triangles += e.mesh.indexCount() / 3;
    }

    if (p.wireframe) gl::PolygonMode(gl::FRONT_AND_BACK, gl::FILL);
}

} // namespace kaput
