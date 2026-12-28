//==============================================================================================
// WALKTHROUGH OF THE NEON COAST: a free, game-like flight through the path-traced scene.
//
// The scene is far too heavy to path trace a clean image many times per second on a CPU, so
// the walkthrough does what real-time path tracers in games do, on the CPU:
//
//   - While moving, it path traces at half resolution with a cheaper path (fewer bounces, fewer
//     light candidates), keeps the samples of the previous frames by reprojecting them with
//     motion vectors (walk/walk_render.h) and cleans the image with an edge-avoiding denoiser.
//     The geometry stays at full resolution: the G-buffer is traced at full resolution and
//     the half-resolution lighting is brought up to it with a joint bilateral filter, while
//     what the camera sees directly (neon, windows, sky) is taken at full resolution
//     (key L / --half-res-moving: everything at half resolution, as before).
//   - When the camera stops, it switches to full resolution and full quality and keeps adding
//     samples (progressive accumulation); the denoiser fades out as the noise goes away.
//   - The window is redrawn up to 60 times per second, independently of the renderer: the
//     last finished image is warped into the current camera with the depth of every pixel,
//     so turning the view is smooth even when a new image is ready only a few times a second.
//
// Extras: saved views with a smooth flight between them (keys 1-9), a cinematic tour (T),
// golden hour <-> night (N), photo mode with depth of field and autofocus (O), screenshots (P),
// a HUD with timings (H shows the help).
//
// Threads (--mode): openmp (default) renders rows in parallel; OpenMP thread 0 is the main
// thread and also handles the window between its rows (GLFW must be used from the main
// thread). sequential: everything on one thread. No GPU is used for rendering; OpenGL only
// shows the finished picture.
//
// Without a window:
//   walkthrough --no-window --view N --spp S   renders saved view N with S samples per pixel
//                                              and saves it (raw and denoised) as PNG
//   walkthrough --bench [--frames F]           flies the tour path with F frames in the moving
//                                              mode and prints the time per frame (a fixed,
//                                              repeatable benchmark for CPU / later GPU);
//                                              --save-frames writes the frames as PNG
//==============================================================================================

#include "rtweekend.h"

#ifdef _MSC_VER
    #pragma warning (push, 0)
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "external/stb_image_write.h"
#ifdef _MSC_VER
    #pragma warning (pop)
#endif

#include "bvh4.h"
#include "gl_display.h"
#include "make_dirs.h"
#include "parallel_render.h"
#include "postprocess.h"
#include "neon_coast/scene_neon_coast.h"
#include "walk/walk_camera.h"
#include "walk/walk_hud.h"
#include "walk/walk_render.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif


//----------------------------------------------------------------------------------------------
// Settings
//----------------------------------------------------------------------------------------------
struct settings {
    int         width        = 960;    // full-quality image width (height: 16:9 or the screen)
    int         depth        = 10;     // path length when standing still
    int         move_depth   = 4;      // path length while moving
    int         max_spp      = 1024;   // stop refining at this many samples per pixel
    double      move_history = 6;      // samples kept from earlier frames while moving
    int         view         = 1;      // starting view (1..9)
    bool        has_pose     = false;  // --pose: start here instead of a saved view
    double      pose[6]      = {0, 1.7, 0, 0, 0, 50};   // x y z yaw pitch (degrees) vfov
    bool        window       = true;
    bool        fullscreen   = false;
    bool        night        = false;
    bool        tour         = false;
    bool        denoise      = true;
    bool        full_geo     = true;   // while moving: full-resolution geometry (else all half)
    int         refresh_hz   = 60;
    int         spp          = 0;      // --no-window: samples per pixel of the still image
    bool        bench        = false;
    int         frames       = 240;    // --bench: frames along the tour
    bool        save_frames  = false;
    double      quit_after   = 0;      // window: quit after this many seconds (for tests)
    std::string out_dir      = "output";
#ifdef _OPENMP
    render_mode mode         = render_mode::openmp;
#else
    render_mode mode         = render_mode::sequential;
#endif
    bvh_kind    bvh          = bvh_kind::bvh4;
};

static void print_usage() {
    std::clog <<
        "Usage: walkthrough [options]\n"
        "  --width W         full-quality image width (default 960; while moving half of it)\n"
        "  --fullscreen      cover the screen (image shaped like the screen)\n"
        "  --view N          start at saved view N, 1..9 (default 1)\n"
        "  --pose X,Y,Z,YAW,PITCH[,FOV]   start at this pose (degrees; the HUD shows it)\n"
        "  --night           start at night          --tour  start the cinematic tour\n"
        "  --depth D         path length when standing still (default 10)\n"
        "  --move-depth D    path length while moving (default 4)\n"
        "  --max-spp N       stop refining at N samples per pixel (default 1024)\n"
        "  --no-denoise      start with the denoiser off (key G switches it)\n"
        "  --half-res-moving while moving, everything at half resolution (key L switches it)\n"
        "  --mode M          openmp (default) or sequential\n"
        "  --bvh B           binary, bvh4 (default) or bvh4-simd\n"
        "  --refresh-hz N    redraw the window at most N times per second (default 60)\n"
        "  --out DIR         folder for screenshots and saved images (default output)\n"
        "  --quit-after S    quit after S seconds, save the last image, print the timings\n"
        "  --no-window --view N --spp S   render view N with S samples, save PNG, exit\n"
        "  --bench [--frames F] [--save-frames]   timed flight along the tour, no window\n";
}

