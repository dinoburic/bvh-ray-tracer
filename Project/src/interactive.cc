//==============================================================================================
// INTERACTIVE VIEWER WITH TEMPORAL (PROGRESSIVE) ACCUMULATION AND REPROJECTION - SEQUENTIAL
//
// Instead of rendering all samples per pixel at once, every pass renders ONE sample per pixel
// and adds it to an accumulation buffer. The window shows the average of all samples so far,
// so the image appears after the first pass and gets less noisy over time (noise falls as
// 1/sqrt(N)).
//
// SCENES (--scene). 10 = the final scene of the book (default). 11 = the neon coast
// (neon_coast/scene_neon_coast.h): traced with its path tracer and shown with the tone mapping
// of the still image (postprocess.h, without bloom); the camera orbits the point in focus.
//
// REPROJECTION WITH MOTION VECTORS. When the camera moves, the old samples are not thrown away.
// For every pixel we keep a small "G-buffer": the world position of the first surface that the
// ray through the pixel center hits. After a camera move, every pixel of the NEW view is traced
// once (primary ray only), its world position is projected into the OLD view, and the
// difference between the new and the old pixel position is the pixel's MOTION VECTOR. The old
// accumulated color is fetched from that old position (bilinear, only from neighbours that saw
// the same surface, otherwise it is a disocclusion and the pixel starts from zero).
//
// FOUR QUADRANTS. The image is split into 4 quadrants and the average motion-vector length is
// computed for each. If a quadrant moved only a little (<= --keep-motion pixels), its
// reprojected history is kept, so that part of the image stays converged ("natural image").
// If it moved more, the reprojected image of that quadrant is still shown, but with the weight
// of only --move-history samples (default 32), so new samples replace it quickly and errors of
// the reprojection fade out; with --move-history 0 the quadrant is cleared instead. The passes
// spend their samples only on the pixels that still need them.
//
// THREADS (--mode). openmp: the whole pass is ONE OpenMP parallel region (the threads meet
// only at the end of the pass); OpenMP thread 0, which is the main thread, services the window
// after its own rows, at most --refresh-hz times per second, and a camera move stops the pass,
// reprojects and starts a new one. sequential: the same loop on the main thread only. GLFW and
// OpenGL are only ever called from the main thread.
//
// Usage:  interactive [--scene N] [--width W] [--depth D] [--max-spp N] [--clamp C] [--keep-motion PX]
//                     [--history-cap N] [--move-history N] [--no-reproject]
//                     [--move-test DEG [--after-spp K]] [--out DIR]
//                     [--mode M] [--refresh-hz N] [--bvh B] [--no-window] [--fullscreen]
//
// Controls:  mouse drag / arrow keys  orbit the camera     W / S or scroll  zoom in / out
//            V  show image / motion vectors                R  reset view
//            F  full screen on / off
//            P  save PNG                                   ESC or Q  quit
//
// --clamp C limits the brightness of every single sample to C (firefly clamping). Rare, very
// bright samples (e.g. a ray that scatters in the fog and then hits the small light) otherwise
// show up as bright dots that take a very long time to average out. Clamping removes them at
// the cost of a slightly darker image (some energy is lost). 0 = off, the exact image.
//
// With --no-window the program accumulates up to --max-spp at the starting view, prints how
// long it took to reach 1, 10, 50, 100, 250, ... samples per pixel, saves a PNG and exits.
// With --move-test DEG it then also orbits the camera by DEG degrees, reprojects, prints the
// motion of each quadrant and saves the reprojected image and the motion-vector image.
//==============================================================================================

#include "rtweekend.h"

#include "camera.h"
#include "scenes.h"
#include "postprocess.h"
#include "neon_coast/scene_neon_coast.h"

// Third-party header: no warnings from it with Visual C++ /W4 (as in rtw_stb_image.h).
#ifdef _MSC_VER
    #pragma warning (push, 0)
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "external/stb_image_write.h"
#ifdef _MSC_VER
    #pragma warning (pop)
#endif

#include "gl_display.h"
#include "parallel_render.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

//----------------------------------------------------------------------------------------------
// Settings
//----------------------------------------------------------------------------------------------

