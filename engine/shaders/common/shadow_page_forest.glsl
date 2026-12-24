// Daleki las w grubych stronach cieni (1.12b): lista par (chunk << 7 | wezel, strona puli) z tree_cull.comp (etap 6).
// Wymaga: cluster.glsl.
layout(push_constant) uniform Push {
    uvec2 list;    // ForestPageList
    uvec2 proxies; // ForestProxyChunks
} pc;
