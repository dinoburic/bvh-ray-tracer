#ifndef GPU_SCENE_H
#define GPU_SCENE_H
//==============================================================================================
// THE SCENE AS THE GPU SEES IT: a few flat arrays and one parameter block (Checkpoint 6).
//
// gpu_exporter (gpu_export.h) fills it from the CPU scene; a GPU backend (opencl_render.cc,
// or a CUDA file) copies the arrays to the GPU exactly as they are. This header uses no class
// of the CPU renderer, so a backend can be compiled on its own (with nvcc, for example).
//==============================================================================================

#include "gpu/gpu_types.h"

#include <cstddef>
#include <map>
#include <vector>

class material;     // the CPU material class (only its address is used here)


struct gpu_scene {
    std::vector<gpu_bvh_node>  nodes;         // BVH nodes, nodes[root] is a root
    std::vector<gpu_primitive> prims;         // triangles, spheres, quads, capsules
    std::vector<gpu_material>  materials;
    std::vector<gpu_texture>   textures;
    std::vector<gpu_tube>      tubes;         // the pieces of the neon tubes (lights.h)
    std::vector<float>         light_cdf;     // global table: cumulative power of the tubes
    std::vector<float>         light_pglob;   //               probability of every tube
    std::vector<int>           grid_idx;      // light grid: the K tubes of every cell
    std::vector<float>         grid_cdf;      //             and their cumulative probabilities
    gpu_params                 params;        // camera, settings, sky, sizes

    // Index in `materials` of every CPU material (the geometry check compares by material).
    std::map<const material*, int> material_index;

    // Memory of all arrays in bytes (printed in the log).
    size_t bytes() const {
        return nodes.size() * sizeof(gpu_bvh_node) + prims.size() * sizeof(gpu_primitive) +
               materials.size() * sizeof(gpu_material) + textures.size() * sizeof(gpu_texture) +
               tubes.size() * sizeof(gpu_tube) +
               (light_cdf.size() + light_pglob.size() + grid_cdf.size()) * sizeof(float) +
               grid_idx.size() * sizeof(int) + sizeof(gpu_params);
    }
};

#endif
