#ifndef PATH_TRACER_H
#define PATH_TRACER_H
//==============================================================================================
// PATH TRACER WITH LIGHT SAMPLING, used by scenes that have a scene_lighting (the neon coast).
//
// The classic ray_color of the book (camera.h) follows one random path and only collects light
// when the path happens to hit a light. That is fine for a big lamp, but the neon coast is lit
// by a small sun and thousands of thin neon tubes, which random paths almost never hit. Here the
// lights are also sampled directly at the surfaces the path visits ("next event estimation"):
//
//   1. the sun: a shadow ray towards a random point of the sun disk (soft shadows);
//   2. the neon tubes: one tube chosen with RIS (lights.h) and a shadow ray to it.
//
// This is done for diffuse surfaces and for blurry reflections (wet asphalt, rough metal); a
// blurry reflection is a "fuzzy mirror" whose density of directions is known in closed form
// (lobe_eval below), so the light it reflects can be computed for a sampled light direction.
// Two-layer materials (glossy: clear coat over a colored base) get the light sampled for both
// layers with their full weights, while the path itself continues through one of them.
// To not count light twice, a path that leaves a surface where the lights were sampled ignores
// the sun disk and the tubes if it hits them; after a sharp mirror bounce (puddles, car paint,
// glass) it keeps them, so reflections of the sun and of the neon signs stay sharp.
//
// Other parts:
//   - the sky (sky.h) is the background and lights the scene softly through the bounces;
//   - haze: every segment of the path fades into the haze color with distance;
//   - sun shafts ("god rays"): the haze also scatters sunlight towards the camera. One random
//     point on the camera ray (and on mirror reflections of it) gets a shadow ray to the sun;
//     where palms and buildings block the sun the air stays dark, so beams of light appear.
//     Single scattering with the Henyey-Greenstein phase function (strongly forward: the beams
//     are brightest when looking towards the sun);
//   - russian roulette ends long paths early without bias;
//   - `clamp_indirect` limits the brightness of one contribution once the path has passed a
//     diffuse surface, which removes rare very bright dots (fireflies) at the cost of a little
//     lost light; mirror reflections of the sun seen directly stay unclamped (they make the
//     glints and the bloom). For the same reason the sun is not collected by a mirror bounce
//     after a diffuse one (no sun caustics: they are rare paths with huge values);
//   - "filter glossy": after a diffuse bounce every reflection is treated as at least
//     `filter_glossy` wide, and a slightly blurry reflection seen directly sees a slightly
//     larger sun (with the same power). Reflected light keeps its amount but arrives smoothly
//     instead of in rare, extremely bright samples (small bias, much less noise).
//
// The loop is iterative (no recursion) and reads only shared, read-only data, so it is safe to
// call from many threads, and it maps directly onto a GPU kernel later.
//==============================================================================================

#include "hittable.h"
#include "lights.h"
#include "material.h"
#include "sky.h"


struct scene_lighting {
    shared_ptr<sunset_sky> sky;          // may be null: black background, no sun
    tube_light_list        tubes;        // sampled neon tubes (finalize() before rendering)
    double clamp_indirect = 4.0;         // max luminance of one contribution after a diffuse bounce
    double filter_glossy  = 0.4;         // min. lobe width of reflections after a diffuse bounce
    double clamp_lobe_tubes = 20.0;      // max luminance of the tube light seen through a blurry
                                         // reflection (0 = no limit), see sample_tubes
    double shaft_strength = 0.0;         // sun shafts: scattering = strength * haze density
    double shaft_range    = 400.0;       // sun shafts: length of the ray that is considered (m)
    double shaft_g        = 0.72;        // sun shafts: Henyey-Greenstein asymmetry
    int    rr_start       = 3;           // bounce from which russian roulette is used
    int    ris_candidates = 16;          // M for the tube light RIS
    double glossy_nee_min = 0.06;        // blurry reflections with a larger spread sample the
                                         // sun and the tubes directly (sharper ones find them
                                         // by themselves)
    double sun_blur_scale = 0.5;         // filter glossy: sun radius = scale * lobe spread
    double sun_lobe_scale = 1.0;         // art control: brightness of the sun seen through a
                                         // blurry reflection (the glare on the wet street);
                                         // 1 = physical, sharp mirror images are not affected
};


inline double pt_luminance(const color& c) {
    return 0.2126 * c.x() + 0.7152 * c.y() + 0.0722 * c.z();
}


