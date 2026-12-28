#ifndef WALK_RENDER_H
#define WALK_RENDER_H
//==============================================================================================
// RENDERING OF THE WALKTHROUGH: accumulation, reprojection, denoising, post-processing and the
// display warp. Everything works on the CPU (OpenMP over rows, or one thread).
//
// frame_buffer   per pixel: the sum of the path-traced samples, their count and the sum of
//                their squared luminance (for the noise estimate), plus a G-buffer of the ray
//                through the pixel center: world position, normal, base color and distance.
//
// reproject()    after the camera moved, every pixel of the new view looks up where its
//                surface point was in the old image (motion vector) and takes the old average
//                from there (bilinear, only from neighbours that saw the same surface). The
//                number of old samples is capped, so new samples replace them quickly. Works
//                between different resolutions (the walkthrough renders at half resolution
//                while moving and at full resolution when standing still).
//
// downsample_gbuffer(), upsample_lighting()   full-resolution geometry while moving: the
//                G-buffer is traced at full resolution (primary rays are cheap), the path
//                tracing runs at half resolution, and the lighting is then brought back to full
//                resolution with a joint bilateral filter guided by the full-resolution
//                G-buffer (Kopf et al., 2007). What the primary ray sees directly (neon, lit
//                windows, rooms behind the glass, the sky, the haze in front of a surface) is
//                taken exactly from the full-resolution G-buffer, only the rest of the light is
//                interpolated. Edges, signs and textures stay sharp; only the soft lighting is
//                at half resolution.
//
// render_samples()  one sample for a subset of the pixels (every pixel, a checkerboard or one
//                pixel of every 2x2 block, changing from frame to frame), and always for pixels
//                that have no samples yet (newly visible parts). Each row restarts the random
//                generator from (frame, row), so the result does not depend on the number of
//                threads.
//
// denoise()      edge-avoiding a-trous wavelet filter in the spirit of SVGF (Schied et al.,
//                2017): 4 passes of a 3x3 kernel with holes of 1, 2, 4, 8 pixels. A neighbour
//                counts only if it lies on the same surface (normal, plane distance, base
//                color) and if its brightness differs by less than a few times the estimated
//                noise of the pixel. Noisy pixels are smoothed a lot, converged pixels and
//                noise-free details (neon tubes, signs, rooms behind windows) stay sharp.
//
// post_frame()   exposure, bloom, contrast, ACES tone map, grading, vignette (postprocess.h).
//
// warp()         the display runs faster than the renderer: the last finished image is
//                splatted into the CURRENT camera every time the window is redrawn, using the
//                world position of every pixel (like "reprojection" in VR headsets), so
//                turning and moving are smooth even when a new image is ready only a few
//                times per second.
//==============================================================================================

#include "rtweekend.h"
#include "hittable.h"
#include "path_tracer.h"
#include "postprocess.h"
#include "walk_camera.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif


inline double walk_lum(const color& c) { return 0.2126 * c.x() + 0.7152 * c.y() + 0.0722 * c.z(); }

// Seed of row j in frame f (splitmix32 of both).
inline unsigned walk_seed(unsigned frame, int row) {
    unsigned z = frame * 0x9E3779B9u + unsigned(row) * 0x85EBCA6Bu + 0x6A09E667u;
    z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13)) * 0xC2B2AE35u;
    return z ^ (z >> 16);
}

inline bool walk_thread0() {
#ifdef _OPENMP
    return omp_get_thread_num() == 0;
#else
    return true;
#endif
}


//----------------------------------------------------------------------------------------------
// Accumulation buffer with G-buffer
//----------------------------------------------------------------------------------------------
struct frame_buffer {
    int       w = 0, h = 0;
    pinhole   cam;
    view_pose pose;
    std::vector<color>  sum;    // sum of the samples
    std::vector<float>  lum2;   // sum of the squared (clamped) luminance of the samples
    std::vector<float>  count;  // number of samples (fractional after a reprojection)
    std::vector<point3> pos;    // G-buffer: first hit of the center ray (far point for sky)
    std::vector<vec3>   nrm;    //           normal there, facing the camera
    std::vector<color>  alb;    //           base color (material::albedo_hint)
    std::vector<float>  dist;   //           distance from the eye (huge for sky)
    std::vector<char>   hit;    //           1 = surface, 0 = sky
    std::vector<color>  emis;   //           what the primary ray sees directly (emission, sky,
                                //           haze); only in buffers made with_emission