struct settings {
    int         scene       = 10;     // 10 = final scene of the book, 11 (or 12) = neon coast
    int         width       = 0;      // image width, 0 = the scene's (10: 400x400, 11: 640x360)
    int         depth       = 0;      // max ray bounces, 0 = the scene's (10: 20, 11: 10)
    int         max_spp     = 1000;   // stop accumulating after this many samples per pixel
    double      clamp       = 0;      // max brightness of one sample, 0 = no clamping
    bool        reproject   = true;   // false = clear the whole buffer on every camera move
    double      keep_motion = 3.0;    // a quadrant keeps its history if it moved <= this (px)
    double      history_cap = 0;      // max samples kept from the history, 0 = all of them
    double      move_history = 32;    // samples kept in a quadrant that moved more, 0 = clear it
    double      move_test   = 0;      // --no-window: orbit by this many degrees and reproject
    int         after_spp   = 0;      // --move-test: samples added after the move
    int         seed        = 0;      // seed for the samples (the scene is built before it), 0 = default
    std::string out_dir     = "output";
    bool        window      = true;
    bool        fullscreen  = false;  // cover the screen and render at its resolution
#ifdef _OPENMP
    render_mode mode        = render_mode::openmp;      // default as before: OpenMP if built in
#else
    render_mode mode        = render_mode::sequential;
#endif
    int         refresh_hz  = 30;     // redraw the window at most this often while rendering
    bvh_kind    bvh         = bvh_kind::binary;   // --bvh, see bvh4.h
};

static void print_usage() {
    std::clog <<
        "Usage: interactive [options]\n"
        "  --scene N         10 = final scene (default), 11 = neon coast (16:9, shown with the\n"
        "                    tone mapping of the still image, without bloom; 12 = the same)\n"
        "  --width W         image width in pixels (default 400 for scene 10, 640 for 11)\n"
        "  --depth D         max ray depth (default 20 for scene 10, 10 for 11)\n"
        "  --max-spp N       stop accumulating at N samples per pixel (default 1000)\n"
        "  --clamp C         limit the brightness of each sample to C, removes bright dots\n"
        "                    (fireflies) but darkens slightly; try 3 (default 0 = off)\n"
        "  --keep-motion PX  a quadrant whose average motion vector is at most PX pixels\n"
        "                    keeps its accumulated history after a camera move (default 3)\n"
        "  --history-cap N   keep at most N samples of history per pixel, so old samples are\n"
        "                    replaced faster (default 0 = keep all)\n"
        "  --move-history N  a quadrant that moved more than --keep-motion keeps its\n"
        "                    reprojected image with the weight of only N samples, so new\n"
        "                    samples replace it quickly (default 32, 0 = clear the quadrant)\n"
        "  --no-reproject    clear the whole buffer on every camera move (old behaviour)\n"
        "  --move-test DEG   with --no-window: after accumulating, orbit by DEG degrees,\n"
        "                    reproject, print motion per quadrant and save the images\n"
        "  --after-spp K     with --move-test: then add K more samples to every pixel and\n"
        "                    save the image after 1, 2, 4, 8, ... and K of them\n"
        "  --seed N          random seed for the samples; the scene stays the same\n"
        "  --out DIR         folder for saved PNG images (default output)\n"
        "  --mode M          openmp (default if built with OpenMP; threads from\n"
        "                    OMP_NUM_THREADS, schedule from OMP_SCHEDULE, default dynamic,1)\n"
        "                    or sequential\n"
        "  --refresh-hz N    redraw the window at most N times per second while rendering\n"
        "                    (default 30)\n"
        "  --bvh B           binary (default), bvh4 or bvh4-simd (needs an AVX2 build)\n"
        "  --no-window       accumulate at the starting view, print timings, save PNG, exit\n"
        "  --fullscreen      cover the whole screen; the image gets the screen's aspect ratio\n"
        "                    and, unless --width is given, its resolution (in screen points)\n";
}

static bool parse_args(int argc, char** argv, settings& s) {
    for (int a = 1; a < argc; a++) {
        std::string arg = argv[a];
        auto next_int = [&](int& target) {
            if (a + 1 >= argc) return false;
            target = std::atoi(argv[++a]);
            return true;
        };
        auto next_double = [&](double& target) {
            if (a + 1 >= argc) return false;
            target = std::atof(argv[++a]);
            return true;
        };

        bool ok = true;
        if      (arg == "--scene")        ok = next_int(s.scene);
        else if (arg == "--width")        ok = next_int(s.width);
        else if (arg == "--depth")        ok = next_int(s.depth);
        else if (arg == "--max-spp")      ok = next_int(s.max_spp);
        else if (arg == "--clamp")        ok = next_double(s.clamp);
        else if (arg == "--keep-motion")  ok = next_double(s.keep_motion);
        else if (arg == "--history-cap")  ok = next_double(s.history_cap);
        else if (arg == "--move-history") ok = next_double(s.move_history);
        else if (arg == "--move-test")    ok = next_double(s.move_test);
        else if (arg == "--after-spp")    ok = next_int(s.after_spp);
        else if (arg == "--seed")         ok = next_int(s.seed);
        else if (arg == "--refresh-hz")   ok = next_int(s.refresh_hz);
        else if (arg == "--mode" && a + 1 < argc) ok = parse_render_mode(argv[++a], s.mode);
        else if (arg == "--bvh" && a + 1 < argc)  ok = parse_bvh_kind(argv[++a], s.bvh);
        else if (arg == "--no-reproject") s.reproject = false;
        else if (arg == "--no-window")    s.window = false;
        else if (arg == "--fullscreen")   s.fullscreen = true;
        else if (arg == "--out" && a + 1 < argc) s.out_dir = argv[++a];
        else ok = false;

        if (!ok) return false;
    }
    return (s.scene == 10 || s.scene == 11 || s.scene == 12) &&
           s.width >= 0 && s.depth >= 0 && s.max_spp > 0 && s.clamp >= 0 &&
           s.keep_motion >= 0 && s.history_cap >= 0 && s.move_history >= 0 && s.after_spp >= 0 &&
           s.refresh_hz > 0 && !(s.fullscreen && !s.window);
}