// Direct light from the sun at point p with (shading) normal n, for a Lambert surface with
// albedo 1: E_sun * cos / pi, or 0 if something is in the way.
inline color sample_sun(const scene_lighting& L, const hittable& world, const point3& p,
                        const vec3& n, const vec3& geo_n) {
    const sunset_sky& sky = *L.sky;
    vec3 l = sky.sample_sun();
    double cos_s = dot(n, l);
    if (cos_s <= 0 || dot(geo_n, l) <= 0) return color(0, 0, 0);
    hit_record tmp;
    if (world.hit(ray(p, l), interval(0.001, infinity), tmp)) return color(0, 0, 0);
    return sky.sun_irradiance() * (cos_s / pi);
}


// How a surface point reflects light coming from direction l (unit), per unit solid angle:
//   diffuse lobe:  cos / pi                          (Lambert, albedo 1)
//   fuzzy mirror:  density of the directions "axis + r * random vector" at l
// The fuzzy mirror density: the ray from the point in direction l meets the sphere of radius r
// around the tip of `axis` at distances t = a +- s, a = l . axis, s = sqrt(a^2 - 1 + r^2)
// (only inside the cone a^2 > 1 - r^2). Changing the uniform density to solid angle gives
//   random vector in the ball:      (t+^3 - t-^3) / (4 pi r^3) = s (3 a^2 + s^2) / (2 pi r^3)
//   random vector on the sphere:    (t+^2 + t-^2) / (4 pi r s) = (a^2 + s^2) / (2 pi r s)
// Micro-facet lobe: the tilted normal h has the ball density around the normal `axis` (or the
// GGX density D(h) cos(theta_h) = alpha^2 / (pi cos^3 (alpha^2 + tan^2)^2), alpha = r); the
// mirrored direction l then has the density p(h) / (4 |v . h|), h = unit(v + l), v = towards
// the viewer (the usual change of variables of micro-facet models).
struct lobe_eval {
    bool   diffuse;
    vec3   n;          // shading normal (diffuse)
    vec3   axis;       // mirror direction (fuzzy mirror) or normal (micro-facet)
    double r;          // spread (fuzzy mirror)
    bool   ball;       // random vector in the ball (true) or on the sphere
    bool   facet;      // micro-facet lobe
    vec3   v;          // towards the viewer (micro-facet)
    bool   ggx;        // micro-facet normals from GGX instead of the ball

    static double ggx_density(double c, double alpha) {
        if (c <= 1e-6) return 0;
        double c2 = c * c, t2 = (1 - c2) / c2, a2 = alpha * alpha;
        double k = a2 + t2;
        return a2 / (pi * c2 * c * k * k);
    }

    static double cone_density(double a, double r, bool ball) {
        if (a <= 0) return 0;
        double D = a * a - 1 + r * r;
        if (D <= 0) return 0;
        double s = std::sqrt(D);
        if (ball) return s * (3 * a * a + D) / (2 * pi * r * r * r);
        s = std::fmax(s, 0.05 * r);            // the sphere version is infinite at the cone edge
        return (a * a + D) / (2 * pi * r * s);
    }

    double operator()(const vec3& l) const {
        if (diffuse) { double c = dot(n, l); return c > 0 ? c / pi : 0; }
        if (facet) {
            vec3 hv = v + l;
            double len = hv.length();
            if (len < 1e-9) return 0;
            vec3 h = hv / len;
            double vh = dot(v, h);
            if (vh <= 1e-4) return 0;
            double ph = ggx ? ggx_density(dot(h, axis), r) : cone_density(dot(h, axis), r, true);
            return ph / (4 * vh);
        }
        return cone_density(dot(l, axis), r, ball);
    }
};


// Direct light from the sun through a blurry reflection lobe f: E_sun * f(l), or 0 in shadow.
inline color sample_sun_lobe(const scene_lighting& L, const hittable& world, const point3& p,
                             const lobe_eval& f_lobe, const vec3& geo_n) {
    const sunset_sky& sky = *L.sky;
    vec3 l = sky.sample_sun();
    if (dot(geo_n, l) <= 0) return color(0, 0, 0);
    double fl = f_lobe(l);
    if (fl <= 0) return color(0, 0, 0);
    hit_record tmp;
    if (world.hit(ray(p, l), interval(0.001, infinity), tmp)) return color(0, 0, 0);
    return sky.sun_irradiance() * (fl * L.sun_lobe_scale);
}


