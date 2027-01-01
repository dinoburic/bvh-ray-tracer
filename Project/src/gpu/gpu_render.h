#ifndef GPU_RENDER_H
#define GPU_RENDER_H
//==============================================================================================
// GPU RENDERING - the interface main.cc uses (Checkpoint 6, naive GPU version).
//
// The functions declared here do not depend on the GPU API. They are implemented
//   - with OpenCL in gpu/opencl_render.cc (this branch);
//   - another backend (CUDA) can implement the same three functions in its own file and
//     use the same gpu_scene (gpu_scene.h) and the same algorithm (kernels/*.cl).
// A build without any GPU backend gets the stubs at the end of this file, so the CPU program
// still builds and runs everywhere (--mode gpu then reports an error).
//
// What gpu_render does, step by step:
//   1. choose the GPU and compile the kernels (kernels/*.cl) for it;
//   2. check that the GPU sees the same structure layout as the C++ code (struct_sizes);
//   3. copy the arrays of the scene to the GPU memory (once);
//   4. start the kernel render_samples spp / batch times; each start traces `batch` paths in
//      every pixel (one GPU thread per pixel) and adds them to an accumulation buffer;
//   5. copy the buffer back and divide it by spp: the averaged linear image, exactly what the
//      CPU renderer produces before the post-processing.
// A backend file includes only this header (and gpu_scene.h, gpu_types.h), never the classes of
// the CPU renderer: the header-only CPU code may be compiled in one file only (main.cc), and a
// CUDA backend can then be compiled by nvcc without it.
//==============================================================================================

#include "gpu/gpu_scene.h"          // only flat data: no class of the CPU renderer

#include <string>
#include <vector>


struct gpu_options {
    int  group_w = 8, group_h = 8;   // work-group size (OpenCL) = thread block size (CUDA)
    int  batch   = 1;                // samples per pixel in one kernel start
    bool progress = true;            // print progress to standard error
};

// Times of the phases (seconds) and other numbers for the report.
struct gpu_stats {
    std::string device;              // name of the GPU
    double setup_s    = 0;           // choose the device, compile the kernels, check the layout
    double upload_s   = 0;           // copy the scene to the GPU
    double kernel_s   = 0;           // sum over the kernel starts: start -> finished (host clock)
    double launches_s = 0;           // the whole loop of kernel starts (+ arguments, progress)
    double readback_s = 0;           // copy the image back and divide by spp
    int    launches   = 0;           // number of kernel starts
    double bad_samples = 0;          // paths that gave NaN / infinity (left out, should be 0)
};

#if defined(RT_HAVE_GPU)

// Name of the GPU backend of this build ("OpenCL").
const char* gpu_backend_name();

// Renders `spp` samples per pixel of the exported scene. `image` gets the averaged linear
// colors (x, y, z = r, g, b), row by row (the same layout as render_image on the CPU).
bool gpu_render(const gpu_scene& scene, int spp, const gpu_options& opt,
                std::vector<float4>& image, gpu_stats& stats, std::string& error);

// Geometry check: the ray through the center of every pixel. hits[pixel] = (normal, t) and
// mats[pixel] = material index of the nearest hit, or -1 if the ray hits nothing.
bool gpu_primary_hits(const gpu_scene& scene, const gpu_options& opt,
                      std::vector<float4>& hits, std::vector<int>& mats,
                      gpu_stats& stats, std::string& error);

#else

inline const char* gpu_backend_name() { return "none"; }

inline bool gpu_render(const gpu_scene&, int, const gpu_options&, std::vector<float4>&,
                       gpu_stats&, std::string& error) {
    error = "this build has no GPU backend (OpenCL was not found, see ENABLE_OPENCL in CMakeLists.txt)";
    return false;
}

inline bool gpu_primary_hits(const gpu_scene&, const gpu_options&, std::vector<float4>&,
                             std::vector<int>&, gpu_stats&, std::string& error) {
    error = "this build has no GPU backend (OpenCL was not found, see ENABLE_OPENCL in CMakeLists.txt)";
    return false;
}

#endif

#endif