//----------------------------------------------------------------------------------------------
// Orbit camera: the camera sits on a sphere around a target point
//----------------------------------------------------------------------------------------------

struct orbit_camera {
    point3 target;
    double yaw, pitch, radius;   // angles in radians

    // Starting view and limits, set by the scene (defaults: the final scene of the book).
    point3 start_from = point3(478, 278, -600), start_at = point3(278, 278, 0);
    double min_radius = 100, max_radius = 3000;
    double min_height = -infinity;   // the camera never goes below this height (y)

    // Starting view = the camera of the still image.
    void reset() {
        target = start_at;
        vec3 offset = start_from - start_at;
        radius = offset.length();
        yaw    = std::atan2(offset.z(), offset.x());
        pitch  = std::asin(offset.y() / radius);
    }

    point3 position() const {
        return target + radius * vec3(std::cos(pitch) * std::cos(yaw),
                                      std::sin(pitch),
                                      std::cos(pitch) * std::sin(yaw));
    }

    void rotate(double d_yaw, double d_pitch) {
        yaw  += d_yaw;
        pitch = std::max(degrees_to_radians(-85), std::min(degrees_to_radians(85), pitch + d_pitch));
        keep_above_ground();
    }

    void zoom(double factor) {
        radius = std::max(min_radius, std::min(max_radius, radius * factor));
        keep_above_ground();
    }

    // Raises the camera if it would go below min_height (the street of the neon coast).
    void keep_above_ground() {
        double s = (min_height - target.y()) / radius;
        if (s > -1) pitch = std::max(pitch, std::asin(std::min(1.0, s)));
    }
};


//----------------------------------------------------------------------------------------------
// Firefly clamping
//----------------------------------------------------------------------------------------------

// Scales a too-bright sample down so that its largest component is `limit`, keeping its hue.
// limit = 0 means no clamping.
static color clamp_sample(color c, double limit) {
    double m = std::fmax(c.x(), std::fmax(c.y(), c.z()));
    if (limit > 0 && m > limit)
        c *= limit / m;
    return c;
}


//----------------------------------------------------------------------------------------------
// Accumulation buffer with per-pixel sample counts, G-buffer and reprojection
//----------------------------------------------------------------------------------------------

// Two G-buffer positions belong to the same surface if they are closer than this fraction of
// their distance from the camera (about 10 pixel footprints at 400x400, 40 degrees FOV).
static const double same_surface_tolerance = 0.015;

struct quadrant_stats {
    double mean_motion = 0;   // average motion-vector length in pixels (surface pixels only)
    int    pixels      = 0;   // surface pixels whose motion vector is defined (in front of camera)
    int    reused      = 0;   // of those, pixels that found history at their old position
    bool   kept        = false;
};

struct accumulator {
    int width = 0, height = 0;

    std::vector<color>  sum;     // sum of all samples of a pixel
    std::vector<double> count;   // number of samples in `sum` (fractional after reprojection)
    std::vector<point3> gpos;    // G-buffer: world position seen through the pixel center
    std::vector<char>   ghit;    // G-buffer: 1 = surface, 0 = background

    const post_settings*       post = nullptr;       // HDR scene: tone mapping of postprocess.h
    std::vector<double>        motion_x, motion_y;   // last motion vectors (new - old pixel)
    std::vector<char>          has_history;          // pixel got history in the last reprojection
    quadrant_stats             quadrants[4];

    void init(int w, int h) {
        width = w; height = h;
        int n = w * h;
        sum.assign(n, color(0,0,0));
        count.assign(n, 0);
        gpos.assign(n, point3());
        ghit.assign(n, 0);
        motion_x.assign(n, 0);
        motion_y.assign(n, 0);
        has_history.assign(n, 0);
    }

    // 0 = top left, 1 = top right, 2 = bottom left, 3 = bottom right
    int quadrant(int i, int j) const {
        return (j >= height / 2 ? 2 : 0) + (i >= width / 2 ? 1 : 0);
    }

    void clear() {
        std::fill(sum.begin(), sum.end(), color(0,0,0));
        std::fill(count.begin(), count.end(), 0.0);
    }

