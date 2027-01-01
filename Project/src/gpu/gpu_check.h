#ifndef GPU_CHECK_H
#define GPU_CHECK_H
//==============================================================================================
// GEOMETRY CHECK: does the GPU see the same scene as the CPU? (--mode gpu --gpu-check FILE)
//
// The rendered images cannot be compared pixel by pixel: CPU and GPU use different random
// numbers, so their noise differs (the statistical comparison is in tools/compare_images.py).
// The first hit of the ray through the CENTER of a pixel, however, involves no randomness at
// all, so CPU and GPU must agree on it in (almost) every pixel:
//   - the same material, which also means the same object type and the same BVH traversal;
//   - the same distance t (up to float precision);
//   - the same normal.
// Only rays that graze an edge can differ, because the GPU computes in float and the CPU in
// double. The check prints the share of each case and writes a picture of the differences:
//   black   the same hit (or both miss)
//   blue    the same material, but t or the normal differ more than the float tolerance
//   red     different materials (a different object was hit)
//   white   one of them hits something, the other one nothing
//==============================================================================================

#include "gpu/gpu_export.h"
#include "gpu/gpu_render.h"
#include "make_dirs.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>


inline bool gpu_geometry_check(const hittable& world, const camera& cam, const gpu_scene& sc,
                               const gpu_options& opt, const std::string& picture,
                               std::string& error) {
    std::vector<float4> hits;
    std::vector<int> mats;
    gpu_stats st;
    if (!gpu_primary_hits(sc, opt, hits, mats, st, error)) return false;

    const int W = sc.params.width, H = sc.params.height;
    const auto t0 = std::chrono::steady_clock::now();       // time of the CPU side (one thread)
    long long same = 0, both_miss = 0, close_t = 0, other_mat = 0, hit_miss = 0;
    long long only_normal = 0;                               // of close_t: t equal, normal not
    double max_rel_t = 0;                                    // largest relative t difference
    std::vector<color> diff(size_t(W) * size_t(H), color(0, 0, 0));

    for (int j = 0; j < H; j++) {
        for (int i = 0; i < W; i++) {
            const size_t px = size_t(j) * size_t(W) + size_t(i);
            hit_record rec;
            const bool cpu_hit = world.hit(gpu_exporter::center_ray(cam, i, j), interval(0.001, infinity), rec);
            const bool gpu_hit = mats[px] >= 0;
            if (!cpu_hit && !gpu_hit) { both_miss++; continue; }
            if (cpu_hit != gpu_hit) { hit_miss++; diff[px] = color(1, 1, 1); continue; }

            std::map<const material*, int>::const_iterator it = sc.material_index.find(rec.mat);
            const int cpu_mat = it == sc.material_index.end() ? -2 : it->second;
            if (cpu_mat != mats[px]) { other_mat++; diff[px] = color(1, 0, 0); continue; }

            const double gpu_t = hits[px].w;
            const double rel_t = std::fabs(gpu_t - rec.t) / std::fmax(rec.t, 1e-9);
            const double cos_n = rec.normal.x() * hits[px].x + rec.normal.y() * hits[px].y +
                                 rec.normal.z() * hits[px].z;
            if (rel_t < 1e-3 && cos_n > 0.999) {
                same++;
                max_rel_t = std::fmax(max_rel_t, rel_t);
            } else {
                close_t++;
                if (rel_t < 1e-3) only_normal++;              // another face at an edge
                diff[px] = color(0.2, 0.4, 1.0);
            }
        }
    }

    const double cpu_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double n = double(W) * double(H);
    std::fprintf(stderr, "Geometry check CPU vs GPU, %dx%d center rays:\n", W, H);
    std::fprintf(stderr, "  GPU kernel + readback %.4f s (%.1f million rays/s), CPU 1 thread %.3f s (%.2f million rays/s)\n",
                 st.launches_s, n / st.launches_s * 1e-6, cpu_s, n / cpu_s * 1e-6);
    std::fprintf(stderr, "  same hit (material, t, normal)  %10lld  %8.4f %%   (largest relative t difference %.2e)\n",
                 same, 100.0 * same / n, max_rel_t);
    std::fprintf(stderr, "  both miss (sky)                 %10lld  %8.4f %%\n", both_miss, 100.0 * both_miss / n);
    std::fprintf(stderr, "  same material, t/normal differ  %10lld  %8.4f %%   (%lld of them: same t, other normal)\n",
                 close_t, 100.0 * close_t / n, only_normal);
    std::fprintf(stderr, "  different material              %10lld  %8.4f %%\n", other_mat, 100.0 * other_mat / n);
    std::fprintf(stderr, "  hit on one side, miss on other  %10lld  %8.4f %%\n", hit_miss, 100.0 * hit_miss / n);
    std::fprintf(stderr, "  agreement                                   %8.4f %%\n", 100.0 * (same + both_miss) / n);

    if (picture != "none") {
        make_parent_dirs(picture);
        std::ofstream f(picture.c_str());
        f << "P3\n" << W << ' ' << H << "\n255\n";
        for (size_t px = 0; px < diff.size(); px++)
            f << int(255 * diff[px].x()) << ' ' << int(255 * diff[px].y()) << ' '
              << int(255 * diff[px].z()) << '\n';
        if (!f) { error = "could not write " + picture; return false; }
        std::fprintf(stderr, "  picture of the differences: %s\n", picture.c_str());
    }
    return true;
}

#endif