    void resize(int width, int height, bool with_emission = false) {
        w = width; h = height;
        size_t n = size_t(w) * h;
        if (with_emission) emis.assign(n, color(0, 0, 0));
        else emis.clear();
        sum.assign(n, color(0, 0, 0));
        lum2.assign(n, 0.0f);
        count.assign(n, 0.0f);
        pos.assign(n, point3());
        nrm.assign(n, vec3());
        alb.assign(n, color(1, 1, 1));
        dist.assign(n, 0.0f);
        hit.assign(n, 0);
    }

    void clear_samples() {
        std::fill(sum.begin(), sum.end(), color(0, 0, 0));
        std::fill(lum2.begin(), lum2.end(), 0.0f);
        std::fill(count.begin(), count.end(), 0.0f);
    }

    double min_count() const {
        return count.empty() ? 0.0 : double(*std::min_element(count.begin(), count.end()));
    }

    double mean_count() const {
        double s = 0;
        for (float c : count) s += c;
        return count.empty() ? 0.0 : s / double(count.size());
    }

    color mean(size_t k) const { return count[k] > 0 ? sum[k] / double(count[k]) : color(0, 0, 0); }
};


// What the path tracer adds at the first hit before any bounce: the emission of the surface
// and the haze in front of it (trace_path in path_tracer.h does the same), or the sky.
inline color primary_light(const ray& r, bool hit, const hit_record& rec, double dist,
                           const scene_lighting& L) {
    vec3 d = unit_vector(r.direction());
    if (!hit) return L.sky ? L.sky->radiance(d, true, 0) : color(0, 0, 0);
    color e = rec.mat->emitted_ray(r, rec);
    if (L.sky && L.sky->haze_density > 0) {
        double T = std::exp(-L.sky->haze_density * dist);
        return T * e + (1 - T) * L.sky->haze_color(d);
    }
    return e;
}

// Sets the camera and traces the center ray of every pixel (the G-buffer). With `light`
// and a buffer made with_emission it also stores primary_light(). `service` (if given) is
// called by the main thread after each of its rows (to keep the window responsive).
inline void build_gbuffer(frame_buffer& fb, const view_pose& pose, const hittable& world,
                          double aperture, double focus_dist, bool parallel,
                          const scene_lighting* light = nullptr,
                          const std::function<void()>& service = std::function<void()>()) {
    const bool want_emis = light && !fb.emis.empty();
    fb.pose = pose;
    fb.cam.setup(pose, fb.w, fb.h);
    fb.cam.aperture = aperture;
    fb.cam.focus_dist = focus_dist;
    const int w = fb.w, h = fb.h;
    (void)parallel;
    #pragma omp parallel for schedule(dynamic, 4) if(parallel)
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            ray r = fb.cam.center_ray(i, j);
            hit_record rec;
            double dlen = r.direction().length();
            if (world.hit(r, interval(0.001, infinity), rec)) {
                fb.pos[k] = rec.p;
                fb.nrm[k] = rec.normal;
                fb.alb[k] = rec.mat->albedo_hint(rec);
                fb.dist[k] = float(rec.t * dlen);
                fb.hit[k] = 1;
                if (want_emis) fb.emis[k] = primary_light(r, true, rec, rec.t * dlen, *light);
            } else {
                vec3 d = r.direction() / dlen;
                fb.pos[k] = fb.cam.eye + 1e7 * d;
                fb.nrm[k] = -d;
                fb.alb[k] = color(1, 1, 1);
                fb.dist[k] = 1e7f;
                fb.hit[k] = 0;
                if (want_emis) fb.emis[k] = primary_light(r, false, rec, 0, *light);
            }
        }
        if (service && walk_thread0()) service();
    }
}


