#ifndef PARALLEL_RENDER_H
#define PARALLEL_RENDER_H
//==============================================================================================
// RENDERING THE WHOLE IMAGE: SEQUENTIAL, OPENMP OR std::thread  (Checkpoint 4)
//
// This is the ONE place where the image is split between threads. Every variant does the same
// work: for every row j it calls cam.render_row(j, world, &image[j * width], seed). Rows are
// independent and render_row() is thread-safe, so a variant only decides WHICH thread renders
// WHICH row. Because every row seeds its own random numbers, every correct variant produces
// exactly the same image as the sequential one; tools/benchmark.py checks this.
//
//   render_sequential  - one thread, row after row (the baseline)              [done]
//   render_openmp      - OpenMP                                                [Osoba 2]
//   render_threads     - std::thread                                           [Osoba 3]
//
// SIMD (Osoba 4) does not belong here: it speeds up the work inside render_row() (aabb::hit,
// vec3, ...) and is switched on at compile time, so it combines with every variant above.
//
// A variant that is not implemented yet returns false; raytracer then exits with code 3 and
// the benchmark script skips it.
//==============================================================================================

#include "rtweekend.h"

#include "camera.h"
#include "hittable.h"

#include <string>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

enum class render_mode { sequential, openmp, threads };

inline bool parse_render_mode(const std::string& name, render_mode& mode) {
    if      (name == "sequential") mode = render_mode::sequential;
    else if (name == "openmp")     mode = render_mode::openmp;
    else if (name == "threads")    mode = render_mode::threads;
    else return false;
    return true;
}

inline const char* render_mode_name(render_mode mode) {
    switch (mode) {
        case render_mode::openmp:  return "openmp";
        case render_mode::threads: return "threads";
        default:                   return "sequential";
    }
}


// Baseline: one thread renders all rows from top to bottom.
inline bool render_sequential(const camera& cam, const hittable& world,
                              std::vector<color>& image, unsigned seed) {
    const int width = cam.width(), height = cam.height();
    for (int j = 0; j < height; j++)
        cam.render_row(j, world, &image[size_t(j) * width], seed);
    return true;
}


// TODO Osoba 2 (OpenMP): split the rows between `threads` OpenMP threads, e.g.
//     #pragma omp parallel for num_threads(threads) schedule(dynamic, 1)
//     for (int j = 0; j < height; j++) cam.render_row(j, world, &image[size_t(j) * width], seed);
// and compare schedule(static), schedule(dynamic, chunk), schedule(guided).
// Guard the code with #ifdef _OPENMP so the project still builds without OpenMP (return false).

inline bool render_openmp(const camera& cam, const hittable& world,
                          std::vector<color>& image, int threads, unsigned seed) {

#ifdef _OPENMP

    const int width = cam.width();
    const int height = cam.height();

    const int thread_count =
        (threads > 0) ? threads : omp_get_max_threads();

    #pragma omp parallel for num_threads(thread_count) schedule(runtime)
    for (int j = 0; j < height; j++) {
        cam.render_row(j, world, &image[size_t(j) * width], seed);
    }

    return true;

#else

    return false;

#endif
}



// TODO Osoba 3 (std::thread): start `threads` std::thread workers that render the rows, e.g.
// a static split (thread k gets a fixed block of rows) and a dynamic one (threads take the next
// row from a std::atomic<int> counter, like animation.cc does), and compare them.
inline bool render_threads(const camera& cam, const hittable& world,
                           std::vector<color>& image, int threads, unsigned seed) {
    (void)cam; (void)world; (void)image; (void)threads; (void)seed;
    return false;
}


// Renders the whole image (linear colors, row 0 = top) with the chosen variant.
// `threads` is ignored by the sequential variant. Returns false if the variant is not available.
inline bool render_image(const camera& cam, const hittable& world, std::vector<color>& image,
                         render_mode mode, int threads, unsigned seed) {
    image.assign(size_t(cam.width()) * cam.height(), color(0,0,0));
    switch (mode) {
        case render_mode::openmp:  return render_openmp(cam, world, image, threads, seed);
        case render_mode::threads: return render_threads(cam, world, image, threads, seed);
        default:                   return render_sequential(cam, world, image, seed);
    }
}


#endif