static bool parse_args(int argc, char** argv, settings& s) {
    for (int a = 1; a < argc; a++) {
        std::string arg = argv[a];
        auto next_int = [&](int& v) { if (a + 1 >= argc) return false; v = std::atoi(argv[++a]); return true; };
        auto next_double = [&](double& v) { if (a + 1 >= argc) return false; v = std::atof(argv[++a]); return true; };
        bool ok = true;
        if      (arg == "--width")        ok = next_int(s.width);
        else if (arg == "--depth")        ok = next_int(s.depth);
        else if (arg == "--move-depth")   ok = next_int(s.move_depth);
        else if (arg == "--max-spp")      ok = next_int(s.max_spp);
        else if (arg == "--move-history") ok = next_double(s.move_history);
        else if (arg == "--view")         ok = next_int(s.view);
        else if (arg == "--spp")          ok = next_int(s.spp);
        else if (arg == "--frames")       ok = next_int(s.frames);
        else if (arg == "--refresh-hz")   ok = next_int(s.refresh_hz);
        else if (arg == "--quit-after")   ok = next_double(s.quit_after);
        else if (arg == "--pose" && a + 1 < argc) {
            // x,y,z,yaw,pitch[,fov]
            double v[6] = {0, 1.7, 0, 0, 0, 50};
            const char* p = argv[++a];
            int n = 0;
            while (n < 6 && *p) {
                char* end = nullptr;
                v[n] = std::strtod(p, &end);
                if (end == p) break;
                n++;
                p = end;
                if (*p == ',') p++;
            }
            ok = n >= 5;
            for (int i = 0; i < 6; i++) s.pose[i] = v[i];
            s.has_pose = true;
        }
        else if (arg == "--fullscreen")   s.fullscreen = true;
        else if (arg == "--night")        s.night = true;
        else if (arg == "--tour")         s.tour = true;
        else if (arg == "--no-denoise")   s.denoise = false;
        else if (arg == "--half-res-moving") s.full_geo = false;
        else if (arg == "--no-window")    s.window = false;
        else if (arg == "--bench")        { s.bench = true; s.window = false; }
        else if (arg == "--save-frames")  s.save_frames = true;
        else if (arg == "--out" && a + 1 < argc)  s.out_dir = argv[++a];
        else if (arg == "--mode" && a + 1 < argc) ok = parse_render_mode(argv[++a], s.mode);
        else if (arg == "--bvh" && a + 1 < argc)  ok = parse_bvh_kind(argv[++a], s.bvh);
        else ok = false;
        if (!ok) return false;
    }
    if (!s.window && !s.bench && s.spp <= 0) s.spp = 256;
    return s.width >= 64 && s.depth > 0 && s.move_depth > 0 && s.max_spp > 0 &&
           s.view >= 1 && s.view <= 9 && s.frames > 0 && s.refresh_hz > 0 && s.move_history >= 0;
}


//----------------------------------------------------------------------------------------------
// Saved views and the tour
//----------------------------------------------------------------------------------------------
struct saved_view {
    const char* name;
    view_pose   pose;
};

static std::vector<saved_view> make_views() {
    std::vector<saved_view> v;
    auto add = [&](const char* name, point3 from, point3 at, double vfov) {
        saved_view s;
        s.name = name;
        s.pose = pose_looking_at(from, at, vfov);
        v.push_back(s);
    };
    add("THE BOULEVARD",       point3(2.6, 1.05, 17.5),  point3(-2.5, 2.9, -30),   42);
    add("THE RED CAR",         point3(1.9, 0.55, 3.6),   point3(-1.4, 0.55, 8.4),  50);
    add("CHROME SCULPTURE",    point3(14.2, 1.3, 0.6),   point3(10.6, 1.55, 1.0),  62);
    add("DINER",               point3(12.6, 1.6, -17.0), point3(17.5, 1.7, -26.0), 55);
    add("THE BEACH AT SUNSET", point3(44.0, 1.6, 2.0),   point3(54.0, 2.0, -100),  50);
    add("THE CROSSING",        point3(0.0, 1.7, -50.0),  point3(-1.0, 3.5, -160),  50);
    add("ABOVE THE PALMS",     point3(24.0, 34.0, 30.0), point3(-6.0, 2.0, -110),  50);
    add("HOTEL ROW",           point3(-5.5, 1.7, -4.0),  point3(-12.0, 3.2, -16),  60);
    add("THE MIRROR TOWER",    point3(-22.0, 44.0, -232), point3(-72.0, 72.0, -300), 60);
    return v;
}

static pose_path make_tour() {
    pose_path p;
    p.seg = 5.5;
    auto key = [&](point3 from, point3 at, double vfov) { p.keys.push_back(pose_looking_at(from, at, vfov)); };
    key(point3(2.6, 1.05, 17.5),   point3(-2.5, 2.9, -30),   42);   // the boulevard
    key(point3(1.8, 0.65, 5.2),    point3(-1.3, 0.6, 8.4),   50);   // low, by the red car
    key(point3(4.6, 1.0, -4.0),    point3(10.6, 1.3, 1.0),   55);   // turn to the sculpture
    key(point3(6.5, 2.4, -14.0),   point3(17.5, 1.4, -26),   55);   // the diner
    key(point3(13.0, 5.0, -40.0),  point3(55.0, 1.5, -110),  55);   // over the palms to the sea
    key(point3(24.0, 26.0, -62.0), point3(-8.0, 4.0, -150),  55);   // up above the boulevard
    key(point3(1.0, 12.0, -96.0),  point3(-2.0, 3.0, -190),  55);   // gliding down the street
    key(point3(-4.5, 2.4, -122.0), point3(-12.0, 4.0, -136), 58);   // neon of the hotels
    key(point3(0.0, 2.2, -160.0),  point3(0.0, 2.5, -260),   48);   // down the boulevard
    key(point3(0.0, 34.0, -205.0), point3(-72.0, 72.0, -300), 58);  // rise to the mirror tower
    p.prepare();
    return p;
}