// The half-resolution G-buffer taken from the full-resolution one `g` (lo.w = g.w / 2,
// lo.h = g.h / 2). The half-resolution camera has its pixel centers shifted by a quarter
// pixel, so that pixel (i, j) looks exactly through pixel (2i+1, 2j+1) of `g`: position,
// normal and distance come from there. Base color and primary light are the averages over
// the area of the pixel (weights 1-2-1 over 3x3 full pixels), because the samples of the
// path tracer are spread over that whole area.
inline void downsample_gbuffer(const frame_buffer& g, frame_buffer& lo, bool parallel) {
    lo.pose = g.pose;
    lo.cam.setup(g.pose, lo.w, lo.h);
    lo.cam.shift = 0.25;
    lo.cam.aperture = 0;
    lo.cam.focus_dist = g.cam.focus_dist;
    const int w = lo.w, h = lo.h, gw = g.w, gh = g.h;
    const bool emis = !lo.emis.empty() && !g.emis.empty();
    (void)parallel;
    #pragma omp parallel for schedule(static) if(parallel)
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            size_t c = size_t(std::min(2 * j + 1, gh - 1)) * gw + std::min(2 * i + 1, gw - 1);
            lo.pos[k] = g.pos[c];
            lo.nrm[k] = g.nrm[c];
            lo.dist[k] = g.dist[c];
            lo.hit[k] = g.hit[c];
            color a(0, 0, 0), e(0, 0, 0);
            double ws = 0;
            for (int b = 0; b <= 2; b++)
                for (int a2 = 0; a2 <= 2; a2++) {
                    int x = std::min(2 * i + a2, gw - 1), y = std::min(2 * j + b, gh - 1);
                    double wt = (a2 == 1 ? 2.0 : 1.0) * (b == 1 ? 2.0 : 1.0);
                    size_t q = size_t(y) * gw + x;
                    a += wt * g.alb[q];
                    if (emis) e += wt * g.emis[q];
                    ws += wt;
                }
            lo.alb[k] = a / ws;
            if (emis) lo.emis[k] = e / ws;
        }
    }
}