    void fill_gbuffer(const camera& cam, const hittable& world) {
        for (int j = 0; j < height; j++)
            for (int i = 0; i < width; i++) {
                int k = j * width + i;
                ghit[k] = cam.primary_hit(i, j, world, gpos[k]) ? 1 : 0;
            }
    }

    // The camera moved from old_cam to new_cam: carries the accumulated colors over to the new
    // view where possible (see the comment at the top of the file).
    void reproject(const camera& old_cam, const camera& new_cam, const hittable& world,
                   double keep_motion, double history_cap, double move_history) {
        const int n = width * height;

        // 1) G-buffer of the new view.
        std::vector<point3> new_pos(n);
        std::vector<char>   new_hit(n);
        for (int j = 0; j < height; j++)
            for (int i = 0; i < width; i++) {
                int k = j * width + i;
                new_hit[k] = new_cam.primary_hit(i, j, world, new_pos[k]) ? 1 : 0;
            }

        // 2) Motion vectors and the history found at the old position of every pixel.
        std::vector<color>  hist_avg(n, color(0,0,0));
        std::vector<double> hist_count(n, 0);
        double motion_sum[4] = {0, 0, 0, 0};
        for (auto& q : quadrants) q = quadrant_stats();

        point3 eye = new_cam.lookfrom;
        for (int j = 0; j < height; j++) {
            for (int i = 0; i < width; i++) {
                int k = j * width + i;
                int q = quadrant(i, j);
                motion_x[k] = motion_y[k] = 0;
                has_history[k] = 0;

                double px, py;
                if (!old_cam.project(new_pos[k], px, py)) continue;   // was behind the camera

                motion_x[k] = i - px;
                motion_y[k] = j - py;

                // Only surfaces count for the quadrant decision: the background is one constant
                // color, so its history is always right, no matter how far it moved.
                if (new_hit[k]) {
                    motion_sum[q] += std::sqrt(motion_x[k] * motion_x[k] +
                                               motion_y[k] * motion_y[k]);
                    quadrants[q].pixels++;
                }

                // Bilinear fetch of the old average, using only neighbours that saw the same
                // surface (or the background, if this pixel sees the background).
                double tolerance = same_surface_tolerance * (new_pos[k] - eye).length();
                int    x0 = int(std::floor(px)), y0 = int(std::floor(py));
                double fx = px - x0, fy = py - y0;
                double weight_sum = 0, count_sum = 0;
                color  color_sum(0,0,0);

                for (int t = 0; t < 4; t++) {
                    int x = x0 + (t & 1), y = y0 + (t >> 1);
                    if (x < 0 || y < 0 || x >= width || y >= height) continue;
                    int o = y * width + x;
                    if (count[o] <= 0 || ghit[o] != new_hit[k]) continue;
                    if (new_hit[k] && (gpos[o] - new_pos[k]).length() > tolerance) continue;

                    double wgt = ((t & 1) ? fx : 1 - fx) * ((t >> 1) ? fy : 1 - fy);
                    weight_sum += wgt;
                    color_sum  += wgt * (sum[o] / count[o]);
                    count_sum  += wgt * count[o];
                }

                if (weight_sum > 1e-3) {
                    hist_avg[k]    = color_sum / weight_sum;
                    hist_count[k]  = count_sum / weight_sum;
                    has_history[k] = 1;
                    if (new_hit[k]) quadrants[q].reused++;
                }
            }
        }

        // 3) Decide per quadrant: small motion keeps the history, large motion clears it.
        for (int q = 0; q < 4; q++) {
            auto& qs = quadrants[q];
            qs.mean_motion = qs.pixels > 0 ? motion_sum[q] / qs.pixels : 0;   // only background
            qs.kept = qs.mean_motion <= keep_motion;
        }

        // 4) Write the new buffer.
        for (int j = 0; j < height; j++)
            for (int i = 0; i < width; i++) {
                int k = j * width + i;
                bool   kept = quadrants[quadrant(i, j)].kept;
                double c    = hist_count[k];
                if (kept && history_cap > 0) c = std::min(c, history_cap);
                if (!kept)                   c = std::min(c, move_history);
                if (has_history[k] && c > 0) {
                    sum[k]   = hist_avg[k] * c;
                    count[k] = c;
                } else {
                    sum[k]   = color(0,0,0);
                    count[k] = 0;
                }
            }

        gpos.swap(new_pos);
        ghit.swap(new_hit);
    }

    int quadrants_kept() const {
        int kept = 0;
        for (const auto& q : quadrants) kept += q.kept ? 1 : 0;
        return kept;
    }

    // Smallest number of samples of any pixel = how far the whole image has converged.
    int min_samples() const {
        return int(*std::min_element(count.begin(), count.end()));
    }