// Flies along the tour in small steps and reports where the camera would pass through the
// scene (the tour does not collide, so its keys must be placed with care).
static int check_tour(const pose_path& tour, const hittable& world) {
    int bad = 0;
    double last_bad = -10;
    point3 prev = tour.at(0).pos;
    for (double t = 0.02; t <= tour.duration(); t += 0.02) {
        point3 p = tour.at(t).pos;
        vec3 d = p - prev;
        double len = d.length();
        hit_record rec;
        if (len > 0 && world.hit(ray(prev, d / len), interval(1e-4, len + 0.15), rec)) {
            if (t - last_bad > 0.5)
                std::printf("  tour passes through the scene at t = %.2f s, near (%.1f, %.1f, %.1f)\n",
                            t, p.x(), p.y(), p.z());
            last_bad = t;
            bad++;
        }
        prev = p;
    }
    return bad;
}


//----------------------------------------------------------------------------------------------
// Golden hour <-> night
//----------------------------------------------------------------------------------------------
struct sky_look {
    double sun_elevation, sun_power, halo;
    color  zenith, upper, horizon_away, horizon_sun, cloud;
    double exposure, bloom;
};

static color geo_mix(const color& a, const color& b, double t) {
    auto m = [&](double x, double y) {
        x = std::max(x, 1e-5); y = std::max(y, 1e-5);
        return std::exp((1 - t) * std::log(x) + t * std::log(y));
    };
    return color(m(a.x(), b.x()), m(a.y(), b.y()), m(a.z(), b.z()));
}

static void apply_time_of_day(sunset_sky& sky, post_settings& post, const sky_look& day,
                              const sky_look& night, double t) {
    double s = ease(t);
    double el = day.sun_elevation + s * (night.sun_elevation - day.sun_elevation);
    sky.set_sun(9.0, el);
    sky.sun_power = day.sun_power * pnoise::smoothstep(-1.5, day.sun_elevation, el);
    sky.halo_strength = day.halo * (1 - pnoise::smoothstep(0.0, 0.7, s));
    sky.zenith = geo_mix(day.zenith, night.zenith, s);
    sky.upper = geo_mix(day.upper, night.upper, s);
    sky.horizon_away = geo_mix(day.horizon_away, night.horizon_away, s);
    sky.horizon_sun = geo_mix(day.horizon_sun, night.horizon_sun, s);
    sky.cloud_tint = geo_mix(day.cloud, night.cloud, s);
    post.exposure = std::exp((1 - s) * std::log(day.exposure) + s * std::log(night.exposure));
    post.bloom_strength = day.bloom + s * (night.bloom - day.bloom);
}


//----------------------------------------------------------------------------------------------
// Small helpers
//----------------------------------------------------------------------------------------------
static bool same_pose(const view_pose& a, const view_pose& b) {
    return (a.pos - b.pos).length_squared() < 1e-12 && a.yaw == b.yaw && a.pitch == b.pitch &&
           a.vfov == b.vfov;
}

static bool close_pose(const view_pose& a, const view_pose& b) {
    return (a.pos - b.pos).length() < 0.02 && std::fabs(a.yaw - b.yaw) < 0.003 &&
           std::fabs(a.pitch - b.pitch) < 0.003 && std::fabs(a.vfov - b.vfov) < 0.05;
}

static bool save_png(const std::string& path, const std::vector<unsigned char>& rgb, int w, int h) {
    if (stbi_write_png(path.c_str(), w, h, 3, rgb.data(), w * 3)) {
        std::clog << "Saved " << path << "\n";
        return true;
    }
    std::cerr << "ERROR: could not write " << path << "\n";
    return false;
}