// Brings the half-resolution lighting `lo_img` (the denoised image of `lo`) to the full
// resolution of `g` (made by build_gbuffer with emission, `lo` by downsample_gbuffer from it).
// For every full pixel: the light that is not primary light (lo_img - lo.emis) of the 4x4
// nearest half-resolution pixels, weighted by distance and by how well each lies on the same
// surface (sky/surface, normal, distance from the plane of the pixel, base color); multiplied
// by the ratio of the pixel's own base color to the interpolated one (texture detail, limited
// to 0.6..1.6, because reflections do not follow the base color); plus the exact primary
// light of the full pixel.
inline void upsample_lighting(const frame_buffer& lo, const std::vector<color>& lo_img,
                              const frame_buffer& g, std::vector<color>& out, bool parallel) {
    const int w = g.w, h = g.h, lw = lo.w, lh = lo.h;
    out.resize(size_t(w) * h);
    const double pix_angle = 2 * lo.cam.tan_half / lh;   // angle of one half-res pixel
    const double sigma_alb = 0.3;
    (void)parallel;
    #pragma omp parallel for schedule(static) if(parallel)
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            size_t k = size_t(y) * w + x;
            // Position in half-resolution pixels (full pixel 2i+1 is half pixel i).
            double lx = (x - 1) * 0.5, ly = (y - 1) * 0.5;
            int i0 = int(std::floor(lx)), j0 = int(std::floor(ly));
            const bool   hk = g.hit[k] != 0;
            const vec3   nk = g.nrm[k];
            const point3 pk = g.pos[k];
            const color  ak = g.alb[k];
            const double plane_tol = 3.0 * g.dist[k] * pix_angle + 0.005;
            color  rsum(0, 0, 0), asum(0, 0, 0);
            double wsum = 0;
            double best = -1;
            size_t best_q = 0;
            for (int b = -1; b <= 2; b++) {
                int j = j0 + b;
                if (j < 0 || j >= lh) continue;
                double wy = 1.5 - std::fabs(ly - j);
                if (wy <= 0) continue;
                for (int a = -1; a <= 2; a++) {
                    int i = i0 + a;
                    if (i < 0 || i >= lw) continue;
                    double wx = 1.5 - std::fabs(lx - i);
                    if (wx <= 0) continue;
                    size_t q = size_t(j) * lw + i;
                    if ((lo.hit[q] != 0) != hk) continue;
                    double geo = 1;
                    if (hk) {
                        double nd = dot(nk, lo.nrm[q]);
                        if (nd <= 0) continue;
                        nd *= nd; nd *= nd; nd *= nd;             // ^8
                        double pd = std::fabs(dot(nk, lo.pos[q] - pk)) / plane_tol;
                        double score = nd / (1 + pd);
                        if (score > best) { best = score; best_q = q; }
                        const color& aq = lo.alb[q];
                        double ad = std::fabs(ak.x() - aq.x()) + std::fabs(ak.y() - aq.y()) +
                                    std::fabs(ak.z() - aq.z());
                        double x = pd + ad / sigma_alb;
                        if (x > 14) continue;                    // weight below 1e-6
                        geo = nd * std::exp(-x);
                    }
                    double wt = wx * wy * geo;
                    if (wt < 1e-8) continue;
                    color r = lo_img[q] - lo.emis[q];
                    r = color(std::max(0.0, r.x()), std::max(0.0, r.y()), std::max(0.0, r.z()));
                    rsum += wt * r;
                    asum += wt * lo.alb[q];
                    wsum += wt;
                }
            }
            color rest(0, 0, 0);
            if (wsum > 1e-6) {
                rest = rsum / wsum;
                color am = asum / wsum;
                double f[3];
                for (int c = 0; c < 3; c++)
                    f[c] = std::max(0.6, std::min(1.6, (ak[c] + 0.1) / (am[c] + 0.1)));
                rest = color(rest.x() * f[0], rest.y() * f[1], rest.z() * f[2]);
            } else if (best > 0) {
                // No neighbour on the same surface (a thin pole, a palm leaf): the one that
                // fits best.
                color r = lo_img[best_q] - lo.emis[best_q];
                rest = color(std::max(0.0, r.x()), std::max(0.0, r.y()), std::max(0.0, r.z()));
            }
            out[k] = rest + g.emis[k];
        }
    }
}


// Fills the samples of `nb` (whose G-buffer is ready) from the old buffer `ob`. Every pixel
// keeps at most `cap` old samples. Returns the fraction of pixels that found history.
inline double reproject(frame_buffer& nb, const frame_buffer& ob, double cap, bool parallel) {
    const int w = nb.w, h = nb.h;
    long found = 0;
    (void)parallel;
    #pragma omp parallel for schedule(dynamic, 4) reduction(+:found) if(parallel)
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            nb.sum[k] = color(0, 0, 0);
            nb.lum2[k] = 0;
            nb.count[k] = 0;
            double px, py, depth;
            if (!ob.cam.project(nb.pos[k], px, py, depth)) continue;
            int x0 = int(std::floor(px)), y0 = int(std::floor(py));
            double fx = px - x0, fy = py - y0;
            double wsum = 0, csum = 0, m2 = 0;
            color msum(0, 0, 0);
            const double tol = 0.015 * nb.dist[k] + 0.02;
            for (int b = 0; b < 2; b++) {
                for (int a = 0; a < 2; a++) {
                    int x = x0 + a, y = y0 + b;
                    if (x < 0 || y < 0 || x >= ob.w || y >= ob.h) continue;
                    size_t o = size_t(y) * ob.w + x;
                    if (ob.count[o] <= 0 || ob.hit[o] != nb.hit[k]) continue;
                    if (nb.hit[k]) {
                        if ((ob.pos[o] - nb.pos[k]).length_squared() > tol * tol) continue;
                        if (dot(ob.nrm[o], nb.nrm[k]) < 0.8) continue;
                    }
                    double wt = (a ? fx : 1 - fx) * (b ? fy : 1 - fy);
                    if (wt <= 0) continue;
                    double c = ob.count[o];
                    msum += wt * (ob.sum[o] / c);
                    m2   += wt * (ob.lum2[o] / c);
                    csum += wt * c;
                    wsum += wt;
                }
            }
            if (wsum < 0.05) continue;
            double c = std::min(csum / wsum, cap);
            if (c <= 0) continue;
            nb.sum[k]   = msum * (c / wsum);
            nb.lum2[k]  = float(m2 / wsum * c);
            nb.count[k] = float(c);
            found++;
        }
    }
    return double(found) / (double(w) * h);
}


