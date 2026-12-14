// Push constants rysowania klastrow (cluster.vert, cluster.frag, cluster_vis.frag; ClusterRenderer: DrawPush).
layout(push_constant) uniform Push {
    uvec2 state;
    uvec2 instances;
    uvec2 clusters;
    uvec2 vertices;
    uvec2 indices;
    uvec2 triangles;
    uvec2 groups;
    uvec2 vis;    // bufor widocznosci (cluster_vis.frag)
    vec4 params;  // x: pierwszy wpis listy, y: kaskada cieni (< 0: kadr), z: tryb podgladu, w: szerokosc bufora widocznosci
} pc;