static void copy_display(display_frame& d, const frame_buffer& fb, std::vector<unsigned char>& rgb) {
    d.w = fb.w; d.h = fb.h;
    d.cam = fb.cam;
    d.rgb.swap(rgb);
    d.pos = fb.pos;
    d.hit = fb.hit;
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
        std::cerr << "ERROR: --bvh bvh4-simd is not available in this build (no AVX2).\n";
        return 3;
    }
    selected_bvh_kind() = s.bvh;
    const bool parallel = s.mode == render_mode::openmp;

    // Image size: 16:9, or the shape of the screen.
    double aspect = 16.0 / 9.0;
    if (s.window && s.fullscreen) {
        int sw = 0, sh = 0;
        if (gl_display::screen_size(sw, sh) && sw > 0 && sh > 0) aspect = double(sw) / sh;
        else s.fullscreen = false;
    }
    const int W = s.width & ~1;
    const int H = std::max(2, int(W / aspect)) & ~1;
    const int LW = W / 2, LH = H / 2;

    std::clog << "Building the neon coast and its BVH (" << bvh_kind_name(s.bvh) << ")...\n";
    nc::neon_coast_result scene = nc::build_neon_coast(W, 1, s.depth, true);
    const hittable& world = scene.world;
    sunset_sky& sky = *scene.lighting->sky;

    // Lighting for standing still (as in the still image) and the cheaper one while moving.
    scene_lighting light_full = *scene.lighting;
    scene_lighting light_move = *scene.lighting;
    light_move.ris_candidates = 8;

    post_settings post = scene.post;
    const sky_look day = {2.2, sky.sun_power, sky.halo_strength, sky.zenith, sky.upper,
                          sky.horizon_away, sky.horizon_sun, sky.cloud_tint,
                          post.exposure, post.bloom_strength};
    const sky_look night = {-9.0, 0.0, 0.0,
                            color(0.0020, 0.0035, 0.0140), color(0.008, 0.008, 0.030),
                            color(0.030, 0.020, 0.055),    color(0.090, 0.040, 0.060),
                            color(0.040, 0.035, 0.070),
                            2.6, 0.11};
    double tod = s.night ? 1.0 : 0.0, tod_target = tod;
    apply_time_of_day(sky, post, day, night, tod);

    const std::vector<saved_view> views = make_views();
    pose_path tour = make_tour();

    fly_controller ctl;
    ctl.pose = views[size_t(s.view - 1)].pose;
    if (s.has_pose) {
        ctl.pose.pos = point3(s.pose[0], s.pose[1], s.pose[2]);
        ctl.pose.yaw = degrees_to_radians(s.pose[3]);
        ctl.pose.pitch = degrees_to_radians(s.pose[4]);
        ctl.pose.vfov = s.pose[5];
    }
    ctl.x0 = -11.4; ctl.x1 = 62; ctl.y1 = 90; ctl.z0 = -440; ctl.z1 = 290;
    ctl.x0_high = -380; ctl.roof_y = 30;

    denoise_settings dn;

    //------------------------------------------------------------------------------------------
    // No window: a still image of one view
    //------------------------------------------------------------------------------------------
    if (!s.window && !s.bench) {
        frame_buffer fb;
        fb.resize(W, H);
        build_gbuffer(fb, ctl.pose, world, 0, 10, parallel);
        sample_job job;
        job.world = &world; job.lighting = &light_full; job.depth = s.depth; job.subset = 1;
        auto t0 = std::chrono::steady_clock::now();
        for (int f = 0; f < s.spp; f++) {
            job.frame = unsigned(f);
            render_samples(fb, job, parallel, nullptr);
        }
        std::chrono::duration<double> dt = std::chrono::steady_clock::now() - t0;
        std::clog << "View " << s.view << " (" << views[size_t(s.view - 1)].name << "), " << W << "x"
                  << H << ", " << s.spp << " spp: " << dt.count() << " s\n";
        make_dirs(s.out_dir);
        std::vector<color> img(size_t(W) * H), den;
        for (size_t k = 0; k < img.size(); k++) img[k] = fb.mean(k);
        std::vector<unsigned char> rgb;
        char name[160];
        post_frame(img, W, H, post, rgb, parallel);
        std::string tag = s.has_pose ? std::string("pose") : "view" + std::to_string(s.view);
        std::snprintf(name, sizeof(name), "/walk_%s_%dspp.png", tag.c_str(), s.spp);
        save_png(s.out_dir + name, rgb, W, H);
        denoise(fb, den, dn, parallel);
        post_frame(den, W, H, post, rgb, parallel);
        std::snprintf(name, sizeof(name), "/walk_%s_%dspp_denoised.png", tag.c_str(), s.spp);
        save_png(s.out_dir + name, rgb, W, H);
        return 0;
    }

    //------------------------------------------------------------------------------------------
    // No window: benchmark along the tour (moving mode, half resolution)
    //------------------------------------------------------------------------------------------
    if (s.bench) {
        frame_buffer a, b, geo;
        a.resize(LW, LH, true); b.resize(LW, LH, true);
        if (s.full_geo) geo.resize(W, H, true);
        const int OW = s.full_geo ? W : LW, OH = s.full_geo ? H : LH;   // size of the image shown
        frame_buffer* cur = &a;
        frame_buffer* prev = &b;
        sample_job job;
        job.world = &world; job.lighting = &light_move; job.depth = s.move_depth; job.subset = 1;
        if (s.save_frames) make_dirs(s.out_dir + "/walk_frames");
        if (check_tour(tour, world) == 0) std::clog << "Tour path: no collisions.\n";
        std::clog << "Benchmark: " << s.frames << " frames along the tour (" << tour.duration()
                  << " s), image " << OW << "x" << OH << ", lighting " << LW << "x" << LH
                  << ", depth " << s.move_depth << ", " << render_mode_name(s.mode) << "\n";
        double t_g = 0, t_r = 0, t_d = 0, t_u = 0, t_p = 0;
        auto now = [] { return std::chrono::steady_clock::now(); };
        auto secs = [](std::chrono::steady_clock::time_point x, std::chrono::steady_clock::time_point y) {
            return std::chrono::duration<double>(y - x).count();
        };
        auto t_start = now();
        std::vector<color> den, up;
        std::vector<unsigned char> rgb;
        for (int f = 0; f < s.frames; f++) {
            view_pose pose = tour.at(tour.duration() * f / std::max(1, s.frames - 1));
            std::swap(cur, prev);
            auto t0 = now();
            if (s.full_geo) {
                build_gbuffer(geo, pose, world, 0, 10, parallel, &light_move);
                downsample_gbuffer(geo, *cur, parallel);
            } else {
                build_gbuffer(*cur, pose, world, 0, 10, parallel);
            }
            if (f > 0) reproject(*cur, *prev, s.move_history, parallel);
            else cur->clear_samples();
            auto t1 = now();
            job.frame = unsigned(f);
            render_samples(*cur, job, parallel, nullptr);
            auto t2 = now();
            denoise(*cur, den, dn, parallel);
            auto t3 = now();
            if (s.full_geo) upsample_lighting(*cur, den, geo, up, parallel);
            auto t4 = now();
            post_frame(s.full_geo ? up : den, OW, OH, post, rgb, parallel);
            auto t5 = now();
            t_g += secs(t0, t1); t_r += secs(t1, t2); t_d += secs(t2, t3); t_u += secs(t3, t4);
            t_p += secs(t4, t5);
            if (s.save_frames) {
                char name[160];
                std::snprintf(name, sizeof(name), "/walk_frames/frame_%04d.png", f);
                save_png(s.out_dir + name, rgb, OW, OH);
            }
        }
        double total = secs(t_start, now());
        std::printf("frames %d  total %.3f s  per frame %.1f ms  (%.2f fps)\n", s.frames, total,
                    1000 * total / s.frames, s.frames / total);
        std::printf("  G-buffer + reprojection %.1f ms   path tracing %.1f ms   denoise %.1f ms   "
                    "upsampling %.1f ms   post %.1f ms\n",
                    1000 * t_g / s.frames, 1000 * t_r / s.frames, 1000 * t_d / s.frames,
                    1000 * t_u / s.frames, 1000 * t_p / s.frames);
        std::printf("RESULT bench frames=%d width=%d height=%d light_width=%d light_height=%d geometry=%s "
                    "mode=%s threads=%d total_s=%.4f ms_per_frame=%.2f\n",
                    s.frames, OW, OH, LW, LH, s.full_geo ? "full" : "half", render_mode_name(s.mode),
#ifdef _OPENMP
                    parallel ? omp_get_max_threads() : 1,
#else
                    1,
#endif
                    total, 1000 * total / s.frames);
        return 0;
    }

    //------------------------------------------------------------------------------------------
    // Window
    //------------------------------------------------------------------------------------------
    gl_display view;
    if (!view.open(W, H, "Neon Coast - walkthrough", false, s.fullscreen)) return 2;
    if (!s.fullscreen) view.capture_mouse(false);

    frame_buffer lo_a, lo_b, hi_a, hi_b, geo;
    lo_a.resize(LW, LH, true); lo_b.resize(LW, LH, true);
    hi_a.resize(W, H);   hi_b.resize(W, H);
    geo.resize(W, H, true);         // full-resolution G-buffer while moving
    frame_buffer* lo = &lo_a;  frame_buffer* lo_prev = &lo_b;
    frame_buffer* hi = &hi_a;  frame_buffer* hi_prev = &hi_b;
    bool lo_valid = false, hi_valid = false, hi_prev_valid = false;
    enum class phase { none, moving, still } state = phase::none;
    double hi_aperture = 0, hi_focus = 10;

    display_frame disp;
    bool disp_valid = false;
    view_pose disp_pose;
    std::vector<unsigned char> warped, rgb;
    std::vector<float> zbuf;
    std::vector<color> den, up;
    // The HUD has its own resolution (1920 wide), so the text stays sharp at any image size.
    hud_canvas hud;
    const int HW = 1920, HH = int(1920 / aspect);
    hud.resize(HW, HH);

    // Input state.
    double mouse_dx = 0, mouse_dy = 0;
    bool   show_help = false, show_hud = true, photo = false;
    double aperture = 0.035;
    bool   anim_active = false, tour_active = false;
    view_pose anim_from, anim_to;
    double anim_t0 = 0, anim_dur = 1, tour_t0 = 0;
    std::string toast;
    double toast_t = -10;
    int    shot = 0;
    bool   want_shot = false;

    auto clock_s = [] { return glfwGetTime(); };
    double last_update = clock_s(), last_motion = -10, last_present = 0, last_hud = -1;
    double last_loop = clock_s();
    double frame_ms = 0, render_fps = 0, display_fps = 0;
    int    present_count = 0;
    long   presents_total = 0, warps_total = 0;
    double warp_time = 0;
    double present_count_t = clock_s();
    int    subset = 1;
    unsigned frame = 0;

    auto say = [&](const std::string& msg) { toast = msg; toast_t = clock_s(); };

    auto start_flight = [&](const view_pose& to, const char* name) {
        anim_from = ctl.pose; anim_to = to; anim_t0 = clock_s();
        double d = (to.pos - ctl.pose.pos).length();
        anim_dur = std::max(1.2, std::min(4.0, 0.9 + d / 25.0));
        anim_active = true; tour_active = false;
        ctl.vel = vec3(0, 0, 0);
        say(name);
    };

    view.on_key = [&](int key) {
        if (key >= GLFW_KEY_1 && key <= GLFW_KEY_9) {
            size_t i = size_t(key - GLFW_KEY_1);
            char msg[96];
            std::snprintf(msg, sizeof(msg), "VIEW %d: %s", int(i + 1), views[i].name);
            start_flight(views[i].pose, msg);
            return;
        }
        switch (key) {
            case GLFW_KEY_ESCAPE:
                if (view.mouse_captured()) view.capture_mouse(false);
                else view.request_close();
                break;
            case GLFW_KEY_H: show_help = !show_help; break;
            case GLFW_KEY_U: show_hud = !show_hud; break;
            case GLFW_KEY_F: view.toggle_fullscreen(); break;
            case GLFW_KEY_G: s.denoise = !s.denoise; say(s.denoise ? "DENOISER ON" : "DENOISER OFF (RAW SAMPLES)"); break;
            case GLFW_KEY_L:
                s.full_geo = !s.full_geo;
                say(s.full_geo ? "MOVING: FULL-RES GEOMETRY" : "MOVING: ALL AT HALF RESOLUTION");
                break;
            case GLFW_KEY_P: want_shot = true; break;
            case GLFW_KEY_N:
                tod_target = tod_target < 0.5 ? 1.0 : 0.0;
                say(tod_target > 0.5 ? "SUNSET -> NIGHT" : "NIGHT -> GOLDEN HOUR");
                break;
            case GLFW_KEY_O:
                photo = !photo;
                say(photo ? "PHOTO MODE: DEPTH OF FIELD, AUTOFOCUS" : "PHOTO MODE OFF");
                last_motion = clock_s();       // restart the still image
                break;
            case GLFW_KEY_LEFT_BRACKET:
                aperture = std::max(0.005, aperture / 1.4); if (photo) last_motion = clock_s();
                break;
            case GLFW_KEY_RIGHT_BRACKET:
                aperture = std::min(0.4, aperture * 1.4); if (photo) last_motion = clock_s();
                break;
            case GLFW_KEY_T:
                if (tour_active) { tour_active = false; say("TOUR STOPPED"); }
                else { start_flight(tour.at(0), "CINEMATIC TOUR"); tour_active = true; tour_t0 = -1; }
                break;
            case GLFW_KEY_R: start_flight(views[0].pose, "VIEW 1: THE BOULEVARD"); break;
            case GLFW_KEY_EQUAL: case GLFW_KEY_KP_ADD:
                ctl.speed = std::min(40.0, ctl.speed * 1.5); say("SPEED " + std::to_string(int(ctl.speed + 0.5)) + " M/S"); break;
            case GLFW_KEY_MINUS: case GLFW_KEY_KP_SUBTRACT:
                ctl.speed = std::max(0.5, ctl.speed / 1.5); say("SPEED " + std::to_string(int(ctl.speed + 0.5)) + " M/S"); break;
            default: break;
        }
    };
    view.on_scroll = [&](double dy) {
        ctl.pose.vfov = std::max(15.0, std::min(95.0, ctl.pose.vfov * std::pow(0.93, dy)));
        last_motion = clock_s();
    };
    view.on_mouse_button = [&](int button) {
        if (button == GLFW_MOUSE_BUTTON_RIGHT) view.capture_mouse(!view.mouse_captured());
    };
    view.on_mouse_move = [&](double dx, double dy) {
        bool drag = glfwGetMouseButton(glfwGetCurrentContext(), GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        if (view.mouse_captured() || drag) { mouse_dx += dx; mouse_dy += dy; }
    };

    // Reads the keys and the mouse and moves the camera (called often, also between rows).
    auto update_camera = [&]() {
        double now = clock_s();
        double dt = now - last_update;
        last_update = now;
        glfwPollEvents();

        fly_input in;
        auto k = [&](int key) { return view.key_down(key) ? 1.0 : 0.0; };
        in.fwd   = k(GLFW_KEY_W) - k(GLFW_KEY_S);
        in.right = k(GLFW_KEY_D) - k(GLFW_KEY_A);
        in.up    = std::min(1.0, k(GLFW_KEY_SPACE) + k(GLFW_KEY_E)) - std::min(1.0, k(GLFW_KEY_Q) + k(GLFW_KEY_C));
        in.fast  = view.key_down(GLFW_KEY_LEFT_SHIFT) || view.key_down(GLFW_KEY_RIGHT_SHIFT);
        in.slow  = view.key_down(GLFW_KEY_LEFT_ALT) || view.key_down(GLFW_KEY_RIGHT_ALT);
        double look_yaw = (k(GLFW_KEY_RIGHT) - k(GLFW_KEY_LEFT)) * 1.4 * dt + mouse_dx * 0.0025;
        double look_pitch = (k(GLFW_KEY_UP) - k(GLFW_KEY_DOWN)) * 1.0 * dt - mouse_dy * 0.0025;
        mouse_dx = mouse_dy = 0;
        bool user_input = in.fwd != 0 || in.right != 0 || in.up != 0 || look_yaw != 0 || look_pitch != 0;

        if (user_input && (anim_active || tour_active)) {
            anim_active = false; tour_active = false;
            say("MANUAL CONTROL");
        }
        if (anim_active) {
            double t = (now - anim_t0) / anim_dur;
            ctl.pose = fly_between(anim_from, anim_to, t);
            if (t >= 1) {
                anim_active = false;
                ctl.pose = anim_to;
                if (tour_active) tour_t0 = now;
            }
            last_motion = now;
        } else if (tour_active) {
            double t = now - tour_t0;
            ctl.pose = tour.at(t);
            last_motion = now;
            if (t >= tour.duration()) { tour_active = false; say("END OF THE TOUR"); }
        } else {
            if (look_yaw != 0 || look_pitch != 0) { ctl.look(look_yaw, look_pitch); last_motion = now; }
            if (ctl.step(dt, in, world)) last_motion = now;
        }
    };

    auto draw_hud = [&](double now) {
        hud.clear();
        const int sc = 2;
        const int lh = 9 * sc;
        char line[200];
        if (show_hud) {
            const char* what = state == phase::moving ? "MOVING" :
                               (hi_valid && hi->min_count() >= s.max_spp ? "CONVERGED" : "REFINING");
            int spp_now = state == phase::still ? int(hi->min_count()) : 0;
            hud.panel(0, 0, 64 * 6 * sc + 2 * sc, 6 * lh + 2 * sc, 140);
            int y = sc * 2;
            hud.text(sc * 3, y, "NEON COAST  -  PATH-TRACED WALKTHROUGH (CPU)", sc, 255, 120, 220); y += lh;
            std::snprintf(line, sizeof(line), "DISPLAY %3.0f FPS   RENDER %4.1f FPS  (%4.0f MS)", display_fps, render_fps, frame_ms);
            hud.text(sc * 3, y, line, sc, 235, 235, 235); y += lh;
            if (state == phase::still)
                std::snprintf(line, sizeof(line), "%s  %dX%d  %d SPP  DEPTH %d%s", what, W, H, spp_now, s.depth,
                              s.denoise ? "  DENOISED" : "");
            else if (s.full_geo)
                std::snprintf(line, sizeof(line), "%s  %dX%d (LIGHT %dX%d, 1/%d PX)  DEPTH %d%s", what, W, H,
                              LW, LH, subset, s.move_depth, s.denoise ? "  DENOISED" : "");
            else
                std::snprintf(line, sizeof(line), "%s  %dX%d  1/%d PX PER FRAME  DEPTH %d%s", what, LW, LH, subset,
                              s.move_depth, s.denoise ? "  DENOISED" : "");
            hud.text(sc * 3, y, line, sc, 120, 230, 255); y += lh;
            double yaw_deg = std::fmod(ctl.pose.yaw * 180 / pi, 360.0);
            if (yaw_deg < 0) yaw_deg += 360;
            std::snprintf(line, sizeof(line), "POS %.1f,%.1f,%.1f,%.0f,%.0f   SPEED %.0f M/S   FOV %.0f",
                          ctl.pose.pos.x(), ctl.pose.pos.y(), ctl.pose.pos.z(), yaw_deg,
                          ctl.pose.pitch * 180 / pi, ctl.speed, ctl.pose.vfov);
            hud.text(sc * 3, y, line, sc, 235, 235, 235); y += lh;
            std::string modes = tod < 0.02 ? "GOLDEN HOUR" : (tod > 0.98 ? "NIGHT" : "TWILIGHT");
            if (photo) {
                char p[64];
                std::snprintf(p, sizeof(p), "   PHOTO: APERTURE %.0f MM, FOCUS %.1f M", aperture * 1000, hi_focus);
                modes += p;
            }
            if (tour_active) modes += "   TOUR";
            hud.text(sc * 3, y, modes, sc, 255, 200, 120); y += lh;
            hud.text(sc * 3, y, "H: HELP", sc, 170, 170, 170);
        }
        if (show_help) {
            static const char* help[] = {
                "W A S D      MOVE                  MOUSE DRAG   LOOK AROUND",
                "SPACE / E    UP                    RIGHT CLICK  MOUSE LOOK ON / OFF",
                "Q / C        DOWN                  ARROWS       LOOK AROUND",
                "SHIFT        FAST (X5)             SCROLL       ZOOM (FIELD OF VIEW)",
                "ALT          SLOW (X0.25)          + / -        SPEED",
                "1 - 9        FLY TO A SAVED VIEW   T            CINEMATIC TOUR",
                "N            GOLDEN HOUR / NIGHT   O            PHOTO MODE (DEPTH OF FIELD)",
                "[ / ]        APERTURE              G            DENOISER ON / OFF",
                "P            SCREENSHOT            F            FULL SCREEN",
                "U            HUD ON / OFF          R            BACK TO THE START",
                "L            MOVING: FULL / HALF-RES GEOMETRY",
                "H            THIS HELP             ESC          FREE THE MOUSE / QUIT",
            };
            int rows = int(sizeof(help) / sizeof(help[0]));
            int bw = 64 * 6 * sc, bh = (rows + 2) * lh;
            int x0 = (HW - bw) / 2, y0 = (HH - bh) / 2;
            hud.panel(x0, y0, x0 + bw, y0 + bh, 190);
            for (int r = 0; r < rows; r++)
                hud.text(x0 + 3 * sc, y0 + lh + r * lh, help[r], sc, 235, 235, 235);
        }
        double age = now - toast_t;
        if (age < 2.5 && !toast.empty()) {
            int a = int(255 * std::min(1.0, 2 * (2.5 - age)));
            int sc2 = sc * 2;
            int tw = hud_canvas::text_width(toast, sc2);
            int x = (HW - tw) / 2, y = HH - 7 * sc2 - 12 * sc;
            hud.panel(x - 4 * sc, y - 3 * sc, x + tw + 3 * sc, y + 8 * sc2, a * 150 / 255);
            hud.text(x, y, toast, sc2, 255, 230, 160, a);
        }
        view.set_overlay(hud.rgba.data(), HW, HH);
    };

    // Shows the last finished image, warped into the current camera.
    auto present = [&](bool force) {
        double now = clock_s();
        if (!force && now - last_present < 1.0 / s.refresh_hz) return;
        last_present = now;
        present_count++;
        presents_total++;
        if (now - present_count_t >= 0.5) {
            display_fps = present_count / (now - present_count_t);
            present_count = 0;
            present_count_t = now;
        }
        if (now - last_hud > 0.1 || force) { draw_hud(now); last_hud = now; }
        if (!disp_valid) return;
        if (same_pose(ctl.pose, disp_pose)) {
            view.show(disp.rgb.data(), disp.w, disp.h);
        } else {
            pinhole cur;
            cur.setup(ctl.pose, disp.w, disp.h);
            double tw = clock_s();
            warp(disp, cur, warped, zbuf);
            warp_time += clock_s() - tw;
            warps_total++;
            view.show(warped.data(), disp.w, disp.h);
        }
    };

    std::clog << "Window: " << W << "x" << H << " (moving: lighting " << LW << "x" << LH << "), "
              << render_mode_name(s.mode)
#ifdef _OPENMP
              << ", " << (parallel ? omp_get_max_threads() : 1) << " thread(s)"
#endif
              << ". Press H for help.\n";
    say("PRESS H FOR HELP   -   1-9: VIEWS   T: TOUR   N: NIGHT");
    if (s.tour) { start_flight(tour.at(0), "CINEMATIC TOUR"); tour_active = true; tour_t0 = -1; }

    const double t_open = clock_s();
    long frames_moving = 0, frames_still = 0;
    while (!view.should_close()) {
        update_camera();
        if (s.quit_after > 0 && clock_s() - t_open > s.quit_after) {
            make_dirs(s.out_dir);
            if (disp_valid) {
                save_png(s.out_dir + "/walkthrough_last.png", disp.rgb, disp.w, disp.h);
                // The same with the HUD on top, as it looks in the window.
                draw_hud(clock_s());
                std::vector<unsigned char> comp(size_t(HW) * HH * 3);
                for (int y = 0; y < HH; y++)
                    for (int x = 0; x < HW; x++) {
                        size_t q = (size_t(y * disp.h / HH) * disp.w + size_t(x * disp.w / HW)) * 3;
                        const unsigned char* o = &hud.rgba[(size_t(y) * HW + x) * 4];
                        for (int ch = 0; ch < 3; ch++)
                            comp[(size_t(y) * HW + x) * 3 + ch] =
                                (unsigned char)((o[ch] * o[3] + disp.rgb[q + ch] * (255 - o[3])) / 255);
                    }
                save_png(s.out_dir + "/walkthrough_last_hud.png", comp, HW, HH);
            }
            double t = clock_s() - t_open;
            std::printf("quit after %.1f s: %ld moving frames, %ld still frames, %.1f render fps, %.1f display fps, "
                        "warp %.1f ms\n", t, frames_moving, frames_still, (frames_moving + frames_still) / t,
                        presents_total / t, warps_total ? 1000 * warp_time / warps_total : 0.0);
            break;
        }

        // Time of day moves smoothly towards its target in 5 s (between frames only: the
        // renderer reads the sky).
        double now = clock_s();
        if (tod != tod_target) {
            double step = std::min(0.1, now - last_loop) / 5.0;
            tod = tod < tod_target ? std::min(tod_target, tod + step) : std::max(tod_target, tod - step);
            apply_time_of_day(sky, post, day, night, tod);
            last_motion = now;
            hi_prev_valid = false;
        }
        last_loop = now;

        const bool moving = now - last_motion < 0.25;
        const view_pose pose = ctl.pose;
        auto t_frame0 = clock_s();

        if (moving) {
            // Half resolution, history from the last image (either size).
            std::swap(lo, lo_prev);
            if (s.full_geo) {
                // Geometry at full resolution, the half-resolution G-buffer taken from it.
                build_gbuffer(geo, pose, world, 0, 10, parallel, &light_move,
                              [&]() { update_camera(); present(false); });
                downsample_gbuffer(geo, *lo, parallel);
            } else {
                build_gbuffer(*lo, pose, world, 0, 10, parallel);
            }
            const frame_buffer* src = state == phase::still && hi_valid ? hi : (lo_valid ? lo_prev : nullptr);
            if (src) reproject(*lo, *src, s.move_history, parallel);
            else lo->clear_samples();
            lo_valid = true;
            if (state == phase::still && hi_valid) {
                std::swap(hi, hi_prev);
                hi_prev_valid = true;
                hi_valid = false;
            }
            state = phase::moving;

            sample_job job;
            job.world = &world; job.lighting = &light_move; job.depth = s.move_depth;
            job.subset = subset; job.frame = frame++;
            render_samples(*lo, job, parallel, [&]() { update_camera(); present(false); return false; });
            double ms = 1000 * (clock_s() - t_frame0);
            // Keep a moving frame around 1/8 s: render every pixel, half or a quarter of them.
            if (ms > 160 && subset < 4) subset *= 2;
            else if (ms < 60 && subset > 1) subset /= 2;

            if (s.denoise) denoise(*lo, den, dn, parallel);
            else { den.resize(lo->sum.size()); for (size_t k = 0; k < den.size(); k++) den[k] = lo->mean(k); }
            if (s.full_geo) {
                upsample_lighting(*lo, den, geo, up, parallel);
                post_frame(up, W, H, post, rgb, parallel);
                copy_display(disp, geo, rgb);
            } else {
                post_frame(den, LW, LH, post, rgb, parallel);
                copy_display(disp, *lo, rgb);
            }
            frames_moving++;
        } else {
            bool converged = hi_valid && hi->min_count() >= s.max_spp;
            if (!hi_valid || !same_pose(hi->pose, pose) || (photo ? aperture : 0.0) != hi_aperture) {
                // Start the still image: full resolution, full quality.
                double ap = photo ? aperture : 0.0;
                double focus = 10;
                if (photo) {
                    pinhole c;
                    c.setup(pose, W, H);
                    hit_record rec;
                    if (world.hit(c.center_ray(W / 2, H / 2), interval(0.001, infinity), rec))
                        focus = rec.t;
                }
                std::swap(hi, hi_prev);
                build_gbuffer(*hi, pose, world, ap, focus, parallel);
                if (hi_prev_valid && ap == hi_aperture && close_pose(hi_prev->pose, pose))
                    reproject(*hi, *hi_prev, 1e9, parallel);
                else if (lo_valid && ap == 0)
                    reproject(*hi, *lo, 1.0, parallel);
                else
                    hi->clear_samples();
                hi_aperture = ap; hi_focus = focus;
                hi_valid = true; hi_prev_valid = false;
                converged = false;
            }
            state = phase::still;
            if (converged) {
                glfwWaitEventsTimeout(0.03);
                present(false);
                if (want_shot) {
                    want_shot = false;
                    make_dirs(s.out_dir);
                    char name[160];
                    std::snprintf(name, sizeof(name), "/walkthrough_%02d.png", shot++);
                    if (save_png(s.out_dir + name, disp.rgb, disp.w, disp.h)) say("SCREENSHOT SAVED");
                }
                continue;
            }
            sample_job job;
            job.world = &world; job.lighting = &light_full; job.depth = s.depth;
            job.subset = 4;
            job.frame = frame++;
            render_samples(*hi, job, parallel, [&]() {
                update_camera(); present(false);
                return !same_pose(ctl.pose, pose) || view.should_close() ||
                       (photo ? aperture : 0.0) != hi_aperture || tod != tod_target;
            });
            if (s.denoise && hi->mean_count() < 512) denoise(*hi, den, dn, parallel);
            else { den.resize(hi->sum.size()); for (size_t k = 0; k < den.size(); k++) den[k] = hi->mean(k); }
            post_frame(den, W, H, post, rgb, parallel);
            copy_display(disp, *hi, rgb);
            frames_still++;
        }
        disp_pose = pose;
        disp_valid = true;
        double ft = clock_s() - t_frame0;
        frame_ms = 1000 * ft;
        render_fps = 0.7 * render_fps + 0.3 * (ft > 0 ? 1.0 / ft : 0.0);
        present(true);

        if (want_shot) {
            want_shot = false;
            make_dirs(s.out_dir);
            char name[160];
            std::snprintf(name, sizeof(name), "/walkthrough_%02d.png", shot++);
            if (save_png(s.out_dir + name, disp.rgb, disp.w, disp.h)) say("SCREENSHOT SAVED");
        }
    }

    view.close();
    return 0;
}