    void pixel_to_bytes(int k, unsigned char* out) const {
        color c = count[k] > 0 ? sum[k] / count[k] : color(0,0,0);
        if (post) {
            // The same look as the still image (exposure, contrast, ACES, grading, vignette);
            // bloom is left out, it needs the whole image.
            color g = grade_pixel(post->exposure * c, k % width, k / width, width, height, *post);
            for (int i = 0; i < 3; i++) out[i] = static_cast<unsigned char>(255.0 * g[i] + 0.5);
            return;
        }
        color_to_bytes(c, out);
    }

    void to_bytes(std::vector<unsigned char>& rgb) const {
        for (int k = 0; k < width * height; k++) pixel_to_bytes(k, &rgb[k * 3]);
    }

    // Motion-vector image of the last reprojection: red = horizontal, green = vertical motion
    // (0.5 = none), brightness scaled to the largest motion. Pixels that found no history
    // (disocclusion / came from outside the old image) are black, quadrants that moved too much are dimmed,
    // and the quadrant borders are drawn in white.
    void motion_to_bytes(std::vector<unsigned char>& rgb) const {
        double max_len = 1e-9;
        for (int k = 0; k < width * height; k++)
            max_len = std::max(max_len, std::sqrt(motion_x[k] * motion_x[k] +
                                                  motion_y[k] * motion_y[k]));

        for (int j = 0; j < height; j++)
            for (int i = 0; i < width; i++) {
                int k = j * width + i;
                unsigned char* out = &rgb[k * 3];
                if (i == width / 2 || j == height / 2) {
                    out[0] = out[1] = out[2] = 255;
                    continue;
                }
                if (!has_history[k]) {
                    out[0] = out[1] = out[2] = 0;
                    continue;
                }
                double dim = quadrants[quadrant(i, j)].kept ? 1.0 : 0.35;
                auto enc = [&](double m) {
                    double v = 0.5 + 0.5 * m / max_len;
                    return static_cast<unsigned char>(255 * dim * std::max(0.0, std::min(1.0, v)));
                };
                out[0] = enc(motion_x[k]);
                out[1] = enc(motion_y[k]);
                out[2] = static_cast<unsigned char>(255 * dim * 0.5);
            }
    }

    void print_quadrants(std::ostream& os) const {
        static const char* names[4] = {"top left    ", "top right   ",
                                       "bottom left ", "bottom right"};
        for (int q = 0; q < 4; q++) {
            const auto& qs = quadrants[q];
            char line[160];
            std::snprintf(line, sizeof(line),
                          "  %s  mean motion %7.2f px   history found %5.1f %%   -> %s\n",
                          names[q], qs.mean_motion,
                          qs.pixels > 0 ? 100.0 * qs.reused / qs.pixels : 0.0,
                          qs.kept ? "KEPT" : "moved (weak history)");
            os << line;
        }
    }
};