//----------------------------------------------------------------------------------------------
// Path-traced samples
//----------------------------------------------------------------------------------------------
struct sample_job {
    const hittable*       world = nullptr;
    const scene_lighting* lighting = nullptr;
    int                   depth = 10;
    int                   subset = 1;      // 1 = every pixel, 2 = checkerboard, 4 = 1 of 2x2
    unsigned              frame = 0;
    float                 lum_clamp = 64;  // only for the noise estimate
};

inline bool in_subset(int i, int j, unsigned frame, int subset) {
    if (subset <= 1) return true;
    if (subset == 2) return ((i + j + int(frame)) & 1) == 0;
    static const int order[4] = {0, 3, 1, 2};
    return ((i & 1) + 2 * (j & 1)) == order[frame & 3];
}

// Adds one sample to the pixels of the subset (and to every pixel without samples).
// `service` is called by the main thread (OpenMP thread 0) after each of its rows; if it
// returns true, the remaining rows are skipped (the samples already added stay valid).
// Returns true if the frame was stopped early.
inline bool render_samples(frame_buffer& fb, const sample_job& job, bool parallel,
                           const std::function<bool()>& service) {
    const int w = fb.w, h = fb.h;
    std::atomic<bool> stop(false);
    (void)parallel;
    #pragma omp parallel for schedule(dynamic, 1) if(parallel)
    for (int j = 0; j < h; j++) {
        if (stop.load(std::memory_order_relaxed)) continue;
        rtw_seed(walk_seed(job.frame, j));
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            if (fb.count[k] > 0 && !in_subset(i, j, job.frame, job.subset)) continue;
            ray r = fb.cam.sample_ray(i, j);
            color c = trace_path(r, job.depth, *job.world, *job.lighting);
            if (!(c.x() >= 0 && c.y() >= 0 && c.z() >= 0 && c.x() < 1e30 && c.y() < 1e30 && c.z() < 1e30))
                continue;                                       // NaN / inf guard
            float l = std::min(float(walk_lum(c)), job.lum_clamp);
            fb.sum[k] += c;
            fb.lum2[k] += l * l;
            fb.count[k] += 1;
        }
        if (service && walk_thread0() && service()) stop.store(true);
    }
    return stop.load();
}


//----------------------------------------------------------------------------------------------
// Denoiser
//----------------------------------------------------------------------------------------------
struct denoise_settings {
    int    iterations = 4;
    double sigma_lum  = 4.0;    // allowed brightness difference, in noise standard deviations
    double sigma_alb  = 0.12;   // allowed base color difference (sum of |dr|+|dg|+|db|)
    float  lum_clamp  = 64;
};

inline double pow32(double x) { x *= x; x *= x; x *= x; x *= x; return x * x; }

