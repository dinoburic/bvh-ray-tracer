#ifndef CAMERA_H
#define CAMERA_H
//==============================================================================================
// HEADER DEDICATED TO CAMERA, PICTURE, AND RENDERING PARAMETERS
//==============================================================================================

#include "hittable.h"
#include "material.h"

#include <vector>


class camera {
  public:
    double aspect_ratio      = 1.0;  // Ratio of image width over height
    int    image_width       = 100;  // Rendered image width in pixel count
    int    samples_per_pixel = 10;   // Count of random samples for each pixel
    int    max_depth         = 10;   // Maximum number of ray bounces into scene
    color  background;               // Scene background color

    double vfov     = 90;              // Vertical view angle (field of view)
    point3 lookfrom = point3(0,0,0);   // Point camera is looking from
    point3 lookat   = point3(0,0,-1);  // Point camera is looking at
    vec3   vup      = vec3(0,1,0);     // Camera-relative "up" direction

    double defocus_angle = 0;  // Variation angle of rays through each pixel
    double focus_dist = 10;    // Distance from camera lookfrom point to plane of perfect focus

    // Sequential render of the whole image, written as PPM to standard output. Used by the
    // small scenes; raytracer's main() uses render_image() from parallel_render.h instead.
    void render(const hittable& world) {
        initialize();

        std::cout << "P3\n" << image_width << ' ' << image_height << "\n255\n";

        std::vector<color> row(image_width);
        for (int j = 0; j < image_height; j++) {
            std::clog << "\rScanlines remaining: " << (image_height - j) << ' ' << std::flush;
            render_row(j, world, row.data());
            for (int i = 0; i < image_width; i++)
                write_color(std::cout, row[i]);
        }

        std::clog << "\rDone.                 \n";
    }

    // --- Hooks for parallel rendering (parallel_render.h) -----------------------------------
    // Renders row j of the image: the averaged linear color of every pixel of the row is
    // written to out[0 .. image_width-1]. prepare() must have been called before.
    //
    // Before the row, the random generator of the calling thread is restarted from a seed that
    // depends only on (seed, j). A row therefore gets the same random numbers no matter which
    // thread renders it and in which order, so a parallel render gives EXACTLY the same image
    // as the sequential one (useful to check that the parallel code is correct).
    //
    // Const and touches nothing shared, so any number of threads can call it at once for
    // different rows.
    void render_row(int j, const hittable& world, color* out, unsigned seed = 0) const {
        rtw_seed(row_seed(seed, j));
        for (int i = 0; i < image_width; i++) {
            color pixel_color(0,0,0);
            for (int sample = 0; sample < samples_per_pixel; sample++) {
                ray r = get_ray(i, j);
                pixel_color += ray_color(r, max_depth, world);
            }
            out[i] = pixel_samples_scale * pixel_color;
        }
    }

    // Renders the tile [x0, x1) x [y0, y1) of the image into image[j * image_width + i]
    // (the whole image buffer, row 0 = top). Like render_row(), the random generator of the
    // calling thread is first restarted from tile_seed(seed, tile), so a tile gets the same
    // random numbers no matter which thread renders it: a tiled render gives the same image
    // with every thread count and every schedule. (It is NOT the same image as the row render,
    // because the pixels of a row are split between several tiles and get other random numbers;
    // the noise is statistically the same.)
    void render_tile(int x0, int y0, int x1, int y1, const hittable& world, color* image,
                     unsigned seed, int tile) const {
        rtw_seed(row_seed(seed ^ 0x5BD1E995u, tile));
        for (int j = y0; j < y1; j++) {
            for (int i = x0; i < x1; i++) {
                color pixel_color(0,0,0);
                for (int sample = 0; sample < samples_per_pixel; sample++) {
                    ray r = get_ray(i, j);
                    pixel_color += ray_color(r, max_depth, world);
                }
                image[size_t(j) * image_width + i] = pixel_samples_scale * pixel_color;
            }
        }
    }

    // Image width in pixels (after prepare() the height is height()).
    int width() const { return image_width; }

    // --- Hooks used by the animation (animation.cc) ---------------------------------------
    // Prepares the camera after lookfrom/lookat/... were changed; must be called before
    // sample_pixel(). render() calls this itself.
    void prepare() { initialize(); }

    // Image height in pixels, valid after prepare().
    int height() const { return image_height; }

    // Returns the averaged (linear, not gamma-corrected) color of pixel (i, j).
    // Const and side-effect free on the camera, so it can be called from several threads.
    color sample_pixel(int i, int j, const hittable& world) const {
        color pixel_color(0,0,0);
        for (int sample = 0; sample < samples_per_pixel; sample++) {
            ray r = get_ray(i, j);
            pixel_color += ray_color(r, max_depth, world);
        }
        return pixel_samples_scale * pixel_color;
    }

    // --- Hooks used by the reprojection in interactive.cc ----------------------------------
    // Traces the ray through the CENTER of pixel (i, j) (no jitter, no defocus) and returns
    // whether it hits something. On a hit `p` is the world position of the first surface,
    // on a miss `p` is a point very far along the ray (stands for the background direction).
    // This is the per-pixel "G-buffer" that motion vectors are computed from.
    bool primary_hit(int i, int j, const hittable& world, point3& p) const {
        ray r(center, pixel00_loc + i * pixel_delta_u + j * pixel_delta_v - center);
        hit_record rec;
        if (world.hit(r, interval(0.001, infinity), rec)) {
            p = rec.p;
            return true;
        }
        p = center + 1e7 * unit_vector(r.direction());
        return false;
    }

