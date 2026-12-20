#ifndef PARALLEL_RENDER_H
#define PARALLEL_RENDER_H
//==============================================================================================
// RENDERING THE WHOLE IMAGE: SEQUENTIAL OR OPENMP  (Checkpoint 4)
//
// This is the ONE place where the image is split between threads. Every variant does the same
// work: for every row j it calls cam.render_row(j, world, &image[j * width], seed). Rows are
// independent and render_row() is thread-safe, so a variant only decides WHICH thread renders
// WHICH row. Because every row seeds its own random numbers, every correct variant produces
// exactly the same image as the sequential one; tools/benchmark_raytracer.py checks this.
//
//   render_sequential  - one thread, row after row (the baseline)
//   render_openmp      - OpenMP, rows split by OMP_SCHEDULE (dynamic,1 if it is not set)
//
// A hand-written std::thread variant (static / dynamic / guided, rows or tiles) was measured
// too: it was never faster than OpenMP, so only OpenMP is kept (see README.md).
//
// SIMD (Osoba 4) does not belong here: it speeds up the work inside render_row() (aabb::hit,
// vec3, ...) and is switched on at compile time, so it combines with every variant above.
//
// A variant that is not available (openmp in a build without OpenMP) returns false; raytracer
// then exits with code 3 and the benchmark script skips it.
//==============================================================================================

#include "rtweekend.h"

#include "camera.h"
#include "hittable.h"

#include <cstdlib>
#include <string>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

enum class render_mode { sequential, openmp };

inline bool parse_render_mode(const std::string& name, render_mode& mode) {
    if      (name == "sequential") mode = render_mode::sequential;
    else if (name == "openmp")     mode = render_mode::openmp;
    else return false;
    return true;
}

inline const char* render_mode_name(render_mode mode) {
    return mode == render_mode::openmp ? "openmp" : "sequential";
}


// Baseline: one thread renders all rows from top to bottom.
inline bool render_sequential(const camera& cam, const hittable& world,
                              std::vector<color>& image, unsigned seed) {
    const int width = cam.width(), height = cam.height();
    for (int j = 0; j < height; j++)
        cam.render_row(j, world, &image[size_t(j) * width], seed);
    return true;
}


// True if the environment variable OMP_SCHEDULE is set (and not empty).
// (MSVC warns about getenv and prefers _dupenv_s, which other compilers do not have.)
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
inline bool omp_schedule_is_set() {
    const char* value = std::getenv("OMP_SCHEDULE");
    return value != nullptr && value[0] != '\0';
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif


// OpenMP (Osoba 2): the rows are split between `threads` OpenMP threads (0 = all of them).
// If OMP_SCHEDULE is set, schedule(runtime) takes the schedule from it (static, dynamic,c or
// guided,c). If it is not set, the rows are split by schedule(dynamic, 1): without it the
// runtime would use static, one block of height/T rows per thread, and the threads with the
// cheap background rows at the top of the image would wait for the others (Checkpoint 5).
// MSVC's OpenMP 2.0 has no omp_set_schedule(), so there are two loops (as in interactive.cc).
// The work units are whole rows: square tiles were measured too and were slower.
// Without OpenMP the project still builds, and this variant returns false.
inline bool render_openmp(const camera& cam, const hittable& world,
                          std::vector<color>& image, int threads, unsigned seed) {

#ifdef _OPENMP

    const int width = cam.width();
    const int height = cam.height();

    const int thread_count =
        (threads > 0) ? threads : omp_get_max_threads();

    if (omp_schedule_is_set()) {
        #pragma omp parallel for num_threads(thread_count) schedule(runtime)
        for (int j = 0; j < height; j++)
            cam.render_row(j, world, &image[size_t(j) * width], seed);
    } else {
        #pragma omp parallel for num_threads(thread_count) schedule(dynamic, 1)
        for (int j = 0; j < height; j++)
            cam.render_row(j, world, &image[size_t(j) * width], seed);
    }

    return true;

#else

    (void)cam; (void)world; (void)image; (void)threads; (void)seed;
    return false;

#endif
}


// Renders the whole image (linear colors, row 0 = top) with the chosen variant.
// `threads` is ignored by the sequential variant. Returns false if the variant is not available.
inline bool render_image(const camera& cam, const hittable& world, std::vector<color>& image,
                         render_mode mode, int threads, unsigned seed) {
    image.assign(size_t(cam.width()) * cam.height(), color(0,0,0));
    switch (mode) {
        case render_mode::openmp: return render_openmp(cam, world, image, threads, seed);
        default:                  return render_sequential(cam, world, image, seed);
    }
}


#endif