inline void denoise(const frame_buffer& fb, std::vector<color>& out, const denoise_settings& ds,
                    bool parallel) {
    const int w = fb.w, h = fb.h;
    const size_t n = size_t(w) * h;
    std::vector<color> c0(n), c1(n);
    std::vector<float> v0(n), v1(n);
    const double pix_angle = 2 * fb.cam.tan_half / h;   // angle of one pixel (radians, approx.)
    (void)parallel;

    // Mean and variance of the mean.
    #pragma omp parallel for schedule(static) if(parallel)
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            double c = fb.count[k];
            if (c <= 0) { c0[k] = color(0, 0, 0); v0[k] = 1e6f; continue; }
            c0[k] = fb.sum[k] / c;
            double l = std::min(walk_lum(c0[k]), double(ds.lum_clamp));
            double var = std::max(0.0, fb.lum2[k] / c - l * l);
            v0[k] = float(var / c);
        }

    // Few samples: the per-pixel estimate is unreliable, use the spread of the neighbours on the
    // same surface (5x5) instead, if it is larger.
    #pragma omp parallel for schedule(static) if(parallel)
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            if (fb.count[k] >= 4 || fb.count[k] <= 0) { v1[k] = v0[k]; continue; }
            double s = 0, s2 = 0, ws = 0;
            for (int b = -2; b <= 2; b++)
                for (int a = -2; a <= 2; a++) {
                    int x = i + a, y = j + b;
                    if (x < 0 || y < 0 || x >= w || y >= h) continue;
                    size_t q = size_t(y) * w + x;
                    if (fb.count[q] <= 0 || fb.hit[q] != fb.hit[k]) continue;
                    if (fb.hit[k] && dot(fb.nrm[q], fb.nrm[k]) < 0.9) continue;
                    double l = std::min(walk_lum(c0[q]), double(ds.lum_clamp));
                    s += l; s2 += l * l; ws += 1;
                }
            double var_s = ws > 1 ? std::max(0.0, s2 / ws - (s / ws) * (s / ws)) : 0.0;
            v1[k] = float(std::max(double(v0[k]), var_s));
        }
    v0.swap(v1);

    static const double kern[3] = {0.25, 0.5, 0.25};
    for (int it = 0; it < ds.iterations; it++) {
        const int step = 1 << it;
        #pragma omp parallel for schedule(static) if(parallel)
        for (int j = 0; j < h; j++) {
            for (int i = 0; i < w; i++) {
                size_t k = size_t(j) * w + i;
                if (fb.count[k] <= 0) { c1[k] = c0[k]; v1[k] = v0[k]; continue; }
                // Variance prefiltered with a small 3x3 blur (more stable edge test).
                double gv = 0, gw = 0;
                for (int b = -1; b <= 1; b++)
                    for (int a = -1; a <= 1; a++) {
                        int x = i + a, y = j + b;
                        if (x < 0 || y < 0 || x >= w || y >= h) continue;
                        size_t q = size_t(y) * w + x;
                        double kw = kern[a + 1] * kern[b + 1];
                        gv += kw * v0[q]; gw += kw;
                    }
                gv /= gw;
                const double lp = walk_lum(c0[k]);
                const double inv_lum = 1.0 / (ds.sigma_lum * std::sqrt(std::max(gv, 0.0)) + 1e-5);
                const bool   hk = fb.hit[k] != 0;
                const vec3   nk = fb.nrm[k];
                const point3 pk = fb.pos[k];
                const color  ak = fb.alb[k];
                const double plane_tol = 2.0 * fb.dist[k] * pix_angle * step + 0.003;
                double wsum = 0, vsum = 0;
                color  csum(0, 0, 0);
                for (int b = -1; b <= 1; b++) {
                    for (int a = -1; a <= 1; a++) {
                        int x = i + a * step, y = j + b * step;
                        if (x < 0 || y < 0 || x >= w || y >= h) continue;
                        size_t q = size_t(y) * w + x;
                        double wt = kern[a + 1] * kern[b + 1];
                        if (q != k) {
                            if (fb.count[q] <= 0 || (fb.hit[q] != 0) != hk) continue;
                            if (hk) {
                                double nd = dot(nk, fb.nrm[q]);
                                if (nd <= 0) continue;
                                double pd = std::fabs(dot(nk, fb.pos[q] - pk));
                                const color& aq = fb.alb[q];
                                double ad = std::fabs(ak.x() - aq.x()) + std::fabs(ak.y() - aq.y()) +
                                            std::fabs(ak.z() - aq.z());
                                wt *= pow32(nd) * std::exp(-pd / plane_tol - ad / ds.sigma_alb);
                            }
                            wt *= std::exp(-std::fabs(lp - walk_lum(c0[q])) * inv_lum);
                            if (wt < 1e-6) continue;
                        }
                        csum += wt * c0[q];
                        vsum += wt * wt * v0[q];
                        wsum += wt;
                    }
                }
                c1[k] = csum / wsum;
                v1[k] = float(vsum / (wsum * wsum));
            }
        }
        c0.swap(c1);
        v0.swap(v1);
    }
    out.swap(c0);
}


