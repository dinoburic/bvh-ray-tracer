//==============================================================================================
// Originally written in 2016 by Peter Shirley <ptrshrl@gmail.com>
//
// To the extent possible under law, the author(s) have dedicated all copyright and related and
// neighboring rights to this software to the public domain worldwide. This software is
// distributed without any warranty.
//
// You should have received a copy (see file COPYING.txt) of the CC0 Public Domain Dedication
// along with this software. If not, see <http://creativecommons.org/publicdomain/zero/1.0/>.
//==============================================================================================

#include "rtweekend.h"

#include "bvh.h"
#include "bvh4.h"
#include "camera.h"
#include "constant_medium.h"
#include "hittable.h"
#include "hittable_list.h"
#include "material.h"
#include "quad.h"
#include "sphere.h"
#include "texture.h"
#include "scenes.h"
#include "parallel_render.h"
#include "make_dirs.h"
#include "postprocess.h"
#include "neon_coast/scene_neon_coast.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>
#include <vector>


// A scene = its objects and the camera that looks at them. The functions below only build the
// scene; main() renders it (sequentially or in parallel, see parallel_render.h).
struct scene {
    hittable_list world;
    camera        cam;
    shared_ptr<scene_lighting> lighting;   // neon coast only: sky, sun and neon lights
    post_settings post;                    // neon coast only: tone mapping, bloom, ...
};