// Direct light from the neon tubes at p for the lobe f, one tube chosen with RIS.
// The candidates are drawn without looking at the lobe, so for a narrow reflection lobe a
// candidate inside it is rare and gets a huge weight; max_lum (> 0) limits such outliers.
inline color sample_tubes(const scene_lighting& L, const hittable& world, const point3& p,
                          const lobe_eval& f_lobe, const vec3& geo_n, double max_lum = 0) {
    const tube_light_list& tl = L.tubes;
    const int M = L.ris_candidates;

    double w_sum = 0;
    color  chosen_f(0, 0, 0);
    double chosen_phat = 0;
    point3 chosen_s;
    double chosen_r = 0;

    for (int m = 0; m < M; m++) {
        double prob;
        int k = tl.pick_at(p, random_double(), prob);
        const tube_light& t = tl.lights[size_t(k)];
        vec3 axis = t.b - t.a;
        double len = axis.length();
        point3 s = t.a + random_double() * axis;
        vec3 d = s - p;
        double dist2 = d.length_squared();
        double dist = std::sqrt(dist2);
        vec3 l = d / dist;
        if (dot(geo_n, l) <= 0) continue;
        double fl = f_lobe(l);
        if (fl <= 0) continue;
        double sin_phi = len > 0 ? cross(axis / len, l).length() : 1.0;
        double proj_area = 2 * t.radius * len * sin_phi + t.cap_area;
        double denom = std::fmax(dist2, 4 * t.radius * t.radius);
        color f = t.radiance * fl * (proj_area / denom);
        double phat = pt_luminance(f);
        if (phat <= 0) continue;
        double w = phat / prob;
        w_sum += w;
        if (random_double() * w_sum < w) {
            chosen_f = f; chosen_phat = phat; chosen_s = s; chosen_r = t.radius;
        }
    }
    if (w_sum <= 0 || chosen_phat <= 0) return color(0, 0, 0);

    // One shadow ray to the chosen point, stopping just before the tube surface.
    vec3 d = chosen_s - p;
    double dist = d.length();
    double t_max = (dist - 1.05 * chosen_r) / dist;
    if (t_max > 0.0) {
        hit_record tmp;
        if (world.hit(ray(p, d), interval(0.001 / dist, t_max), tmp) &&
            !tmp.mat->is_sampled_light())
            return color(0, 0, 0);
    }
    color result = chosen_f * (w_sum / (M * chosen_phat));
    if (max_lum > 0) {
        double lum = pt_luminance(result);
        if (lum > max_lum) result = result * (max_lum / lum);
    }
    return result;
}


// Sunlight scattered towards the viewer by the haze on the segment o + s * dir, s in [0, len]
// (one random point, uniform on the segment).
inline color sun_inscatter(const scene_lighting& L, const hittable& world, const point3& o,
                           const vec3& dir, double len) {
    const sunset_sky& sky = *L.sky;
    if (len <= 0) return color(0, 0, 0);
    double s = random_double() * len;
    point3 p = o + s * dir;
    vec3 l = sky.sample_sun();
    hit_record tmp;
    if (world.hit(ray(p, l), interval(0.001, infinity), tmp)) return color(0, 0, 0);
    double sigma = L.shaft_strength * sky.haze_density;
    double T = std::exp(-sky.haze_density * s);
    double g = L.shaft_g, c = dot(dir, sky.sun_dir);
    double phase = (1 - g * g) / (4 * pi * std::pow(1 + g * g - 2 * g * c, 1.5));
    return sky.sun_irradiance() * (len * T * sigma * phase);
}