// The value of the environment variable `name`, or nullptr if it is not set.
// (MSVC warns about getenv and prefers _dupenv_s, which other compilers do not have.)
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
static const char* env_value(const char* name) {
    return std::getenv(name);
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

// One pass of --mode openmp or --mode sequential: every row gets one more sample.
//
// openmp: the whole pass is ONE parallel region, so the threads meet only once, at the end of
// the pass (no barrier every few rows). The number of threads is OMP_NUM_THREADS. The rows are
// split by OMP_SCHEDULE (schedule(runtime)); if it is not set, by schedule(dynamic, 1). (Without
// OMP_SCHEDULE the runtime would use static: one block of height/T rows per thread, and the
// threads with the cheap sky rows would wait for the others. MSVC's OpenMP 2.0 has no
// omp_set_schedule(), so there are two loops.)
// sequential: parallel = false, the same loop runs on the main thread only (if(parallel)).
//
// The window is serviced by OpenMP thread 0, which IS the main thread (the thread that starts
// the parallel region), so GLFW and OpenGL are only called from the main thread: after each of
// its own rows it calls service_window(), which decides by itself whether it is time to redraw.
// If service_window() returns true (camera moved / window closed), the other threads skip
// their remaining rows and the pass ends early.
//
// The displayed bytes `rgb` are read by thread 0 while the others write them, so they are
// written under rgb_mutex (acc.sum / acc.count are per row: no two threads touch the same pixel).
// Returns true if the pass was stopped early.
static bool render_pass(const camera& cam, const hittable& world, accumulator& acc,
                        std::vector<unsigned char>& rgb, std::mutex& rgb_mutex,
                        int max_spp, double clamp, bool parallel,
                        const std::function<bool()>& service_window) {
    (void)parallel;
    const int width  = acc.width;
    const int height = acc.height;
    std::atomic<bool> stop(false);

    auto render_row = [&](int j) {
        if (stop.load(std::memory_order_relaxed)) return;   // cannot break out of omp for

        for (int i = 0; i < width; i++) {
            int k = j * width + i;
            if (acc.count[k] >= max_spp) continue;
            acc.sum[k]   += clamp_sample(cam.sample_pixel(i, j, world), clamp);
            acc.count[k] += 1;
        }
        {
            std::lock_guard<std::mutex> lock(rgb_mutex);
            for (int i = 0; i < width; i++)
                acc.pixel_to_bytes(j * width + i, &rgb[(j * width + i) * 3]);
        }

#ifdef _OPENMP
        const bool main_thread = omp_get_thread_num() == 0;
#else
        const bool main_thread = true;
#endif
        if (main_thread && service_window && service_window())
            stop.store(true);
    };

#ifdef _OPENMP
    static const bool runtime_schedule = env_value("OMP_SCHEDULE") != nullptr;
    if (runtime_schedule) {
        #pragma omp parallel for schedule(runtime) if(parallel)
        for (int j = 0; j < height; j++) render_row(j);
    } else {
        #pragma omp parallel for schedule(dynamic, 1) if(parallel)
        for (int j = 0; j < height; j++) render_row(j);
    }
#else
    for (int j = 0; j < height; j++) render_row(j);
#endif
    return stop.load();
}

//----------------------------------------------------------------------------------------------
// Main
//----------------------------------------------------------------------------------------------

int main(int argc, char** argv) {
    settings s;
    if (!parse_args(argc, argv, s)) {
        print_usage();
        return 1;
    }

    if (s.bvh == bvh_kind::bvh4_simd && !bvh4_simd_available()) {
        std::cerr << "ERROR: --bvh bvh4-simd is not available in this build (built without AVX2,"
                     " see ENABLE_AVX2 in CMakeLists.txt).\n";
        return 3;
    }
    selected_bvh_kind() = s.bvh;   // before the scene is built: make_bvh() reads it

    const bool neon = s.scene != 10;

    // --fullscreen: the image gets the shape of the screen and, by default, its resolution.
    double screen_aspect = 0;
    if (s.fullscreen) {
        int sw = 0, sh = 0;
        if (gl_display::screen_size(sw, sh) && sw > 0 && sh > 0) {
            screen_aspect = double(sw) / sh;
            if (s.width == 0) s.width = sw;
        } else {
            std::cerr << "Could not read the screen size, using a normal window.\n";
            s.fullscreen = false;
        }
    }
    if (s.width == 0) s.width = neon ? 640 : 400;
    if (s.depth == 0) s.depth = neon ? 10 : 20;

    std::clog << "Building scene and BVH (" << bvh_kind_name(s.bvh) << ")...\n";
    hittable_list world;
    camera cam;
    orbit_camera orbit;
    nc::neon_coast_result neon_scene;   // keeps the lights alive (cam.lighting points into it)
    if (neon) {
        neon_scene = nc::build_neon_coast(s.width, 1, s.depth, true);
        world = neon_scene.world;
        cam = neon_scene.cam;
        cam.lighting = neon_scene.lighting.get();
        cam.defocus_angle = 0;          // a sharp image: the reprojection needs exact hits
        // Orbit around the point in focus (near the red car), not the far end of the street:
        // the starting view is the same, but a mouse drag circles the car.
        orbit.start_from = cam.lookfrom;
        orbit.start_at   = cam.lookfrom + cam.focus_dist * unit_vector(cam.lookat - cam.lookfrom);
        orbit.min_radius = 2;
        orbit.max_radius = 60;
        orbit.min_height = 0.4;         // stay above the street
    } else {
        world = final_scene_world();
        cam.aspect_ratio      = 1.0;
        cam.image_width       = s.width;
        cam.max_depth         = s.depth;
        cam.background        = color(0,0,0);
        cam.vfov              = 40;
        cam.vup               = vec3(0,1,0);
        cam.defocus_angle     = 0;
    }
    if (s.seed != 0) rtw_seed(unsigned(s.seed));   // after the scene: same scene, other noise
    cam.samples_per_pixel = 1;          // one sample per pass, the passes are averaged
    if (screen_aspect > 0) {
        cam.aspect_ratio = screen_aspect;   // the vertical field of view stays the same
        cam.image_width  = s.width;
    }

    orbit.reset();
    cam.lookfrom = orbit.position();
    cam.lookat   = orbit.target;
    cam.prepare();

    const int width  = s.width;
    const int height = cam.height();

    accumulator acc;
    acc.init(width, height);
    if (neon) acc.post = &neon_scene.post;
    if (s.reproject) acc.fill_gbuffer(cam, world);

    std::vector<unsigned char> rgb(width * height * 3, 0);      // displayed average
    std::vector<unsigned char> motion_rgb(width * height * 3, 0);
    int    samples      = 0;       // samples per pixel of the least converged pixel
    bool   camera_moved = false;
    bool   save_request = false;
    bool   show_motion  = false;
    int    saved_count  = 0;
    double done_seconds = 0;       // time it took to reach max_spp

    // --mode openmp: while a pass runs, the OpenMP threads write the displayed bytes `rgb` and
    // thread 0 (the main thread) shows them, so `rgb` is written and copied under rgb_mutex.
    std::mutex rgb_mutex;

    // Copy of the displayed image that is safe to read while the OpenMP threads render.
    std::vector<unsigned char> rgb_copy;
    auto displayed_rgb = [&]() -> const std::vector<unsigned char>& {
        if (s.mode != render_mode::openmp) return rgb;
        std::lock_guard<std::mutex> lock(rgb_mutex);
        rgb_copy = rgb;
        return rgb_copy;
    };

    // Time since the last full reset, and the sample counts at which it is reported.
    auto since_reset = std::chrono::steady_clock::now();
    const int milestones[] = {1, 10, 50, 100, 250, 500, 1000, 2000, 5000, 10000};
    size_t next_milestone = 0;

    auto seconds_since_reset = [&]() {
        std::chrono::duration<double> d = std::chrono::steady_clock::now() - since_reset;
        return d.count();
    };

    auto restart_timing = [&]() {
        done_seconds   = 0;
        next_milestone = 0;
        since_reset    = std::chrono::steady_clock::now();
    };

    auto save_image = [&](const std::vector<unsigned char>& image, const char* prefix) {
        make_dirs(s.out_dir);
        char name[128];
        std::snprintf(name, sizeof(name), "/%s_%dspp_%02d.png", prefix, samples, saved_count++);
        std::string path = s.out_dir + name;
        if (stbi_write_png(path.c_str(), width, height, 3, image.data(), width * 3))
            std::clog << "Saved " << path << "\n";
        else
            std::cerr << "ERROR: could not write " << path << "\n";
    };

    // Applies the orbit to the camera and carries the accumulated image over (or clears it).
    auto apply_camera_move = [&]() {
        camera old_cam = cam;
        cam.lookfrom = orbit.position();
        cam.lookat   = orbit.target;
        cam.prepare();

        if (s.reproject) {
            acc.reproject(old_cam, cam, world, s.keep_motion, s.history_cap, s.move_history);
            acc.motion_to_bytes(motion_rgb);
        } else {
            acc.clear();
        }
        acc.to_bytes(rgb);
        samples = acc.min_samples();

        // No quadrant kept its full history: the timing starts again, like before.
        if (!s.reproject || acc.quadrants_kept() == 0)
            restart_timing();
    };

    gl_display view;
    if (s.window) {
        const double step = degrees_to_radians(5);
        view.on_key = [&](int key) {
            switch (key) {
                case GLFW_KEY_ESCAPE:
                case GLFW_KEY_Q:     view.request_close();    return;
                case GLFW_KEY_P:     save_request = true;     return;
                case GLFW_KEY_V:     show_motion = !show_motion; return;
                case GLFW_KEY_F:     view.toggle_fullscreen(); return;
                case GLFW_KEY_LEFT:  orbit.rotate(-step, 0);  break;
                case GLFW_KEY_RIGHT: orbit.rotate(+step, 0);  break;
                case GLFW_KEY_UP:    orbit.rotate(0, +step);  break;
                case GLFW_KEY_DOWN:  orbit.rotate(0, -step);  break;
                case GLFW_KEY_W:     orbit.zoom(0.9);         break;
                case GLFW_KEY_S:     orbit.zoom(1.0 / 0.9);   break;
                case GLFW_KEY_R:     orbit.reset();           break;
                default:                                      return;
            }
            camera_moved = true;
        };
        view.on_scroll = [&](double dy) {
            orbit.zoom(std::pow(0.9, dy));
            camera_moved = true;
        };
        view.on_mouse_drag = [&](double dx, double dy) {
            orbit.rotate(degrees_to_radians(0.3 * dx), degrees_to_radians(0.3 * dy));
            camera_moved = true;
        };

        if (!view.open(width, height, "BVH Ray Tracer - interactive", false, s.fullscreen)) {
            std::clog << "Continuing without a window.\n";
            s.window = false;
        }
    }

    int active_threads = 1;

    #ifdef _OPENMP
    if (s.mode == render_mode::openmp) active_threads = omp_get_max_threads();
    #endif

    std::clog << width << "x" << height
            << ", depth " << s.depth
            << ", " << render_mode_name(s.mode);
    if (s.mode == render_mode::openmp) {
        const char* omp_schedule = env_value("OMP_SCHEDULE");
        std::clog << " (" << (omp_schedule ? omp_schedule : "dynamic,1") << ")";
    }
    std::clog << ", " << active_threads << " thread(s), up to "
            << s.max_spp << " spp";
    if (s.clamp > 0) std::clog << ", clamp " << s.clamp;
    if (s.reproject) {
        std::clog << ", reprojection (keep quadrant if motion <= " << s.keep_motion << " px";
        if (s.history_cap > 0) std::clog << ", history cap " << s.history_cap;
        std::clog << ", otherwise " << s.move_history << " samples";
        std::clog << ")";
    } else {
        std::clog << ", no reprojection";
    }
    std::clog << "\n";
    if (s.window)
        std::clog << "Mouse drag / arrows: orbit   W/S or scroll: zoom   V: motion vectors   "
                     "R: reset   F: full screen   P: save PNG   ESC: quit\n";

    // Updates the window title and redraws the current image.
    auto refresh_window = [&]() {
        bool done = samples >= s.max_spp;
        char title[200];
        std::snprintf(title, sizeof(title), "%s%d spp  (%.1f s)%s%s%s",
                      show_motion ? "[motion vectors]  " : "", samples,
                      done ? done_seconds : seconds_since_reset(),
                      s.reproject ? (std::string("  kept ") +
                                     std::to_string(acc.quadrants_kept()) + "/4").c_str() : "",
                      s.clamp > 0 ? "  [clamp]" : "", done ? "  [done]" : "");
        view.set_title(title);
        view.show(show_motion ? motion_rgb.data() : displayed_rgb().data());
    };

    since_reset = std::chrono::steady_clock::now();   // don't count scene building / window setup

    while (!(s.window && view.should_close())) {
        if (s.window) {
            // While accumulating only peek at events; when done, sleep until there is input.
            if (samples < s.max_spp) glfwPollEvents();
            else                     glfwWaitEvents();
        }

        if (camera_moved) {
            camera_moved = false;
            apply_camera_move();
        }

        if (save_request) {
            save_request = false;
            save_image(show_motion ? motion_rgb : displayed_rgb(),
                       show_motion ? "motion" : "accumulated");
        }

        if (samples < s.max_spp) {
            // --mode openmp / sequential: one pass (see render_pass). Thread 0 = this main
            // thread redraws the window at most --refresh-hz times per second; a camera move
            // or closing the window stops the pass, and the next iteration reprojects and
            // starts a new pass (the sample counts are kept per pixel).
            double last_refresh = s.window ? glfwGetTime() : 0;
            std::function<bool()> service_window;
            if (s.window) service_window = [&]() {
                double now = glfwGetTime();
                if (now - last_refresh < 1.0 / s.refresh_hz) return false;
                last_refresh = now;
                glfwPollEvents();
                if (camera_moved || view.should_close()) return true;
                refresh_window();
                return false;
            };
            if (render_pass(cam, world, acc, rgb, rgb_mutex, s.max_spp, s.clamp,
                            s.mode == render_mode::openmp, service_window))
                continue;
        }

        if (samples < s.max_spp) {
            samples  = acc.min_samples();
            if (samples >= s.max_spp && done_seconds == 0) done_seconds = seconds_since_reset();

            while (next_milestone < sizeof(milestones) / sizeof(milestones[0]) &&
                   samples >= milestones[next_milestone]) {
                if (samples == milestones[next_milestone])
                    std::clog << "  " << samples << " spp after " << seconds_since_reset() << " s\n";
                next_milestone++;
            }
        }

        if (s.window) {
            refresh_window();
        } else if (samples >= s.max_spp) {
            std::clog << "Reached " << samples << " spp in " << done_seconds << " s\n";
            save_image(rgb, "accumulated");

            if (s.move_test != 0) {
                orbit.rotate(degrees_to_radians(s.move_test), 0);
                auto t0 = std::chrono::steady_clock::now();
                apply_camera_move();
                std::chrono::duration<double> dt = std::chrono::steady_clock::now() - t0;

                std::clog << "Orbited by " << s.move_test << " degrees, "
                          << (s.reproject ? "reprojection" : "clear") << " took "
                          << dt.count() * 1000 << " ms\n";
                if (s.reproject) {
                    acc.print_quadrants(std::clog);
                    save_image(rgb, "reprojected");
                    save_image(motion_rgb, "motion");
                }

                // Convergence after the move: every pass adds one sample to EVERY pixel (also
                // to pixels that already had max_spp), so all variants get the same new work.
                for (int pass = 1; pass <= s.after_spp; pass++) {
                    for (int j = 0; j < height; j++)
                        for (int i = 0; i < width; i++) {
                            int k = j * width + i;
                            acc.sum[k]   += clamp_sample(cam.sample_pixel(i, j, world), s.clamp);
                            acc.count[k] += 1;
                        }
                    if ((pass & (pass - 1)) == 0 || pass == s.after_spp) {
                        acc.to_bytes(rgb);
                        char prefix[64];
                        std::snprintf(prefix, sizeof(prefix), "after%04d", pass);
                        save_image(rgb, prefix);
                    }
                }
            }
            break;
        }
    }

    view.close();
    return 0;
}
