#ifndef SKY_H
#define SKY_H
//==============================================================================================
// SUNSET SKY: the light that comes from "infinity" in the neon coast scene.
//
// Instead of one background color, every direction has its own radiance:
//   - a gradient from a warm, bright horizon to a deep blue-violet zenith, warmer and brighter
//     on the side of the sun, pinker and more violet away from it;
//   - a glow (halo) around the sun, like the light scattered by the air near the sun;
//   - a layer of thin clouds (procedural noise projected onto a plane high above), lit from
//     below: golden near the sun, pink and violet elsewhere;
//   - the sun disk itself, with darker edges (limb darkening).
//
// The sun is also sampled directly by the path tracer (path_tracer.h): a diffuse surface shoots
// one shadow ray towards a random point of the sun disk. A ray that leaves a diffuse surface
// and happens to hit the sun must then not add it again, so radiance(dir, with_sun=false)
// returns the sky without the disk.
//
// Haze (aerial perspective): along a ray of length d a part 1 - exp(-density * d) of the light
// is replaced by the haze color, the color of the horizon in that direction, so far buildings
// and palms fade into the sunset like in a photo.
//
// Everything here is deterministic (integer hash noise, no random generator), so the sky is
// the same on every computer and on the GPU.
//==============================================================================================

#include "rtweekend.h"
#include "proc_noise.h"


class sunset_sky {
  public:
    vec3   sun_dir;                  // unit vector towards the sun
    double sun_radius   = 0.012;     // angular radius in radians (~0.7 deg, larger than real)
    color  sun_color    = color(1.0, 0.55, 0.22);   // color of the sun light near the horizon
    double sun_power    = 9.0;       // irradiance of the sun on a surface facing it

    color  zenith       = color(0.035, 0.050, 0.16);
    color  upper        = color(0.20, 0.12, 0.30);
    color  horizon_away = color(0.85, 0.36, 0.40);
    color  horizon_sun  = color(2.40, 1.05, 0.35);
    color  below        = color(0.06, 0.05, 0.08);   // under the horizon (rarely seen)
    double sky_scale    = 1.0;

    color  cloud_tint   = color(1, 1, 1);   // multiplies the cloud colors (darker at night)
    double halo_strength = 3.0;      // glow around the sun
    double cloud_amount  = 0.55;     // 0 = no clouds
    double cloud_height  = 2500;     // height of the cloud plane (m)
    double haze_density  = 1.0 / 1400.0;   // 1/m

    sunset_sky(double sun_azimuth_deg, double sun_elevation_deg) {
        set_sun(sun_azimuth_deg, sun_elevation_deg);
    }

    // Moves the sun (degrees). Azimuth 0 = looking down -z, positive = towards +x.
    void set_sun(double sun_azimuth_deg, double sun_elevation_deg) {
        double az = degrees_to_radians(sun_azimuth_deg);
        double el = degrees_to_radians(sun_elevation_deg);
        sun_dir = unit_vector(vec3(std::sin(az) * std::cos(el), std::sin(el),
                                   -std::cos(az) * std::cos(el)));
    }

    // Radiance arriving from unit direction d. sun_blur > 0 (radians): the sun disk is seen
    // larger and dimmer, with the same total power (used after blurry reflections, see
    // path_tracer.h).
    color radiance(const vec3& d, bool with_sun, double sun_blur = 0) const {
        color c = gradient(d);

        // Clouds (only above the horizon).
        if (cloud_amount > 0 && d.y() > 0.004) {
            double alpha;
            color cc = cloud(d, alpha);
            c = (1 - alpha) * c + alpha * cc;
        }

        if (with_sun) {
            double cos_g = dot(d, sun_dir);
            if (sun_blur <= sun_radius) {
                double cos_r = std::cos(sun_radius);
                if (cos_g > cos_r) {
                    // Limb darkening: the edge of the disk is darker than the middle.
                    double x = std::sqrt(std::fmax(0.0, 1 - (1 - cos_g) / (1 - cos_r)));
                    c += sun_disk_radiance() * (0.55 + 0.45 * x);
                }
            } else {
                double cos_b = std::cos(sun_blur);
                if (cos_g > cos_b)
                    c += sun_disk_radiance() * (solid_angle() / (2 * pi * (1 - cos_b)));
            }
        }
        return sky_scale * c;
    }

    // Haze color seen in direction d (the horizon color in that direction, slightly dimmer).
    color haze_color(const vec3& d) const {
        vec3 h = unit_vector(vec3(d.x(), 0.03, d.z()));
        return 0.85 * sky_scale * gradient(h);
    }