//----------------------------------------------------------------------------------------------
// Post-processing (parallel version of postprocess.h, same look)
//----------------------------------------------------------------------------------------------
inline void walk_blur(std::vector<color>& img, int w, int h, bool parallel) {
    static const double k[5] = {0.2270, 0.1945, 0.1216, 0.0540, 0.0162};
    std::vector<color> tmp(img.size());
    (void)parallel;
    #pragma omp parallel for schedule(static) if(parallel)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            color s = k[0] * img[size_t(y) * w + x];
            for (int i = 1; i < 5; i++) {
                int xa = x - i < 0 ? 0 : x - i, xb = x + i >= w ? w - 1 : x + i;
                s += k[i] * (img[size_t(y) * w + xa] + img[size_t(y) * w + xb]);
            }
            tmp[size_t(y) * w + x] = s;
        }
    #pragma omp parallel for schedule(static) if(parallel)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            color s = k[0] * tmp[size_t(y) * w + x];
            for (int i = 1; i < 5; i++) {
                int ya = y - i < 0 ? 0 : y - i, yb = y + i >= h ? h - 1 : y + i;
                s += k[i] * (tmp[size_t(ya) * w + x] + tmp[size_t(yb) * w + x]);
            }
            img[size_t(y) * w + x] = s;
        }
}

// HDR image -> sRGB bytes, with exposure, bloom and the grading of postprocess.h.
inline void post_frame(std::vector<color> img, int w, int h, const post_settings& ps,
                       std::vector<unsigned char>& rgb, bool parallel) {
    const size_t n = size_t(w) * h;
    rgb.resize(n * 3);
    (void)parallel;
    #pragma omp parallel for schedule(static) if(parallel)
    for (long i = 0; i < long(n); i++) img[size_t(i)] = ps.exposure * img[size_t(i)];

    // Bloom and grading in one pass over the full image at the end (the bloom levels are
    // added in the same order as in postprocess.h).
    static const double weights[5] = {0.30, 0.25, 0.20, 0.15, 0.10};
    std::vector<color> levels[5];
    int lws[5] = {0, 0, 0, 0, 0}, lhs[5] = {0, 0, 0, 0, 0};
    const bool bloom = ps.bloom_strength > 0;
    if (bloom) {
        std::vector<color> cur(n);
        #pragma omp parallel for schedule(static) if(parallel)
        for (long i = 0; i < long(n); i++) {
            color c = img[size_t(i)];
            double lum = walk_lum(c);
            double kk = lum > 0 ? std::max(0.0, lum - ps.bloom_threshold) / lum : 0;
            color b = kk * c;
            double bl = walk_lum(b);
            if (bl > 40) b = b * (40 / bl);
            cur[size_t(i)] = b;
        }
        int lw = w, lh = h;
        const std::vector<color>* src = &cur;
        for (int lv = 0; lv < 5; lv++) {
            int nw = std::max(1, lw / 2), nh = std::max(1, lh / 2);
            std::vector<color>& down = levels[lv];
            down.resize(size_t(nw) * nh);
            const std::vector<color>& up = *src;
            #pragma omp parallel for schedule(static) if(parallel)
            for (int y = 0; y < nh; y++)
                for (int x = 0; x < nw; x++) {
                    int x0 = 2 * x, y0 = 2 * y;
                    int x1 = x0 + 1 < lw ? x0 + 1 : x0, y1 = y0 + 1 < lh ? y0 + 1 : y0;
                    down[size_t(y) * nw + x] = 0.25 * (up[size_t(y0) * lw + x0] + up[size_t(y0) * lw + x1] +
                                                       up[size_t(y1) * lw + x0] + up[size_t(y1) * lw + x1]);
                }
            walk_blur(down, nw, nh, parallel);
            lws[lv] = nw; lhs[lv] = nh;
            src = &down;
            lw = nw; lh = nh;
        }
    }

    #pragma omp parallel for schedule(static) if(parallel)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t k = size_t(y) * w + x;
            if (bloom) {
                color b(0, 0, 0);
                for (int lv = 0; lv < 5; lv++) {
                    double sx = double(lws[lv]) / w, sy = double(lhs[lv]) / h;
                    b += weights[lv] * post_detail::sample(levels[lv], lws[lv], lhs[lv],
                                                           (x + 0.5) * sx - 0.5, (y + 0.5) * sy - 0.5);
                }
                img[k] += ps.bloom_strength * b;
            }
            color g = grade_pixel(img[k], x, y, w, h, ps);
            rgb[k * 3 + 0] = static_cast<unsigned char>(255.0 * g.x() + 0.5);
            rgb[k * 3 + 1] = static_cast<unsigned char>(255.0 * g.y() + 0.5);
            rgb[k * 3 + 2] = static_cast<unsigned char>(255.0 * g.z() + 0.5);
        }
}


