// Push constants cieniowania z bufora widocznosci (cluster_resolve.vert/frag; ClusterRenderer: ResolvePush).
layout(push_constant) uniform Push {
    uvec2 tiles;
    uvec2 vis;
    uvec2 state;
    uvec2 instances;
    uvec2 clusters;
    uvec2 vertices;
    uvec2 indices;
    uvec2 triangles;
    uvec2 groups;   // przebiegi materialow i wektorow ruchu: ClusterInstanceExtras
    uvec2 material; // x: przebieg (0 = wbudowane cieniowanie, 1..63 material, kClusterVelocityPass), y: -
    vec4 params; // x: pierwszy wpis listy kadru, y: szerokosc bufora widocznosci, z: tryb podgladu,
                 // w: pierwszy wpis rastra programowego na liscie kadru
    uvec2 paramBlocks; // przebiegi materialow: bloki parametrow Partow (kClusterParamBlockSize B na blok)
    uvec2 voxels;      // 1.10: pula wokseli (VoxelPool)
} pc;