    // Projects a world point onto this camera's image. Returns false if the point is behind
    // the camera, otherwise (px, py) are continuous pixel coordinates in which the center of
    // pixel (i, j) is exactly (i, j). The result may lie outside the image.
    bool project(const point3& p, double& px, double& py) const {
        vec3   d     = p - center;
        double depth = dot(d, -w);                       // distance along the view direction
        if (depth <= 1e-9) return false;
        vec3 rel = center + d * (focus_dist / depth) - pixel00_loc;   // point on image plane
        px = dot(rel, pixel_delta_u) / pixel_delta_u.length_squared();
        py = dot(rel, pixel_delta_v) / pixel_delta_v.length_squared();
        return true;
    }

  private:
    // Mixes the image seed and the row number into a well spread 32-bit seed (splitmix32), so
    // neighbouring rows do not get similar random sequences.
    static unsigned row_seed(unsigned seed, int j) {
        unsigned z = seed * 0x9E3779B9u + unsigned(j) + 1u;
        z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
        z = (z ^ (z >> 13)) * 0xC2B2AE35u;
        return z ^ (z >> 16);
    }

    int    image_height;         // Rendered image height
    double pixel_samples_scale;  // Color scale factor for a sum of pixel samples
    point3 center;               // Camera center
    point3 pixel00_loc;          // Location of pixel 0, 0
    vec3   pixel_delta_u;        // Offset to pixel to the right
    vec3   pixel_delta_v;        // Offset to pixel below
    vec3   u, v, w;              // Camera frame basis vectors
    vec3   defocus_disk_u;       // Defocus disk horizontal radius
    vec3   defocus_disk_v;       // Defocus disk vertical radius

    void initialize() {
        image_height = int(image_width / aspect_ratio);
        image_height = (image_height < 1) ? 1 : image_height;

        pixel_samples_scale = 1.0 / samples_per_pixel;

        center = lookfrom;

        // Determine viewport dimensions.
        auto theta = degrees_to_radians(vfov);
        auto h = std::tan(theta/2);
        auto viewport_height = 2 * h * focus_dist;
        auto viewport_width = viewport_height * (double(image_width)/image_height);

        // Calculate the u,v,w unit basis vectors for the camera coordinate frame.
        w = unit_vector(lookfrom - lookat);
        u = unit_vector(cross(vup, w));
        v = cross(w, u);

        // Calculate the vectors across the horizontal and down the vertical viewport edges.
        vec3 viewport_u = viewport_width * u;    // Vector across viewport horizontal edge
        vec3 viewport_v = viewport_height * -v;  // Vector down viewport vertical edge

        // Calculate the horizontal and vertical delta vectors from pixel to pixel.
        pixel_delta_u = viewport_u / image_width;
        pixel_delta_v = viewport_v / image_height;

        // Calculate the location of the upper left pixel.
        auto viewport_upper_left = center - (focus_dist * w) - viewport_u/2 - viewport_v/2;
        pixel00_loc = viewport_upper_left + 0.5 * (pixel_delta_u + pixel_delta_v);

        // Calculate the camera defocus disk basis vectors.
        auto defocus_radius = focus_dist * std::tan(degrees_to_radians(defocus_angle / 2));
        defocus_disk_u = u * defocus_radius;
        defocus_disk_v = v * defocus_radius;
    }

    ray get_ray(int i, int j) const {
		// ANTIALIASING: For each pixel, we generate a ray that is randomly offset within the pixel area to reduce aliasing artifacts.
        // Construct a camera ray originating from the defocus disk and directed at a randomly
        // sampled point around the pixel location i, j.

        auto offset = sample_square();
        auto pixel_sample = pixel00_loc
                          + ((i + offset.x()) * pixel_delta_u)
                          + ((j + offset.y()) * pixel_delta_v);

        auto ray_origin = (defocus_angle <= 0) ? center : defocus_disk_sample();
        auto ray_direction = pixel_sample - ray_origin;

        return ray(ray_origin, ray_direction);
    }

    vec3 sample_square() const {
        // Returns the vector to a random point in the [-.5,-.5]-[+.5,+.5] unit square.
        return vec3(random_double() - 0.5, random_double() - 0.5, 0);
    }

    vec3 sample_disk(double radius) const {
        // Returns a random point in the unit (radius 0.5) disk centered at the origin.
        return radius * random_in_unit_disk();
    }

    point3 defocus_disk_sample() const {
        // Returns a random point in the camera defocus disk.
        auto p = random_in_unit_disk();
        return center + (p[0] * defocus_disk_u) + (p[1] * defocus_disk_v);
    }

    color ray_color(const ray& r, int depth, const hittable& world) const {
        // If we've exceeded the ray bounce limit, no more light is gathered.
        if (depth <= 0)
            return color(0,0,0);

        hit_record rec;

        // If the ray hits nothing, return the background color.
        if (!world.hit(r, interval(0.001, infinity), rec))
            return background;

        ray scattered;
        color attenuation;
        color color_from_emission = rec.mat->emitted(rec.u, rec.v, rec.p);

        if (!rec.mat->scatter(r, rec, attenuation, scattered))
            return color_from_emission;

        color color_from_scatter = attenuation * ray_color(scattered, depth-1, world);

        return color_from_emission + color_from_scatter;
    }
};


#endif
