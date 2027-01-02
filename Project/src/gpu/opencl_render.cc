//==============================================================================================
// OPENCL BACKEND of the naive GPU renderer (Checkpoint 6): implements gpu_render.h.
//
// OpenCL in a few words (the calls below in this order):
//   platform  an OpenCL implementation installed on the computer (here Apple's); lists devices
//   device    one GPU; we take the one with the most compute units
//   context   the "session" on that device: buffers and programs belong to it
//   queue     the host puts commands into it (copy data, start a kernel); they run in order
//   program   the kernel source (kernels/*.cl), compiled by the driver at run time for this GPU
//   kernel    one __kernel function of the program; the host sets its arguments and starts it
//   buffer    memory on the device (the arrays of the scene, the accumulated image)
//   NDRange   the grid of threads one kernel start creates: width x height, one per pixel,
//             grouped into work-groups of group_w x group_h threads (a work-group runs on one
//             compute unit of the GPU)
//
// Every OpenCL function returns an error code (or gives it through its last argument);
// cl_ok() turns a code other than CL_SUCCESS into an error message, and the caller stops.
//==============================================================================================

#include "gpu/gpu_render.h"

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#ifdef __APPLE__
#include <OpenCL/opencl.h>
#else
#include <CL/cl.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>


namespace {

typedef std::chrono::steady_clock clock_type;

double seconds_since(clock_type::time_point t0) {
    return std::chrono::duration<double>(clock_type::now() - t0).count();
}

// The kernel source files, joined in this order (each one uses the ones before it).
const char* const kernel_files[] = {
    "gpu_types.h", "kernels/common.cl", "kernels/geometry.cl", "kernels/textures.cl",
    "kernels/materials.cl", "kernels/sky_lights.cl", "kernels/path_tracer.cl"};

// Folder with the kernel sources: the environment variable RT_GPU_DIR if it is set, otherwise
// the folder src/gpu of the source tree (CMake passes its path as RT_GPU_DIR).
std::string gpu_source_dir() {
    if (const char* env = std::getenv("RT_GPU_DIR")) return env;
#ifdef RT_GPU_DIR
    return RT_GPU_DIR;
#else
    return "src/gpu";
#endif
}

bool read_kernel_source(std::string& source, std::string& error) {
    const std::string dir = gpu_source_dir();
    std::ostringstream all;
    for (const char* name : kernel_files) {
        const std::string path = dir + "/" + name;
        std::ifstream f(path.c_str());
        if (!f) {
            error = "cannot read the kernel file " + path +
                    " (set the environment variable RT_GPU_DIR to the folder src/gpu)";
            return false;
        }
        all << "// ---------------- " << name << " ----------------\n" << f.rdbuf() << "\n";
    }
    source = all.str();
    return true;
}

bool cl_ok(cl_int code, const char* what, std::string& error) {
    if (code == CL_SUCCESS) return true;
    error = std::string(what) + " failed (OpenCL error " + std::to_string(code) + ")";
    return false;
}


// Everything that exists on the GPU during one run. The destructor gives it all back, so every
// "return false" on an error cleans up by itself.
struct cl_session {
    cl_device_id     device  = nullptr;
    cl_context       context = nullptr;
    cl_command_queue queue   = nullptr;
    cl_program       program = nullptr;
    cl_mem           scene_buf[9] = {nullptr, nullptr, nullptr, nullptr, nullptr,
                                     nullptr, nullptr, nullptr, nullptr};
    cl_mem           params  = nullptr;
    std::vector<cl_mem>    buffers;       // other buffers (image, check results)
    std::vector<cl_kernel> kernels;

    ~cl_session() {
        for (size_t i = 0; i < kernels.size(); i++) clReleaseKernel(kernels[i]);
        for (size_t i = 0; i < buffers.size(); i++) clReleaseMemObject(buffers[i]);
        for (int i = 0; i < 9; i++) if (scene_buf[i]) clReleaseMemObject(scene_buf[i]);
        if (params)  clReleaseMemObject(params);
        if (program) clReleaseProgram(program);
        if (queue)   clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }

    cl_mem new_buffer(cl_mem_flags flags, size_t bytes, const void* data, std::string& error) {
        cl_int err;
        cl_mem m = clCreateBuffer(context, flags, bytes, const_cast<void*>(data), &err);
        if (!cl_ok(err, "clCreateBuffer", error)) return nullptr;
        buffers.push_back(m);
        return m;
    }

    cl_kernel new_kernel(const char* name, std::string& error) {
        cl_int err;
        cl_kernel k = clCreateKernel(program, name, &err);
        if (!cl_ok(err, "clCreateKernel", error)) return nullptr;
        kernels.push_back(k);
        return k;
    }
};


// Step 1: the GPU with the most compute units over all OpenCL platforms.
bool choose_device(cl_session& cl, gpu_stats& st, std::string& error) {
    cl_uint n_platforms = 0;
    if (!cl_ok(clGetPlatformIDs(0, nullptr, &n_platforms), "clGetPlatformIDs", error)) return false;
    if (n_platforms == 0) { error = "no OpenCL platform found"; return false; }
    std::vector<cl_platform_id> platforms(n_platforms);
    clGetPlatformIDs(n_platforms, platforms.data(), nullptr);

    cl_uint best_units = 0;
    for (size_t p = 0; p < platforms.size(); p++) {
        cl_uint n = 0;
        if (clGetDeviceIDs(platforms[p], CL_DEVICE_TYPE_GPU, 0, nullptr, &n) != CL_SUCCESS || n == 0)
            continue;
        std::vector<cl_device_id> devices(n);
        clGetDeviceIDs(platforms[p], CL_DEVICE_TYPE_GPU, n, devices.data(), nullptr);
        for (size_t d = 0; d < devices.size(); d++) {
            cl_uint units = 0;
            clGetDeviceInfo(devices[d], CL_DEVICE_MAX_COMPUTE_UNITS, sizeof(units), &units, nullptr);
            if (units > best_units) { best_units = units; cl.device = devices[d]; }
        }
    }
    if (!cl.device) { error = "no OpenCL GPU found"; return false; }

    char name[256] = {0};
    clGetDeviceInfo(cl.device, CL_DEVICE_NAME, sizeof(name) - 1, name, nullptr);
    cl_ulong mem = 0;
    clGetDeviceInfo(cl.device, CL_DEVICE_GLOBAL_MEM_SIZE, sizeof(mem), &mem, nullptr);
    size_t max_group = 0;
    clGetDeviceInfo(cl.device, CL_DEVICE_MAX_WORK_GROUP_SIZE, sizeof(max_group), &max_group, nullptr);
    st.device = name;
    std::clog << "GPU: " << name << ", " << best_units << " compute units, "
              << (mem >> 20) << " MB memory, work-groups of up to " << max_group << " threads (OpenCL)\n";
    return true;
}

// Step 2: context, command queue and the program compiled from the kernel sources.
bool build_program(cl_session& cl, std::string& error) {
    cl_int err;
    cl.context = clCreateContext(nullptr, 1, &cl.device, nullptr, nullptr, &err);
    if (!cl_ok(err, "clCreateContext", error)) return false;
    cl.queue = clCreateCommandQueue(cl.context, cl.device, 0, &err);
    if (!cl_ok(err, "clCreateCommandQueue", error)) return false;

    std::string source;
    if (!read_kernel_source(source, error)) return false;
    const char* text = source.c_str();
    const size_t length = source.size();
    cl.program = clCreateProgramWithSource(cl.context, 1, &text, &length, &err);
    if (!cl_ok(err, "clCreateProgramWithSource", error)) return false;

    // Compiler options. The environment variable RT_GPU_BUILD_OPTIONS adds more, for experiments:
    // e.g. RT_GPU_BUILD_OPTIONS=-cl-opt-disable (no optimization, about 3 times slower; then the
    // image is the same on every run, see the report on the reproducibility of the GPU image).
    std::string options = "-cl-std=CL1.2";
    if (const char* extra = std::getenv("RT_GPU_BUILD_OPTIONS")) options += std::string(" ") + extra;

    const auto t0 = clock_type::now();
    err = clBuildProgram(cl.program, 1, &cl.device, options.c_str(), nullptr, nullptr);

    // The compiler's messages (errors, warnings) with line numbers in the joined source.
    size_t log_size = 0;
    clGetProgramBuildInfo(cl.program, cl.device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &log_size);
    std::string log(log_size, '\0');
    if (log_size > 0)
        clGetProgramBuildInfo(cl.program, cl.device, CL_PROGRAM_BUILD_LOG, log_size, &log[0], nullptr);
    while (!log.empty() && (log.back() == '\0' || std::isspace((unsigned char)log.back())))
        log.erase(log.size() - 1);                            // trailing zeros and blanks
    if (err != CL_SUCCESS) {
        error = "compiling the kernels failed (OpenCL error " + std::to_string(err) + "):\n" + log;
        return false;
    }
    if (!log.empty()) std::clog << "Kernel compiler messages:\n" << log << "\n";
    std::clog << "Kernels compiled in " << seconds_since(t0) << " s (" << source.size() / 1024
              << " KB of source, options " << options << ")\n";
    return true;
}

// Step 3: the GPU must see the same structure layout as the C++ code (gpu_types.h).
bool check_struct_layout(cl_session& cl, std::string& error) {
    const int N = 17;
    const char* const names[N] = {
        "sizeof(gpu_primitive)", "sizeof(gpu_bvh_node)", "sizeof(gpu_material)",
        "sizeof(gpu_texture)", "sizeof(gpu_tube)", "sizeof(gpu_sky)", "sizeof(gpu_params)",
        "offsetof(gpu_primitive, type)", "offsetof(gpu_bvh_node, left)",
        "offsetof(gpu_material, p)", "offsetof(gpu_material, p.glossy.bump_fine)",
        "offsetof(gpu_material, p.window.lit)", "offsetof(gpu_texture, p.asphalt.road_half)",
        "offsetof(gpu_params, roots)", "offsetof(gpu_params, n_tubes)",
        "offsetof(gpu_params, sky)", "offsetof(gpu_params, sky.haze_density)"};
    const int host[N] = {
        int(sizeof(gpu_primitive)), int(sizeof(gpu_bvh_node)), int(sizeof(gpu_material)),
        int(sizeof(gpu_texture)), int(sizeof(gpu_tube)), int(sizeof(gpu_sky)), int(sizeof(gpu_params)),
        int(offsetof(gpu_primitive, type)), int(offsetof(gpu_bvh_node, left)),
        int(offsetof(gpu_material, p)), int(offsetof(gpu_material, p.glossy.bump_fine)),
        int(offsetof(gpu_material, p.window.lit)), int(offsetof(gpu_texture, p.asphalt.road_half)),
        int(offsetof(gpu_params, roots)), int(offsetof(gpu_params, n_tubes)),
        int(offsetof(gpu_params, sky)), int(offsetof(gpu_params, sky.haze_density))};

    cl_kernel k = cl.new_kernel("struct_sizes", error);
    if (!k) return false;
    cl_mem out = cl.new_buffer(CL_MEM_WRITE_ONLY, N * sizeof(cl_int), nullptr, error);
    if (!out) return false;
    clSetKernelArg(k, 0, sizeof(cl_mem), &out);
    const size_t global = 1;
    if (!cl_ok(clEnqueueNDRangeKernel(cl.queue, k, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
               "struct_sizes kernel", error)) return false;
    int gpu[N];
    if (!cl_ok(clEnqueueReadBuffer(cl.queue, out, CL_TRUE, 0, sizeof(gpu), gpu, 0, nullptr, nullptr),
               "clEnqueueReadBuffer", error)) return false;

    for (int i = 0; i < N; i++) {
        if (gpu[i] != host[i]) {
            error = std::string("the GPU sees a different structure layout: ") + names[i] +
                    " is " + std::to_string(host[i]) + " on the host and " +
                    std::to_string(gpu[i]) + " on the GPU (see the rules in gpu_types.h)";
            return false;
        }
    }
    std::clog << "Structure layout host = GPU (" << N << " sizes and offsets checked, "
              << "gpu_material " << host[2] << " B, gpu_primitive " << host[0] << " B)\n";
    return true;
}

// One read-only buffer with a copy of the array. OpenCL does not allow empty buffers, so an
// empty array (a scene without tubes, say) gets one element of zeros.
template <class T>
bool upload_array(cl_session& cl, const std::vector<T>& v, cl_mem& out, std::string& error) {
    std::vector<T> one(1);                                   // value-initialized: all zeros
    const T* data = v.empty() ? one.data() : v.data();
    const size_t n = v.empty() ? 1 : v.size();
    cl_int err;
    out = clCreateBuffer(cl.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, n * sizeof(T),
                         const_cast<T*>(data), &err);
    return cl_ok(err, "clCreateBuffer (scene)", error);
}

// Step 4: the scene arrays to the GPU. The order is the order of the kernel arguments.
bool upload_scene(cl_session& cl, const gpu_scene& sc, std::string& error) {
    if (!upload_array(cl, sc.nodes,       cl.scene_buf[0], error)) return false;
    if (!upload_array(cl, sc.prims,       cl.scene_buf[1], error)) return false;
    if (!upload_array(cl, sc.materials,   cl.scene_buf[2], error)) return false;
    if (!upload_array(cl, sc.textures,    cl.scene_buf[3], error)) return false;
    if (!upload_array(cl, sc.tubes,       cl.scene_buf[4], error)) return false;
    if (!upload_array(cl, sc.light_cdf,   cl.scene_buf[5], error)) return false;
    if (!upload_array(cl, sc.light_pglob, cl.scene_buf[6], error)) return false;
    if (!upload_array(cl, sc.grid_idx,    cl.scene_buf[7], error)) return false;
    if (!upload_array(cl, sc.grid_cdf,    cl.scene_buf[8], error)) return false;
    cl_int err;
    cl.params = clCreateBuffer(cl.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR,
                               sizeof(gpu_params), const_cast<gpu_params*>(&sc.params), &err);
    if (!cl_ok(err, "clCreateBuffer (params)", error)) return false;
    return cl_ok(clFinish(cl.queue), "clFinish", error);
}

// The first 10 arguments of every scene kernel: the 9 arrays and the parameters.
bool set_scene_args(cl_session& cl, cl_kernel k, std::string& error) {
    for (cl_uint i = 0; i < 9; i++)
        if (!cl_ok(clSetKernelArg(k, i, sizeof(cl_mem), &cl.scene_buf[i]), "clSetKernelArg", error))
            return false;
    return cl_ok(clSetKernelArg(k, 9, sizeof(cl_mem), &cl.params), "clSetKernelArg", error);
}

// Device, program, layout check and the scene upload, with their times.
bool open_session(cl_session& cl, const gpu_scene& sc, gpu_stats& st, std::string& error) {
    const auto t0 = clock_type::now();
    if (!choose_device(cl, st, error) || !build_program(cl, error) || !check_struct_layout(cl, error))
        return false;
    st.setup_s = seconds_since(t0);

    const auto t1 = clock_type::now();
    if (!upload_scene(cl, sc, error)) return false;
    st.upload_s = seconds_since(t1);
    std::clog << "Scene copied to the GPU: " << sc.bytes() / (1024.0 * 1024.0) << " MB ("
              << sc.nodes.size() << " BVH nodes, " << sc.prims.size() << " primitives, "
              << sc.materials.size() << " materials, " << sc.textures.size() << " textures, "
              << sc.tubes.size() << " tube lights)\n";
    return true;
}

// The grid of threads: one per pixel, rounded up to whole work-groups (OpenCL 1.2 needs the
// global size to be a multiple of the work-group size; the extra threads return at once).
bool launch_grid(cl_session& cl, cl_kernel k, const gpu_scene& sc, const gpu_options& opt,
                 size_t global[2], size_t local[2], std::string& error) {
    size_t max_group = 0;
    clGetKernelWorkGroupInfo(k, cl.device, CL_KERNEL_WORK_GROUP_SIZE, sizeof(max_group), &max_group, nullptr);
    const size_t group = size_t(opt.group_w) * size_t(opt.group_h);
    if (opt.group_w < 1 || opt.group_h < 1 || group > max_group) {
        error = "work-group " + std::to_string(opt.group_w) + "x" + std::to_string(opt.group_h) +
                " is too large for this kernel on this GPU (at most " + std::to_string(max_group) +
                " threads)";
        return false;
    }
    local[0] = size_t(opt.group_w);
    local[1] = size_t(opt.group_h);
    global[0] = (size_t(sc.params.width)  + local[0] - 1) / local[0] * local[0];
    global[1] = (size_t(sc.params.height) + local[1] - 1) / local[1] * local[1];
    return true;
}

}  // namespace


const char* gpu_backend_name() { return "OpenCL"; }


bool gpu_render(const gpu_scene& sc, int spp, const gpu_options& opt,
                std::vector<float4>& image, gpu_stats& st, std::string& error) {
    cl_session cl;
    if (!open_session(cl, sc, st, error)) return false;

    const int W = sc.params.width, H = sc.params.height;
    const size_t pixels = size_t(W) * size_t(H);

    // The accumulation buffer: one float4 per pixel, (sum of r, g, b, number of bad samples),
    // starting at zero (copied from a zero-filled array on the host; clEnqueueFillBuffer did
    // not reliably clear it with Apple's OpenCL).
    const std::vector<float4> zeros(pixels, float4());
    cl_mem accum = cl.new_buffer(CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, pixels * sizeof(float4),
                                 zeros.data(), error);
    if (!accum) return false;

    cl_kernel k = cl.new_kernel("render_samples", error);
    if (!k || !set_scene_args(cl, k, error)) return false;
    if (!cl_ok(clSetKernelArg(k, 10, sizeof(cl_mem), &accum), "clSetKernelArg", error)) return false;
    size_t global[2], local[2];
    if (!launch_grid(cl, k, sc, opt, global, local, error)) return false;

    size_t kernel_max = 0;      // smaller than the device limit when a thread needs many registers
    clGetKernelWorkGroupInfo(k, cl.device, CL_KERNEL_WORK_GROUP_SIZE, sizeof(kernel_max), &kernel_max, nullptr);
    std::clog << "Kernel render_samples: " << global[0] << "x" << global[1] << " threads in work-groups of "
              << local[0] << "x" << local[1] << " (this kernel allows at most " << kernel_max << "), "
              << opt.batch << " sample(s) per start\n";

    // spp / batch kernel starts. After every start the host waits until it has finished: the
    // time from the start to the end is measured with the host clock (kernel_s), and the
    // progress is printed. (OpenCL can also time a kernel itself with profiling events, but
    // Apple's implementation reports those times in ticks of the 24 MHz system clock instead
    // of nanoseconds, so we do not use them.)
    const auto t0 = clock_type::now();
    double last_print = -1.0;
    for (int first = 0; first < spp; first += opt.batch) {
        const cl_int first_sample = first;
        const cl_int count = std::min(opt.batch, spp - first);
        clSetKernelArg(k, 11, sizeof(cl_int), &first_sample);
        clSetKernelArg(k, 12, sizeof(cl_int), &count);

        const auto tk = clock_type::now();
        cl_event ev;
        if (!cl_ok(clEnqueueNDRangeKernel(cl.queue, k, 2, nullptr, global, local, 0, nullptr, &ev),
                   "clEnqueueNDRangeKernel (render_samples)", error)) return false;
        const cl_int wait = clWaitForEvents(1, &ev);
        cl_int status = CL_COMPLETE;
        clGetEventInfo(ev, CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(status), &status, nullptr);
        clReleaseEvent(ev);
        if (wait != CL_SUCCESS || status < 0) {
            error = "the kernel stopped with an error (OpenCL " + std::to_string(wait != CL_SUCCESS ? wait : status) +
                    "); a start that runs too long can be stopped by the system, try a smaller --gpu-batch";
            return false;
        }
        st.kernel_s += seconds_since(tk);
        st.launches++;

        const double elapsed = seconds_since(t0);
        if (opt.progress && (elapsed - last_print > 0.5 || first + count >= spp)) {
            last_print = elapsed;
            std::clog << "\rGPU: " << (first + count) << "/" << spp << " samples per pixel, "
                      << elapsed << " s   " << std::flush;
        }
    }
    if (opt.progress) std::clog << "\n";
    st.launches_s = seconds_since(t0);

    // The image back to the host, divided by the number of samples.
    const auto t1 = clock_type::now();
    image.resize(pixels);
    if (!cl_ok(clEnqueueReadBuffer(cl.queue, accum, CL_TRUE, 0, pixels * sizeof(float4), image.data(),
                                   0, nullptr, nullptr), "clEnqueueReadBuffer (image)", error)) return false;
    const float scale = 1.0f / float(spp);
    for (size_t i = 0; i < pixels; i++) {
        st.bad_samples += image[i].w;
        image[i].x *= scale;
        image[i].y *= scale;
        image[i].z *= scale;
        image[i].w = 0.0f;
    }
    st.readback_s = seconds_since(t1);
    return true;
}


bool gpu_primary_hits(const gpu_scene& sc, const gpu_options& opt,
                      std::vector<float4>& hits, std::vector<int>& mats,
                      gpu_stats& st, std::string& error) {
    cl_session cl;
    if (!open_session(cl, sc, st, error)) return false;

    const size_t pixels = size_t(sc.params.width) * size_t(sc.params.height);
    cl_mem out_hit = cl.new_buffer(CL_MEM_WRITE_ONLY, pixels * sizeof(float4), nullptr, error);
    cl_mem out_mat = out_hit ? cl.new_buffer(CL_MEM_WRITE_ONLY, pixels * sizeof(cl_int), nullptr, error) : nullptr;
    if (!out_mat) return false;

    cl_kernel k = cl.new_kernel("primary_hits", error);
    if (!k || !set_scene_args(cl, k, error)) return false;
    clSetKernelArg(k, 10, sizeof(cl_mem), &out_hit);
    clSetKernelArg(k, 11, sizeof(cl_mem), &out_mat);
    size_t global[2], local[2];
    if (!launch_grid(cl, k, sc, opt, global, local, error)) return false;

    const auto t0 = clock_type::now();
    if (!cl_ok(clEnqueueNDRangeKernel(cl.queue, k, 2, nullptr, global, local, 0, nullptr, nullptr),
               "clEnqueueNDRangeKernel (primary_hits)", error)) return false;
    hits.resize(pixels);
    mats.resize(pixels);
    if (!cl_ok(clEnqueueReadBuffer(cl.queue, out_hit, CL_TRUE, 0, pixels * sizeof(float4), hits.data(),
                                   0, nullptr, nullptr), "clEnqueueReadBuffer", error)) return false;
    if (!cl_ok(clEnqueueReadBuffer(cl.queue, out_mat, CL_TRUE, 0, pixels * sizeof(cl_int), mats.data(),
                                   0, nullptr, nullptr), "clEnqueueReadBuffer", error)) return false;
    st.launches_s = seconds_since(t0);
    st.launches = 1;
    return true;
}


//==============================================================================================
// gpu_sampler: the interactive program (interactive --mode gpu), see the comment in gpu_render.h.
// The same steps as gpu_render, split into calls: open = steps 1-3, then one sample at a time.
//==============================================================================================

// Everything that stays on the GPU while the interactive program runs.
struct gpu_sampler::state {
    cl_session          cl;                  // device, program and the scene (as in gpu_render)
    cl_kernel           kernel  = nullptr;   // render_samples, started for one sample
    cl_mem              samples = nullptr;   // one float4 per pixel: the sample of this pass
    cl_kernel           hits_kernel = nullptr;   // primary_hits: the G-buffer of the reprojection
    cl_mem              hits = nullptr;      // its output: one float4 per pixel (normal, t) ...
    cl_mem              materials = nullptr; // ... and one int (the material, not used here)
    size_t              global[2] = {0, 0};  // the grid of threads of the whole image
    size_t              local[2]  = {0, 0};  // the work-group
    int                 width = 0, height = 0;
    std::vector<float4> zeros;               // zeros, to clear rows before they are traced
};

gpu_sampler::gpu_sampler() : st(nullptr) {}

gpu_sampler::~gpu_sampler() { delete st; }      // ~cl_session gives back every OpenCL object

bool gpu_sampler::open(const gpu_scene& sc, const gpu_options& opt, gpu_stats& stats,
                       std::string& error) {
    delete st;
    st = new state();
    state& S = *st;
    if (!open_session(S.cl, sc, stats, error)) return false;       // steps 1-3 of gpu_render

    S.width  = sc.params.width;
    S.height = sc.params.height;
    const size_t pixels = size_t(S.width) * size_t(S.height);
    S.zeros.assign(pixels, float4());
    S.samples = S.cl.new_buffer(CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, pixels * sizeof(float4),
                                S.zeros.data(), error);
    if (!S.samples) return false;

    // The kernel of the still image. Arguments: 0-9 the scene, 10 the buffer, 11 the number of
    // the sample (set by trace_rows), 12 the samples per start (here always 1).
    S.kernel = S.cl.new_kernel("render_samples", error);
    if (!S.kernel || !set_scene_args(S.cl, S.kernel, error)) return false;
    const cl_int one = 1;
    if (!cl_ok(clSetKernelArg(S.kernel, 10, sizeof(cl_mem), &S.samples), "clSetKernelArg", error) ||
        !cl_ok(clSetKernelArg(S.kernel, 12, sizeof(cl_int), &one), "clSetKernelArg", error))
        return false;

    // The kernel of the geometry check, for the G-buffer: arguments 0-9 the scene, 10 the hits,
    // 11 the materials.
    S.hits      = S.cl.new_buffer(CL_MEM_WRITE_ONLY, pixels * sizeof(float4), nullptr, error);
    S.materials = S.hits ? S.cl.new_buffer(CL_MEM_WRITE_ONLY, pixels * sizeof(cl_int), nullptr, error) : nullptr;
    if (!S.materials) return false;
    S.hits_kernel = S.cl.new_kernel("primary_hits", error);
    if (!S.hits_kernel || !set_scene_args(S.cl, S.hits_kernel, error)) return false;
    if (!cl_ok(clSetKernelArg(S.hits_kernel, 10, sizeof(cl_mem), &S.hits), "clSetKernelArg", error) ||
        !cl_ok(clSetKernelArg(S.hits_kernel, 11, sizeof(cl_mem), &S.materials), "clSetKernelArg", error))
        return false;
    return launch_grid(S.cl, S.kernel, sc, opt, S.global, S.local, error);
}

bool gpu_sampler::set_camera(const gpu_params& params, std::string& error) {
    if (!st) { error = "gpu_sampler::open was not called"; return false; }
    if (params.width != st->width || params.height != st->height) {
        error = "the image size cannot change after gpu_sampler::open";
        return false;
    }
    // The kernel reads the parameters from constant memory; this copy replaces them. The queue
    // runs its commands in order, so every later kernel start sees the new camera.
    return cl_ok(clEnqueueWriteBuffer(st->cl.queue, st->cl.params, CL_TRUE, 0, sizeof(gpu_params),
                                      &params, 0, nullptr, nullptr),
                 "clEnqueueWriteBuffer (params)", error);
}

bool gpu_sampler::trace_rows(int sample, int first_row, int rows, std::vector<float4>& samples,
                             std::string& error) {
    if (!st) { error = "gpu_sampler::open was not called"; return false; }
    state& S = *st;
    if (first_row < 0 || first_row >= S.height || rows < 1) {
        error = "trace_rows: the rows are outside the image";
        return false;
    }
    rows = std::min(rows, S.height - first_row);

    // 1. Clear the rows: the kernel ADDS its sample to the buffer (accum[pixel] += ...).
    const size_t row_bytes = size_t(S.width) * sizeof(float4);
    if (!cl_ok(clEnqueueWriteBuffer(S.cl.queue, S.samples, CL_TRUE, size_t(first_row) * row_bytes,
                                    size_t(rows) * row_bytes, S.zeros.data(), 0, nullptr, nullptr),
               "clEnqueueWriteBuffer (clear rows)", error))
        return false;

    // 2. The kernel for these rows only. The grid starts at row first_row (the global offset:
    //    get_global_id(1) in the kernel then counts from first_row) and is `rows` high, rounded
    //    up to whole work-groups (threads below the image return at once, as in gpu_render).
    const cl_int number = sample;
    if (!cl_ok(clSetKernelArg(S.kernel, 11, sizeof(cl_int), &number), "clSetKernelArg", error))
        return false;
    const size_t offset[2] = {0, size_t(first_row)};
    const size_t global[2] = {S.global[0], (size_t(rows) + S.local[1] - 1) / S.local[1] * S.local[1]};
    cl_event ev;
    if (!cl_ok(clEnqueueNDRangeKernel(S.cl.queue, S.kernel, 2, offset, global, S.local, 0, nullptr, &ev),
               "clEnqueueNDRangeKernel (render_samples)", error))
        return false;
    const cl_int wait = clWaitForEvents(1, &ev);
    cl_int status = CL_COMPLETE;
    clGetEventInfo(ev, CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(status), &status, nullptr);
    clReleaseEvent(ev);
    if (wait != CL_SUCCESS || status < 0) {
        error = "the kernel stopped with an error (OpenCL " + std::to_string(wait != CL_SUCCESS ? wait : status) + ")";
        return false;
    }

    // 3. The samples of these rows back to the host.
    samples.resize(size_t(rows) * size_t(S.width));
    return cl_ok(clEnqueueReadBuffer(S.cl.queue, S.samples, CL_TRUE, size_t(first_row) * row_bytes,
                                     size_t(rows) * row_bytes, samples.data(), 0, nullptr, nullptr),
                 "clEnqueueReadBuffer (samples)", error);
}

bool gpu_sampler::primary_hits(std::vector<float4>& hits, std::string& error) {
    if (!st) { error = "gpu_sampler::open was not called"; return false; }
    state& S = *st;
    // The whole image in one kernel start (one ray per pixel is fast), then the hits back. The
    // kernel writes every pixel, so the buffer needs no clearing.
    cl_event ev;
    if (!cl_ok(clEnqueueNDRangeKernel(S.cl.queue, S.hits_kernel, 2, nullptr, S.global, S.local, 0, nullptr, &ev),
               "clEnqueueNDRangeKernel (primary_hits)", error))
        return false;
    const cl_int wait = clWaitForEvents(1, &ev);
    cl_int status = CL_COMPLETE;
    clGetEventInfo(ev, CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(status), &status, nullptr);
    clReleaseEvent(ev);
    if (wait != CL_SUCCESS || status < 0) {
        error = "the kernel stopped with an error (OpenCL " + std::to_string(wait != CL_SUCCESS ? wait : status) + ")";
        return false;
    }
    const size_t pixels = size_t(S.width) * size_t(S.height);
    hits.resize(pixels);
    return cl_ok(clEnqueueReadBuffer(S.cl.queue, S.hits, CL_TRUE, 0, pixels * sizeof(float4), hits.data(),
                                     0, nullptr, nullptr),
                 "clEnqueueReadBuffer (hits)", error);
}