//----------------------------------------------------------------------------------------------
// Display warp
//----------------------------------------------------------------------------------------------
struct display_frame {
    int w = 0, h = 0;
    pinhole cam;
    std::vector<unsigned char> rgb;
    std::vector<point3> pos;
    std::vector<char> hit;
};

// Splats `src` into the camera `cur` (same image size): every pixel moves to where its world
// point is seen now; the nearest point wins; small gaps are filled from neighbours.
inline void warp(const display_frame& src, const pinhole& cur, std::vector<unsigned char>& out,
                 std::vector<float>& zbuf) {
    const int w = src.w, h = src.h;
    const size_t n = size_t(w) * h;
    out.assign(n * 3, 0);
    zbuf.assign(n, 1e30f);
    std::vector<char> filled(n, 0);
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            double px, py, depth;
            bool ok = src.hit[k] ? cur.project(src.pos[k], px, py, depth)
                                 : cur.project_dir(src.pos[k] - src.cam.eye, px, py, depth);
            if (!ok) continue;
            if (!src.hit[k]) depth = 1e29;
            int x = int(std::floor(px + 0.5)), y = int(std::floor(py + 0.5));
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            size_t t = size_t(y) * w + x;
            if (depth >= zbuf[t]) continue;
            zbuf[t] = float(depth);
            out[t * 3 + 0] = src.rgb[k * 3 + 0];
            out[t * 3 + 1] = src.rgb[k * 3 + 1];
            out[t * 3 + 2] = src.rgb[k * 3 + 2];
            filled[t] = 1;
        }
    }
    // Gaps: the nearest filled neighbour (rings of radius 1..3), else the old pixel.
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            size_t k = size_t(j) * w + i;
            if (filled[k]) continue;
            bool done = false;
            for (int r = 1; r <= 3 && !done; r++) {
                for (int b = -r; b <= r && !done; b++)
                    for (int a = -r; a <= r && !done; a++) {
                        if (std::abs(a) != r && std::abs(b) != r) continue;
                        int x = i + a, y = j + b;
                        if (x < 0 || y < 0 || x >= w || y >= h) continue;
                        size_t q = size_t(y) * w + x;
                        if (filled[q] != 1) continue;
                        out[k * 3 + 0] = out[q * 3 + 0];
                        out[k * 3 + 1] = out[q * 3 + 1];
                        out[k * 3 + 2] = out[q * 3 + 2];
                        done = true;
                    }
            }
            if (!done) {
                // Nothing nearby (e.g. the edge that came into view while turning): take the
                // old image in the same direction, as if it were far away, clamped to its edge.
                double sx = i, sy = j, dd;
                if (!src.cam.project_dir(cur.dir(i, j), sx, sy, dd)) { sx = i; sy = j; }
                int x = std::max(0, std::min(w - 1, int(std::floor(sx + 0.5))));
                int y = std::max(0, std::min(h - 1, int(std::floor(sy + 0.5))));
                size_t q = size_t(y) * w + x;
                out[k * 3 + 0] = src.rgb[q * 3 + 0];
                out[k * 3 + 1] = src.rgb[q * 3 + 1];
                out[k * 3 + 2] = src.rgb[q * 3 + 2];
            }
            filled[k] = 2;   // filled from a neighbour: not used as a source for other gaps
        }
    }
}


#endif