    // Radiance of the sun disk such that the irradiance it gives is sun_power * sun_color.
    color sun_disk_radiance() const {
        return (sun_power / solid_angle()) * sun_color * sun_transmittance();
    }

    // Irradiance from the sun (radiance * solid angle) on a surface facing it.
    color sun_irradiance() const { return sun_power * sun_color * sun_transmittance(); }

    double solid_angle() const { return 2 * pi * (1 - std::cos(sun_radius)); }

    // Random direction inside the sun disk (uniform over its solid angle).
    vec3 sample_sun() const {
        double cos_r = std::cos(sun_radius);
        double z = 1 - random_double() * (1 - cos_r);
        double phi = 2 * pi * random_double();
        double s = std::sqrt(std::fmax(0.0, 1 - z * z));
        vec3 helper = std::fabs(sun_dir.y()) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0);
        vec3 e1 = unit_vector(cross(helper, sun_dir)), e2 = cross(sun_dir, e1);
        return s * std::cos(phi) * e1 + s * std::sin(phi) * e2 + z * sun_dir;
    }

  private:
    static double smoothstep(double a, double b, double x) { return pnoise::smoothstep(a, b, x); }
    static double fbm(double x, double y, int octaves) { return pnoise::fbm2(x, y, octaves); }

    static color lerp(const color& a, const color& b, double t) { return (1 - t) * a + t * b; }

    // Light of the sun after passing under the cloud layer (clouds do not cover the sun here).
    double sun_transmittance() const { return 1.0; }

    // --- sky gradient ------------------------------------------------------------------------
    color gradient(const vec3& d) const {
        double e = d.y();
        double cos_g = dot(d, sun_dir);
        double sunward = std::pow(0.5 * (1 + cos_g), 3.0);            // 1 at the sun, 0 opposite
        // Horizontal closeness to the sun (ignores elevation) for the horizon band.
        vec3 dh = vec3(d.x(), 0, d.z()), sh = vec3(sun_dir.x(), 0, sun_dir.z());
        double hl = dh.length() * sh.length();
        double az_close = hl > 0 ? 0.5 * (1 + dot(dh, sh) / hl) : 0.5;
        double band = std::pow(az_close, 4.0);

        if (e < 0) {
            // Below the horizon: fade from the horizon color to dark.
            color h = lerp(horizon_away, horizon_sun, band);
            return lerp(h, below, smoothstep(0.0, 0.08, -e));
        }

        color horizon = lerp(horizon_away, horizon_sun, band);
        // A thin bright band right at the horizon, wider near the sun.
        color c = lerp(horizon, upper, smoothstep(0.0, 0.22 + 0.12 * band, e));
        c = lerp(c, zenith, smoothstep(0.15, 0.85, e));

        // Halo around the sun: narrow bright core and a wide soft glow.
        double g = std::acos(std::fmin(1.0, std::fmax(-1.0, cos_g)));
        c += halo_strength * sun_color * (0.9 * std::exp(-g / 0.035) + 0.22 * std::exp(-g / 0.22));
        c += 0.15 * sunward * horizon_sun * std::exp(-e / 0.08);
        return c;
    }

    // --- clouds ------------------------------------------------------------------------------
    color cloud(const vec3& d, double& alpha) const {
        // Point where the ray meets the cloud plane, in km.
        double t = cloud_height / d.y();
        double x = d.x() * t / 1000.0, z = d.z() * t / 1000.0;
        // Stretched noise gives long streaks (cirrus / altocumulus at sunset).
        double n = fbm(x * 0.55 + 3.7, z * 0.18 - 1.3, 6);
        double n2 = fbm(x * 2.2 - 11.0, z * 0.9 + 4.0, 4);
        double dens = smoothstep(1.0 - cloud_amount, 1.05 - cloud_amount * 0.55, 0.75 * n + 0.25 * n2);
        // Far clouds (near the horizon) are thinner and fade into the haze.
        double fade = smoothstep(0.004, 0.10, d.y());
        alpha = 0.85 * dens * fade;

        double cos_g = dot(d, sun_dir);
        double sunward = std::pow(0.5 * (1 + cos_g), 6.0);
        double low = 1 - smoothstep(0.02, 0.35, d.y());                 // low clouds: warmer
        color dark  = color(0.16, 0.08, 0.20);                          // violet underside
        color pink  = color(1.20, 0.42, 0.52);
        color gold  = color(3.20, 1.45, 0.45);
        color c = lerp(dark, pink, 0.35 + 0.65 * low);
        c = lerp(c, gold, std::fmin(1.0, sunward * 1.6));
        // Thin edges of a cloud catch more light (silver / golden lining).
        c += (1 - dens) * 0.8 * sunward * gold;
        return c * cloud_tint;
    }
};


#endif
