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
//   render_openmp_tiles - OpenMP over square tiles, dynamic schedule           [alternative]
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

#include <algorithm>
#include <string>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif


enum class render_mode { sequential, openmp, threads, openmp_tiles };

inline bool parse_render_mode(const std::string& name, render_mode& mode) {
    if      (name == "sequential") mode = render_mode::sequential;
    else if (name == "openmp")     mode = render_mode::openmp;
    else if (name == "threads")    mode = render_mode::threads;
    else if (name == "openmp-tiles") mode = render_mode::openmp_tiles;
    else return false;
    return true;
}

inline const char* render_mode_name(render_mode mode) {
    switch (mode) {
        case render_mode::openmp:  return "openmp";
        case render_mode::threads: return "threads";
        case render_mode::openmp_tiles: return "openmp-tiles";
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


// OpenMP over ROWS (as on branch PRS-ZD-01). Same image as the sequential version.
inline bool render_openmp(const camera& cam, const hittable& world,
                          std::vector<color>& image, int threads, unsigned seed) {
    // Colleague's version (branch PRS-ZD-01): rows, schedule chosen at run time with
    // OMP_SCHEDULE (e.g. "static", "dynamic,1", "guided").
#ifdef _OPENMP
    const int width = cam.width(), height = cam.height();
    #pragma omp parallel for num_threads(threads) schedule(runtime)
    for (int j = 0; j < height; j++)
        cam.render_row(j, world, &image[size_t(j) * width], seed);
    return true;
#else
    (void)cam; (void)world; (void)image; (void)threads; (void)seed;
    return false;
#endif
}


// OpenMP over square TILES instead of rows (alternative to render_openmp).
// The image is cut into tile x tile pixel blocks; threads take the next tile dynamically
// (schedule(dynamic, 1)), so a thread that got cheap tiles (sky) simply takes more of them.
// Compared with rows: a tile is a compact area of the image, so its rays visit similar BVH
// nodes and objects (better cache use), and there are many more, smaller work units, so the
// load is better balanced at the end of the image. Each tile has its own seed, so the image
// is the same for every thread count (but differs from the row-based modes by noise only).
inline bool render_openmp_tiles(const camera& cam, const hittable& world,
                                std::vector<color>& image, int threads, int tile,
                                unsigned seed) {
#ifdef _OPENMP
    const int width = cam.width(), height = cam.height();
    if (tile <= 0) tile = 32;
    const int tiles_x = (width  + tile - 1) / tile;
    const int tiles_y = (height + tile - 1) / tile;
    const int tiles   = tiles_x * tiles_y;
    color* out = image.data();

    #pragma omp parallel for num_threads(threads) schedule(dynamic, 1)
    for (int t = 0; t < tiles; t++) {
        const int x0 = (t % tiles_x) * tile, y0 = (t / tiles_x) * tile;
        cam.render_tile(x0, y0, std::min(x0 + tile, width), std::min(y0 + tile, height),
                        t, world, out, seed);
    }
    return true;
#else
    (void)cam; (void)world; (void)image; (void)threads; (void)tile; (void)seed;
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
                         render_mode mode, int threads, unsigned seed, int tile = 32) {
    image.assign(size_t(cam.width()) * cam.height(), color(0,0,0));
    switch (mode) {
        case render_mode::openmp:  return render_openmp(cam, world, image, threads, seed);
        case render_mode::threads: return render_threads(cam, world, image, threads, seed);
        case render_mode::openmp_tiles:
            return render_openmp_tiles(cam, world, image, threads, tile, seed);
        default:                   return render_sequential(cam, world, image, seed);
    }
}


#endif
