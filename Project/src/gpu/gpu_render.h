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
//
// The interactive program (interactive --mode gpu) uses the class gpu_sampler at the end of
// this file: the same kernel, but one sample per pixel at a time, for a camera that moves.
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


//----------------------------------------------------------------------------------------------
// INTERACTIVE USE (interactive --mode gpu): one sample per pixel at a time, for a moving camera.
//
// The scene is copied to the GPU once (open). After that every pass of the interactive program
// asks for ONE new sample of every pixel: the same kernel render_samples as above, started for
// one sample. The samples are copied back and the host adds them to its accumulation buffer,
// exactly as the CPU modes do (interactive.cc), so the reprojection and the display stay the same.
//
//   gpu_sampler gpu;
//   gpu.open(scene, options, stats, error);                  // steps 1-3 of gpu_render, once
//   every pass:
//       gpu.set_camera(params, error);                       // the camera of this pass
//       for the bands of rows, top to bottom:
//           gpu.trace_rows(sample, first_row, rows, samples, error);   // one kernel start
//           add `samples` to the accumulation buffer, show the image, look at the window
//   after a camera move (the G-buffer of the reprojection):
//       gpu.set_camera(params, error);
//       gpu.primary_hits(hits, error);                       // the first hit of every pixel
//
// Why bands of rows: a kernel that has started cannot be stopped, and one sample of a large image
// takes more than a second. Started band by band, the host can look at the window between two
// bands and stop the pass when the camera moves, and the image fills from the top down, like the
// rows of the CPU modes.
//
// A backend implements the six member functions (OpenCL: opencl_render.cc); `state` is its own
// structure (the OpenCL objects and buffers), which the users of the class never see.
//----------------------------------------------------------------------------------------------

class gpu_sampler {
  public:
    gpu_sampler();
    ~gpu_sampler();

    // Chooses the GPU, compiles the kernels, checks the structure layout and copies the scene.
    bool open(const gpu_scene& scene, const gpu_options& opt, gpu_stats& stats, std::string& error);

    // The parameters for the next samples: scene.params with the current camera (see
    // gpu_exporter::camera_params). The image size must stay the one given to open().
    bool set_camera(const gpu_params& params, std::string& error);

    // Sample number `sample` of every pixel in the rows first_row .. first_row + rows - 1, copied
    // into `samples`: rows * width values, row by row; x, y, z = the color, w = 1 if the path gave
    // NaN or infinity (its color is then 0). `rows` should be a multiple of the work-group height
    // (gpu_options::group_h), except for the last band of the image. Waits for the GPU.
    bool trace_rows(int sample, int first_row, int rows, std::vector<float4>& samples,
                    std::string& error);

    // The first hit of the ray through the center of every pixel, for the current camera (as
    // camera::primary_hit; the kernel primary_hits of the geometry check), row by row:
    // x, y, z = the normal, w = t of the hit, 0 if the ray hits nothing. Waits for the GPU.
    bool primary_hits(std::vector<float4>& hits, std::string& error);

  private:
    struct state;
    state* st;

    gpu_sampler(const gpu_sampler&);              // not copyable (it owns GPU memory)
    gpu_sampler& operator=(const gpu_sampler&);
};

#if !defined(RT_HAVE_GPU)
// A build without a GPU backend: every call reports the same error.
inline gpu_sampler::gpu_sampler() : st(nullptr) {}
inline gpu_sampler::~gpu_sampler() {}
inline bool gpu_sampler::open(const gpu_scene&, const gpu_options&, gpu_stats&, std::string& error) {
    error = "this build has no GPU backend (OpenCL was not found, see ENABLE_OPENCL in CMakeLists.txt)";
    return false;
}
inline bool gpu_sampler::set_camera(const gpu_params&, std::string& error) {
    error = "no GPU backend";
    return false;
}
inline bool gpu_sampler::trace_rows(int, int, int, std::vector<float4>&, std::string& error) {
    error = "no GPU backend";
    return false;
}
inline bool gpu_sampler::primary_hits(std::vector<float4>&, std::string& error) {
    error = "no GPU backend";
    return false;
}
#endif

#endif