// Radiance arriving along ray r0.
inline color trace_path(const ray& r0, int max_depth, const hittable& world,
                        const scene_lighting& L) {
    color radiance(0, 0, 0), beta(1, 1, 1);
    bool  count_sun   = true;       // false right after a diffuse bounce (the sun was sampled)
    bool  count_tubes = true;       // false after a bounce that sampled the tubes
    double sun_blur = 0;            // filter glossy (see above)
    bool  had_diffuse = false;      // the path has passed a diffuse surface
    ray   r = r0;
    const bool has_sky = bool(L.sky);
    const bool has_tubes = !L.tubes.empty();

    for (int bounce = 0; bounce < max_depth; bounce++) {
        auto add = [&](const color& c) {
            if (had_diffuse) {
                double lum = pt_luminance(c);
                if (lum > L.clamp_indirect) { radiance += c * (L.clamp_indirect / lum); return; }
            }
            radiance += c;
        };

        const bool shafts = has_sky && L.shaft_strength > 0 && !had_diffuse;
        hit_record rec;
        if (!world.hit(r, interval(0.001, infinity), rec)) {
            if (has_sky) {
                vec3 d = unit_vector(r.direction());
                add(beta * L.sky->radiance(d, count_sun, sun_blur));
                if (shafts) add(beta * sun_inscatter(L, world, r.origin(), d, L.shaft_range));
            }
            break;
        }

        const double dlen = r.direction().length();
        const vec3 dir = r.direction() / dlen;

        // Haze over the segment from the ray origin to the hit point.
        if (has_sky && L.sky->haze_density > 0) {
            double T = std::exp(-L.sky->haze_density * rec.t * dlen);
            add(beta * (1 - T) * L.sky->haze_color(dir));
            if (shafts)
                add(beta * sun_inscatter(L, world, r.origin(), dir, std::fmin(rec.t * dlen, L.shaft_range)));
            beta = beta * T;
        }

        const material* m = rec.mat;
        color e = m->emitted_ray(r, rec);
        if ((e.x() > 0 || e.y() > 0 || e.z() > 0) && (count_tubes || !m->is_sampled_light()))
            add(beta * e);

        scatter_info si;
        if (!m->sample(r, rec, si)) break;

        // Width of the reflection lobe for light sampling. Filter glossy: once the path has
        // passed a diffuse surface, every reflection is treated as at least `filter_glossy`
        // wide. The light it reflects keeps its total amount, but is spread smoothly instead of
        // arriving as rare, extremely bright samples (the sun reflected by the wet street onto
        // the side of the car, for example).
        const bool has_lobe = si.lobe_axis.length_squared() > 0.5;
        double sp = si.spread;
        if (had_diffuse && has_lobe) sp = std::fmax(sp, L.filter_glossy);
        const bool rough_lobe = has_lobe && sp >= L.glossy_nee_min && sp < 1;
        if (si.layered) {
            // Clear coat over a diffuse base: light sampling for both layers with their full
            // weights, the new direction continues through one of them (chosen by the material).
            const vec3 geo_n = rec.normal;
            color direct(0, 0, 0);
            if (pt_luminance(si.nee_diffuse) > 1e-3) {
                color d(0, 0, 0);
                if (has_sky) d += sample_sun(L, world, rec.p, si.normal, geo_n);
                if (has_tubes) {
                    lobe_eval f = {true, si.normal, vec3(), 0, false, false, vec3(), false};
                    d += sample_tubes(L, world, rec.p, f, geo_n);
                }
                direct += si.nee_diffuse * d;
            }
            if (rough_lobe) {
                lobe_eval f = {false, rec.normal, si.lobe_axis, sp, si.lobe_ball, si.lobe_facet, -dir, si.lobe_ggx};
                color d(0, 0, 0);
                if (has_sky)   d += sample_sun_lobe(L, world, rec.p, f, geo_n);
                if (has_tubes) d += sample_tubes(L, world, rec.p, f, geo_n, L.clamp_lobe_tubes);
                direct += si.nee_coat * d;
            }
            add(beta * direct);
            if (si.diffuse || rough_lobe) {
                // The layer the path continues through had its lights sampled.
                count_sun = false;
                count_tubes = false;
                had_diffuse = true;
            } else {
                count_sun = !had_diffuse;
                count_tubes = true;
                sun_blur = std::fmax(sun_blur, L.sun_blur_scale * si.spread);
            }
        } else if (si.diffuse) {
            // The side of the surface the light is gathered on (for shadow ray tests): the side
            // the ray came from, or the other side for light passing through a thin leaf.
            const vec3 geo_n = dot(si.normal, rec.normal) >= 0 ? rec.normal : -rec.normal;
            const point3 p = rec.p;
            color direct(0, 0, 0);
            if (has_sky) direct += sample_sun(L, world, p, si.normal, geo_n);
            if (has_tubes) {
                lobe_eval f = {true, si.normal, vec3(), 0, false, false, vec3(), false};
                direct += sample_tubes(L, world, p, f, geo_n);
            }
            add(beta * si.attenuation * direct);
            count_sun = false;
            count_tubes = false;
            had_diffuse = true;
        } else if (rough_lobe) {
            // Blurry reflection: the sun and the tubes are sampled directly through the
            // reflection lobe, so the reflected ray must not add them again.
            lobe_eval f = {false, rec.normal, si.lobe_axis, sp, si.lobe_ball, si.lobe_facet, -dir, si.lobe_ggx};
            color direct(0, 0, 0);
            if (has_sky)   direct += sample_sun_lobe(L, world, rec.p, f, rec.normal);
            if (has_tubes) direct += sample_tubes(L, world, rec.p, f, rec.normal, L.clamp_lobe_tubes);
            add(beta * si.attenuation * direct);
            count_sun = false;
            count_tubes = false;
            had_diffuse = true;
        } else {
            count_sun = !had_diffuse;
            count_tubes = true;
            sun_blur = std::fmax(sun_blur, L.sun_blur_scale * si.spread);
        }

        beta = beta * si.attenuation;

        if (bounce >= L.rr_start) {
            double q = std::fmax(beta.x(), std::fmax(beta.y(), beta.z()));
            if (q < 1) {
                if (q < 0.05) q = 0.05;
                if (random_double() >= q) break;
                beta = beta / q;
            }
        }
        r = si.scattered;
        (void)dir;
    }
    return radiance;
}


#endif