scene bouncing_spheres() {
    hittable_list world;

    auto checker = make_shared<checker_texture>(0.32, color(.2, .3, .1), color(.9, .9, .9));
    world.add(make_shared<sphere>(point3(0,-1000,0), 1000, make_shared<lambertian>(checker)));

    for (int a = -11; a < 11; a++) {
        for (int b = -11; b < 11; b++) {
            auto choose_mat = random_double();
            point3 center(a + 0.9*random_double(), 0.2, b + 0.9*random_double());

            if ((center - point3(4, 0.2, 0)).length() > 0.9) {
                shared_ptr<material> sphere_material;

                if (choose_mat < 0.8) {
                    // diffuse
                    auto albedo = color::random() * color::random();
                    sphere_material = make_shared<lambertian>(albedo);
                    // Motion blur: diffuse spheres move upward during the shutter interval.
                    // auto center2 = center + vec3(0, random_double(0,.5), 0);
                    // world.add(make_shared<sphere>(center, center2, 0.2, sphere_material));
                    world.add(make_shared<sphere>(center, 0.2, sphere_material));
                } else if (choose_mat < 0.95) {
                    // metal
                    auto albedo = color::random(0.5, 1);
                    auto fuzz = random_double(0, 0.5);
                    sphere_material = make_shared<metal>(albedo, fuzz);
                    world.add(make_shared<sphere>(center, 0.2, sphere_material));
                } else {
                    // glass
                    sphere_material = make_shared<dielectric>(1.5);
                    world.add(make_shared<sphere>(center, 0.2, sphere_material));
                }
            }
        }
    }

    auto material1 = make_shared<dielectric>(1.5);
    world.add(make_shared<sphere>(point3(0, 1, 0), 1.0, material1));

    auto material2 = make_shared<lambertian>(color(0.4, 0.2, 0.1));
    world.add(make_shared<sphere>(point3(-4, 1, 0), 1.0, material2));

    auto material3 = make_shared<metal>(color(0.7, 0.6, 0.5), 0.0);
    world.add(make_shared<sphere>(point3(4, 1, 0), 1.0, material3));

    world = hittable_list(make_bvh(world));

    camera cam;

    cam.aspect_ratio      = 16.0 / 9.0;
    cam.image_width       = 400;
    cam.samples_per_pixel = 100;
    cam.max_depth         = 50;
    cam.background        = color(0.70, 0.80, 1.00);

    cam.vfov     = 20;
    cam.lookfrom = point3(13,2,3);
    cam.lookat   = point3(0,0,0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0.6;
    cam.focus_dist    = 10.0;

    return {world, cam};
}


scene checkered_spheres() {
    hittable_list world;

    auto checker = make_shared<checker_texture>(0.32, color(.2, .3, .1), color(.9, .9, .9));

    world.add(make_shared<sphere>(point3(0,-10, 0), 10, make_shared<lambertian>(checker)));
    world.add(make_shared<sphere>(point3(0, 10, 0), 10, make_shared<lambertian>(checker)));

    camera cam;

    cam.aspect_ratio      = 16.0 / 9.0;
    cam.image_width       = 400;
    cam.samples_per_pixel = 100;
    cam.max_depth         = 50;
    cam.background        = color(0.70, 0.80, 1.00);

    cam.vfov     = 20;
    cam.lookfrom = point3(13,2,3);
    cam.lookat   = point3(0,0,0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {world, cam};
}


scene earth() {
    auto earth_texture = make_shared<image_texture>("earthmap.jpg");
    auto earth_surface = make_shared<lambertian>(earth_texture);
    auto globe = make_shared<sphere>(point3(0,0,0), 2, earth_surface);

    camera cam;

    cam.aspect_ratio      = 16.0 / 9.0;
    cam.image_width       = 400;
    cam.samples_per_pixel = 100;
    cam.max_depth         = 50;
    cam.background        = color(0.70, 0.80, 1.00);

    cam.vfov     = 20;
    cam.lookfrom = point3(0,0,12);
    cam.lookat   = point3(0,0,0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {hittable_list(globe), cam};
}


scene perlin_spheres() {
    hittable_list world;

    auto pertext = make_shared<noise_texture>(4);
    world.add(make_shared<sphere>(point3(0,-1000,0), 1000, make_shared<lambertian>(pertext)));
    world.add(make_shared<sphere>(point3(0,2,0), 2, make_shared<lambertian>(pertext)));

    camera cam;

    cam.aspect_ratio      = 16.0 / 9.0;
    cam.image_width       = 400;
    cam.samples_per_pixel = 100;
    cam.max_depth         = 50;
    cam.background        = color(0.70, 0.80, 1.00);

    cam.vfov     = 20;
    cam.lookfrom = point3(13,2,3);
    cam.lookat   = point3(0,0,0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {world, cam};
}


scene quads() {
    hittable_list world;

    // Materials
    auto left_red     = make_shared<lambertian>(color(1.0, 0.2, 0.2));
    auto back_green   = make_shared<lambertian>(color(0.2, 1.0, 0.2));
    auto right_blue   = make_shared<lambertian>(color(0.2, 0.2, 1.0));
    auto upper_orange = make_shared<lambertian>(color(1.0, 0.5, 0.0));
    auto lower_teal   = make_shared<lambertian>(color(0.2, 0.8, 0.8));

    // Quads
    world.add(make_shared<quad>(point3(-3,-2, 5), vec3(0, 0,-4), vec3(0, 4, 0), left_red));
    world.add(make_shared<quad>(point3(-2,-2, 0), vec3(4, 0, 0), vec3(0, 4, 0), back_green));
    world.add(make_shared<quad>(point3( 3,-2, 1), vec3(0, 0, 4), vec3(0, 4, 0), right_blue));
    world.add(make_shared<quad>(point3(-2, 3, 1), vec3(4, 0, 0), vec3(0, 0, 4), upper_orange));
    world.add(make_shared<quad>(point3(-2,-3, 5), vec3(4, 0, 0), vec3(0, 0,-4), lower_teal));

    camera cam;

    cam.aspect_ratio      = 1.0;
    cam.image_width       = 400;
    cam.samples_per_pixel = 100;
    cam.max_depth         = 50;
    cam.background        = color(0.70, 0.80, 1.00);

    cam.vfov     = 80;
    cam.lookfrom = point3(0,0,9);
    cam.lookat   = point3(0,0,0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {world, cam};
}


scene simple_light() {
    hittable_list world;

    auto pertext = make_shared<noise_texture>(4);
    world.add(make_shared<sphere>(point3(0,-1000,0), 1000, make_shared<lambertian>(pertext)));
    world.add(make_shared<sphere>(point3(0,2,0), 2, make_shared<lambertian>(pertext)));

    auto difflight = make_shared<diffuse_light>(color(4,4,4));
    world.add(make_shared<sphere>(point3(0,7,0), 2, difflight));
    world.add(make_shared<quad>(point3(3,1,-2), vec3(2,0,0), vec3(0,2,0), difflight));

    camera cam;

    cam.aspect_ratio      = 16.0 / 9.0;
    cam.image_width       = 400;
    cam.samples_per_pixel = 100;
    cam.max_depth         = 50;
    cam.background        = color(0,0,0);

    cam.vfov     = 20;
    cam.lookfrom = point3(26,3,6);
    cam.lookat   = point3(0,2,0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {world, cam};
}


scene cornell_box() {
    hittable_list world;

    auto red   = make_shared<lambertian>(color(.65, .05, .05));
    auto white = make_shared<lambertian>(color(.73, .73, .73));
    auto green = make_shared<lambertian>(color(.12, .45, .15));
    auto light = make_shared<diffuse_light>(color(15, 15, 15));

    world.add(make_shared<quad>(point3(555,0,0), vec3(0,555,0), vec3(0,0,555), green));
    world.add(make_shared<quad>(point3(0,0,0), vec3(0,555,0), vec3(0,0,555), red));
    world.add(make_shared<quad>(point3(343, 554, 332), vec3(-130,0,0), vec3(0,0,-105), light));
    world.add(make_shared<quad>(point3(0,0,0), vec3(555,0,0), vec3(0,0,555), white));
    world.add(make_shared<quad>(point3(555,555,555), vec3(-555,0,0), vec3(0,0,-555), white));
    world.add(make_shared<quad>(point3(0,0,555), vec3(555,0,0), vec3(0,555,0), white));

    shared_ptr<hittable> box1 = box(point3(0,0,0), point3(165,330,165), white);
    box1 = make_shared<rotate_y>(box1, 15);
    box1 = make_shared<translate>(box1, vec3(265,0,295));
    world.add(box1);

    shared_ptr<hittable> box2 = box(point3(0,0,0), point3(165,165,165), white);
    box2 = make_shared<rotate_y>(box2, -18);
    box2 = make_shared<translate>(box2, vec3(130,0,65));
    world.add(box2);

    camera cam;

    cam.aspect_ratio      = 1.0;
    cam.image_width       = 600;
    cam.samples_per_pixel = 200;
    cam.max_depth         = 50;
    cam.background        = color(0,0,0);

    cam.vfov     = 40;
    cam.lookfrom = point3(278, 278, -800);
    cam.lookat   = point3(278, 278, 0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {world, cam};
}


scene cornell_smoke() {
    hittable_list world;

    auto red   = make_shared<lambertian>(color(.65, .05, .05));
    auto white = make_shared<lambertian>(color(.73, .73, .73));
    auto green = make_shared<lambertian>(color(.12, .45, .15));
    auto light = make_shared<diffuse_light>(color(7, 7, 7));

    world.add(make_shared<quad>(point3(555,0,0), vec3(0,555,0), vec3(0,0,555), green));
    world.add(make_shared<quad>(point3(0,0,0), vec3(0,555,0), vec3(0,0,555), red));
    world.add(make_shared<quad>(point3(113,554,127), vec3(330,0,0), vec3(0,0,305), light));
    world.add(make_shared<quad>(point3(0,555,0), vec3(555,0,0), vec3(0,0,555), white));
    world.add(make_shared<quad>(point3(0,0,0), vec3(555,0,0), vec3(0,0,555), white));
    world.add(make_shared<quad>(point3(0,0,555), vec3(555,0,0), vec3(0,555,0), white));

    shared_ptr<hittable> box1 = box(point3(0,0,0), point3(165,330,165), white);
    box1 = make_shared<rotate_y>(box1, 15);
    box1 = make_shared<translate>(box1, vec3(265,0,295));

    shared_ptr<hittable> box2 = box(point3(0,0,0), point3(165,165,165), white);
    box2 = make_shared<rotate_y>(box2, -18);
    box2 = make_shared<translate>(box2, vec3(130,0,65));

    world.add(make_shared<constant_medium>(box1, 0.01, color(0,0,0)));
    world.add(make_shared<constant_medium>(box2, 0.01, color(1,1,1)));

    camera cam;

    cam.aspect_ratio      = 1.0;
    cam.image_width       = 600;
    cam.samples_per_pixel = 200;
    cam.max_depth         = 50;
    cam.background        = color(0,0,0);

    cam.vfov     = 40;
    cam.lookfrom = point3(278, 278, -800);
    cam.lookat   = point3(278, 278, 0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {world, cam};
}


scene final_scene(int image_width, int samples_per_pixel, int max_depth) {
    hittable_list world = final_scene_world();

    camera cam;

    cam.aspect_ratio      = 1.0;
    cam.image_width       = image_width;
    cam.samples_per_pixel = samples_per_pixel;
    cam.max_depth         = max_depth;
    cam.background        = color(0,0,0);

    cam.vfov     = 40;
    cam.lookfrom = point3(478, 278, -600);
    cam.lookat   = point3(278, 278, 0);
    cam.vup      = vec3(0,1,0);

    cam.defocus_angle = 0;

    return {world, cam};
}


// Neon coast (src/neon_coast): the scene made for the GPU part of the project.
scene neon_coast(int image_width, int samples_per_pixel, int max_depth) {
    nc::neon_coast_result r = nc::build_neon_coast(image_width, samples_per_pixel, max_depth);
    scene sc;
    sc.world    = r.world;
    sc.cam      = r.cam;
    sc.lighting = r.lighting;
    sc.post     = r.post;
    sc.cam.lighting = sc.lighting.get();
    return sc;
}


//----------------------------------------------------------------------------------------------
// Command line
//----------------------------------------------------------------------------------------------

struct settings {
    int         scene   = 10;     // 1-8 small scenes, 9/10 = final scene, 11/12 = neon coast
    int         width   = 0;      // 0 = the scene's own value
    int         spp     = 0;      // samples per pixel, 0 = the scene's own value
    int         depth   = 0;      // max ray depth, 0 = the scene's own value
    render_mode mode    = render_mode::sequential;
    bvh_kind    bvh     = bvh_kind::binary;
    int         threads = 1;
    unsigned    seed    = 0;
    std::string out     = "-";    // "-" = PPM to standard output, "none" = no image
};

static void print_usage() {
    std::clog <<
        "Usage: raytracer [options] > image.ppm\n"
        "  --scene N      1 bouncing spheres, 2 checkered, 3 earth, 4 perlin, 5 quads,\n"
        "                 6 simple light, 7 cornell box, 8 cornell smoke,\n"
        "                 9 final scene 800x800 10000 spp depth 40,\n"
        "                 10 final scene 400x400 1000 spp depth 20 (default),\n"
        "                 11 neon coast 1280x720 256 spp depth 10,\n"
        "                 12 neon coast 1920x1080 1024 spp depth 12\n"
        "  --width W      image width (default: the scene's)\n"
        "  --spp N        samples per pixel (default: the scene's)\n"
        "  --depth D      max ray depth (default: the scene's)\n"
        "  --mode M       sequential (default) or openmp\n"
        "  --threads T    number of OpenMP threads, 0 = all hardware threads\n"
        "                 (the OpenMP schedule is taken from OMP_SCHEDULE, e.g. guided,1;\n"
        "                 if it is not set, dynamic,1)\n"
        "  --bvh B        binary (default), bvh4 or bvh4-simd (needs an AVX2 build), see bvh4.h\n"
        "  --seed S       random seed of the samples (the scene itself stays the same)\n"
        "  --out FILE     write the PPM image to FILE; - = standard output (default),\n"
        "                 none = do not write it (for time measurements)\n"
        "\n"
        "At the end one line for scripts is printed to standard error:\n"
        "  RESULT scene=.. width=.. height=.. spp=.. depth=.. mode=.. threads=.. bvh=.. build_s=.. render_s=..\n";
}

static bool parse_args(int argc, char** argv, settings& s) {
    for (int a = 1; a < argc; a++) {
        std::string arg = argv[a];
        if (a + 1 >= argc) return false;
        std::string val = argv[++a];

        if      (arg == "--scene")   s.scene   = std::atoi(val.c_str());
        else if (arg == "--width")   s.width   = std::atoi(val.c_str());
        else if (arg == "--spp")     s.spp     = std::atoi(val.c_str());
        else if (arg == "--depth")   s.depth   = std::atoi(val.c_str());
        else if (arg == "--threads") s.threads = std::atoi(val.c_str());
        else if (arg == "--seed")    s.seed    = unsigned(std::strtoul(val.c_str(), nullptr, 10));
        else if (arg == "--out")     s.out     = val;
        else if (arg == "--mode") { if (!parse_render_mode(val, s.mode)) return false; }
        else if (arg == "--bvh")  { if (!parse_bvh_kind(val, s.bvh)) return false; }
        else return false;
    }
    return s.scene >= 1 && s.scene <= 12 && s.width >= 0 && s.spp >= 0 && s.depth >= 0 &&
           s.threads >= 0;
}

static scene build_scene(int n) {
    switch (n) {
        case 1:  return bouncing_spheres();
        case 2:  return checkered_spheres();
        case 3:  return earth();
        case 4:  return perlin_spheres();
        case 5:  return quads();
        case 6:  return simple_light();
        case 7:  return cornell_box();
        case 8:  return cornell_smoke();
        case 9:  return final_scene(800, 10000, 40);
        case 11: return neon_coast(1280,  256, 10);
        case 12: return neon_coast(1920, 1024, 12);
        default: return final_scene(400,  1000, 20);
    }
}

static bool write_ppm(std::ostream& out, const std::vector<color>& image, int width, int height) {
    out << "P3\n" << width << ' ' << height << "\n255\n";
    for (const color& c : image) write_color(out, c);
    return bool(out);
}


int main(int argc, char** argv) {
    settings s;
    if (!parse_args(argc, argv, s)) {
        print_usage();
        return 1;
    }
    if (s.mode == render_mode::sequential) s.threads = 1;
    if (s.threads == 0) s.threads = int(std::max(1u, std::thread::hardware_concurrency()));

    if (s.bvh == bvh_kind::bvh4_simd && !bvh4_simd_available()) {
        std::cerr << "ERROR: --bvh bvh4-simd is not available in this build (built without AVX2,"
                     " see ENABLE_AVX2 in CMakeLists.txt).\n";
        return 3;
    }
    selected_bvh_kind() = s.bvh;   // before the scene is built: make_bvh() reads it

    // Scene and BVH (always on the main thread, before rendering: same scene on every run).
    auto t0 = std::chrono::steady_clock::now();
    scene sc = build_scene(s.scene);
    if (s.width > 0) sc.cam.image_width       = s.width;
    if (s.spp   > 0) sc.cam.samples_per_pixel = s.spp;
    if (s.depth > 0) sc.cam.max_depth         = s.depth;
    sc.cam.prepare();
    auto t1 = std::chrono::steady_clock::now();

    const int width = sc.cam.width(), height = sc.cam.height();
    std::clog << "Scene " << s.scene << ": " << width << "x" << height << ", "
              << sc.cam.samples_per_pixel << " spp, depth " << sc.cam.max_depth << ", "
              << render_mode_name(s.mode) << ", " << s.threads << " thread(s), BVH "
              << bvh_kind_name(s.bvh) << "\n";

    std::vector<color> image;
    if (!render_image(sc.cam, sc.world, image, s.mode, s.threads, s.seed)) {
        std::cerr << "ERROR: mode '" << render_mode_name(s.mode)
                  << "' is not available in this build (built without OpenMP?).\n";
        return 3;
    }
    if (sc.post.enabled) postprocess(image, width, height, sc.post);
    auto t2 = std::chrono::steady_clock::now();

    std::chrono::duration<double> build_s = t1 - t0, render_s = t2 - t1;
    std::clog << "Render time: " << render_s.count() << " seconds (scene + BVH: "
              << build_s.count() << " s)\n";

    if (s.out == "-") {
        write_ppm(std::cout, image, width, height);
    } else if (s.out != "none") {
        make_parent_dirs(s.out);   // e.g. creates output/ for --out output/image.ppm
        std::ofstream file(s.out);
        if (!write_ppm(file, image, width, height)) {
            std::cerr << "ERROR: could not write " << s.out << "\n";
            return 2;
        }
    }

    char line[256];
    std::snprintf(line, sizeof(line),
                  "RESULT scene=%d width=%d height=%d spp=%d depth=%d mode=%s threads=%d "
                  "bvh=%s build_s=%.4f render_s=%.4f\n",
                  s.scene, width, height, sc.cam.samples_per_pixel, sc.cam.max_depth,
                  render_mode_name(s.mode), s.threads, bvh_kind_name(s.bvh), build_s.count(),
                  render_s.count());
    std::clog << line;
    return 0;
}
