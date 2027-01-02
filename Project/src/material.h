#ifndef MATERIAL_H
#define MATERIAL_H

#include "hittable.h"
#include "texture.h"


// Base class for all surface materials in the ray tracer.
// It defines the common interface for emitting light and scattering incoming rays.
// Specific materials override these methods to implement their own interaction with light.
// What the path tracer with light sampling (path_tracer.h) needs to know about one bounce.
// `diffuse` = the new direction was chosen from a diffuse (Lambert) lobe with weight
// `attenuation` = albedo; only then lights are also sampled directly at this point, using the
// (possibly bump-mapped) `normal`.
// Blurry reflections are "fuzzy mirrors". Either the new direction is the mirror direction
// `lobe_axis` plus `spread` times a random vector, inside the unit ball (lobe_ball = true) or on
// the unit sphere (metal of the book), or (lobe_facet = true, glossy) the surface normal
// `lobe_axis` is tilted that way (a random micro-facet) and the ray is mirrored about it, which
// stretches reflections into vertical streaks at grazing angles, like on a wet street. spread
// = 0 for sharp mirrors and for diffuse lobes. lobe_ggx = true (with lobe_facet): the tilted
// normals follow the GGX distribution with alpha = spread instead of the ball: a bright core
// with long, soft tails, so a highlight fades out instead of ending at a hard edge.
struct scatter_info {
    color  attenuation;
    ray    scattered;
    bool   diffuse = false;
    vec3   normal;
    double spread = 0;
    vec3   lobe_axis;
    bool   lobe_ball = false;
    bool   lobe_facet = false;
    bool   lobe_ggx = false;
    // Two-layer materials (glossy: clear coat over a diffuse base) choose ONE layer for the new
    // direction, but light sampling should see both: then layered = true and these are the
    // weights of the two layers at this point (the coat as a fuzzy mirror, see above).
    bool   layered = false;
    color  nee_diffuse;
    color  nee_coat;
};

// Random point inside the unit ball (rejection sampling).
inline vec3 random_in_unit_ball() {
    while (true) {
        vec3 p(random_double(-1, 1), random_double(-1, 1), random_double(-1, 1));
        if (p.length_squared() < 1) return p;
    }
}


class material {
  public:
    virtual ~material() = default;

    virtual color emitted(double /*u*/, double /*v*/, const point3& /*p*/) const {
        return color(0,0,0);
    }

    // Light emitted towards the viewer of ray r_in (used by path_tracer.h). Materials whose
    // look depends on the view direction (the fake rooms behind the windows of the neon coast)
    // override it; the default is emitted().
    virtual color emitted_ray(const ray& /*r_in*/, const hit_record& rec) const {
        return emitted(rec.u, rec.v, rec.p);
    }

    virtual bool scatter(
        const ray& /*r_in*/, const hit_record& /*rec*/, color& /*attenuation*/, ray& /*scattered*/
    ) const {
        return false;
    }

    // Used only by the path tracer with light sampling (path_tracer.h, the neon coast scene).
    // The default is the classic scatter() with no diffuse lobe, so every material of the book
    // works unchanged; lambertian and glossy say which bounces are diffuse.
    virtual bool sample(const ray& r_in, const hit_record& rec, scatter_info& si) const {
        si.diffuse = false;
        si.normal  = rec.normal;
        return scatter(r_in, rec, si.attenuation, si.scattered);
    }

    // True for emitters whose light the path tracer samples directly (neon tubes, see
    // path_tracer.h): their emission is then not added again when a diffuse bounce hits them.
    virtual bool is_sampled_light() const { return false; }

    // Base color of the surface at the hit. Not used for shading: the denoiser of the
    // walkthrough (walk/walk_render.h) uses it as a guide, so it does not blur texture edges
    // (lane markings, window frames). Materials without a clear base color return white.
    virtual color albedo_hint(const hit_record& /*rec*/) const { return color(1, 1, 1); }
};


// Represents a matte, diffuse material such as chalk, paper, or unfinished wood.
// It scatters incoming rays in random directions around the surface normal and does not create sharp reflections.
// Its texture or albedo determines how much light is absorbed or reflected at each point.
class lambertian : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    lambertian(const color& albedo) : tex(make_shared<solid_color>(albedo)) {}
    lambertian(shared_ptr<texture> tex) : tex(tex) {}

    bool scatter(const ray& /*r_in*/, const hit_record& rec, color& attenuation, ray& scattered)
    const override {
        auto scatter_direction = rec.normal + random_unit_vector();

        // Catch degenerate scatter direction
        if (scatter_direction.near_zero())
            scatter_direction = rec.normal;

        scattered = ray(rec.p, scatter_direction);
        attenuation = tex->value(rec.u, rec.v, rec.p);
        return true;
    }

    bool sample(const ray& r_in, const hit_record& rec, scatter_info& si) const override {
        si.diffuse = true;
        si.normal  = rec.normal;
        return scatter(r_in, rec, si.attenuation, si.scattered);
    }

    color albedo_hint(const hit_record& rec) const override { return tex->value(rec.u, rec.v, rec.p); }

  private:
    shared_ptr<texture> tex;
};


// Represents a reflective metallic material such as a mirror or polished metal.
// It reflects rays around the surface normal, while fuzz controls how blurry or rough the reflection is.
// A fuzz value of zero produces a sharp reflection, while larger values produce a more scattered reflection.
class metal : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    metal(const color& albedo, double fuzz) : albedo(albedo), fuzz(fuzz < 1 ? fuzz : 1) {}

    bool scatter(const ray& r_in, const hit_record& rec, color& attenuation, ray& scattered)
    const override {
        vec3 reflected = reflect(r_in.direction(), rec.normal);
        reflected = unit_vector(reflected) + (fuzz * random_unit_vector());
        scattered = ray(rec.p, reflected);
        attenuation = albedo;
        return (dot(scattered.direction(), rec.normal) > 0);
    }

    bool sample(const ray& r_in, const hit_record& rec, scatter_info& si) const override {
        bool ok = scatter(r_in, rec, si.attenuation, si.scattered);
        si.diffuse   = false;
        si.normal    = rec.normal;
        si.spread    = fuzz;
        si.lobe_axis = unit_vector(reflect(r_in.direction(), rec.normal));
        return ok;
    }

    color albedo_hint(const hit_record&) const override { return albedo; }

  private:
    color albedo;
    double fuzz;
};


// Represents a transparent material such as glass, water, or ice.
// It can either reflect a ray or refract it as the ray passes between materials with different refractive indices.
// The choice between reflection and refraction is based on the viewing angle and Fresnel reflectance.
class dielectric : public material {
  public:
    dielectric(double refraction_index) : refraction_index(refraction_index) {}

    bool scatter(const ray& r_in, const hit_record& rec, color& attenuation, ray& scattered)
    const override {
        attenuation = color(1.0, 1.0, 1.0);
        double ri = rec.front_face ? (1.0/refraction_index) : refraction_index;

        vec3 unit_direction = unit_vector(r_in.direction());
        double cos_theta = std::fmin(dot(-unit_direction, rec.normal), 1.0);
        double sin_theta = std::sqrt(1.0 - cos_theta*cos_theta);

        bool cannot_refract = ri * sin_theta > 1.0;
        vec3 direction;

        if (cannot_refract || reflectance(cos_theta, ri) > random_double())
            direction = reflect(unit_direction, rec.normal);
        else
            direction = refract(unit_direction, rec.normal, ri);

        scattered = ray(rec.p, direction);
        return true;
    }

  private:
    // Refractive index in vacuum or air, or the ratio of the material's refractive index over
    // the refractive index of the enclosing media
    double refraction_index;

    static double reflectance(double cosine, double refraction_index) {
        // Use Schlick's approximation for reflectance.
        auto r0 = (1 - refraction_index) / (1 + refraction_index);
        r0 = r0*r0;
        return r0 + (1-r0)*std::pow((1 - cosine),5);
    }
};


// Represents a material that emits light instead of merely reflecting it.
// The texture defines the emitted color and intensity, making the object act as a light source in the scene.
// It does not scatter incoming rays because its main purpose is to illuminate other objects.
class diffuse_light : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    diffuse_light(shared_ptr<texture> tex) : tex(tex) {}
    diffuse_light(const color& emit) : tex(make_shared<solid_color>(emit)) {}

    color emitted(double u, double v, const point3& p) const override {
        return tex->value(u, v, p);
    }

  private:
    shared_ptr<texture> tex;
};


// Represents a material inside a participating medium such as smoke, fog, or colored mist.
// It scatters rays equally in all directions, regardless of the incoming direction or surface normal.
// The texture controls the color and attenuation of light while it travels through the medium.
class isotropic : public material {
  public:
    isotropic(const color& albedo) : tex(make_shared<solid_color>(albedo)) {}
    isotropic(shared_ptr<texture> tex) : tex(tex) {}

    bool scatter(const ray& /*r_in*/, const hit_record& rec, color& attenuation, ray& scattered)
    const override {
        scattered = ray(rec.p, random_unit_vector());
        attenuation = tex->value(rec.u, rec.v, rec.p);
        return true;
    }

  private:
    shared_ptr<texture> tex;
};


// Emitter whose light is sampled directly by the path tracer (neon tubes and lamps registered
// in a tube_light_list, see lights.h).
class neon_light : public diffuse_light {
  public:
    neon_light(const color& emit) : diffuse_light(emit) {}
    bool is_sampled_light() const override { return true; }
};


// Perturbs the shading normal at a point (bump mapping), e.g. the waves of the sea.
class normal_perturbation {
  public:
    virtual ~normal_perturbation() = default;
    virtual vec3 perturb(const point3& p, const vec3& n) const = 0;
};


// GLOSSY: a diffuse base under a clear, shiny coat (car paint, wet asphalt, varnished wood,
// polished stone, the sea). At every hit a coin flip with the Fresnel reflectance F of the coat
// (Schlick's approximation, it grows towards grazing angles) chooses the lobe:
//   - with probability F a mirror reflection, blurred by `roughness` (like metal's fuzz),
//     colored by `coat_color`;
//   - otherwise a diffuse bounce with the albedo of the base (Lambert).
// Choosing the lobe with its own probability keeps the estimate unbiased with weight 1
// (coat) or albedo (base). `coat` scales F (0 = matte, 1 = full clear coat).
// The roughness can vary over the surface: roughness_tex (its red channel) times `roughness`.
// ggx = true: the micro-facet normals of the coat follow the GGX distribution (alpha =
// roughness) instead of "normal + roughness * random vector in the ball", see scatter_info.
class glossy : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    glossy(shared_ptr<texture> albedo, double roughness, double coat = 1.0, double ior = 1.5)
      : coat_color(1,1,1), albedo(albedo), roughness(roughness), coat(coat), ior(ior) {}

    glossy(const color& albedo_color, double roughness, double coat = 1.0, double ior = 1.5)
      : glossy(make_shared<solid_color>(albedo_color), roughness, coat, ior) {}

    shared_ptr<texture>             roughness_tex;   // optional, multiplies roughness
    shared_ptr<texture>             coat_tex;        // optional, multiplies coat
    shared_ptr<normal_perturbation> bump;            // optional
    color                           coat_color;
    bool                            ggx = false;

    bool scatter(const ray& r_in, const hit_record& rec, color& attenuation, ray& scattered)
    const override {
        scatter_info si;
        bool ok = sample(r_in, rec, si);
        attenuation = si.attenuation;
        scattered = si.scattered;
        return ok;
    }

    bool sample(const ray& r_in, const hit_record& rec, scatter_info& si) const override {
        const vec3 unit_dir = unit_vector(r_in.direction());
        vec3 n = rec.normal;
        if (bump) {
            vec3 bn = bump->perturb(rec.p, n);
            if (dot(bn, -unit_dir) > 0.02) n = bn;           // keep it facing the viewer
        }

        double cos_theta = std::fmin(dot(-unit_dir, n), 1.0);
        if (cos_theta < 0) cos_theta = 0;
        double k = coat;
        if (coat_tex) k *= coat_tex->value(rec.u, rec.v, rec.p).x();
        const double F = k * schlick(cos_theta, ior);

        si.normal = n;
        double rough = roughness;
        if (roughness_tex) rough *= roughness_tex->value(rec.u, rec.v, rec.p).x();
        const color base = albedo->value(rec.u, rec.v, rec.p);
        const vec3 mirror = reflect(unit_dir, n);
        si.layered     = true;
        si.nee_diffuse = (1 - F) * base;
        si.nee_coat    = F * coat_color;
        si.spread      = rough;
        si.lobe_axis   = n;
        si.lobe_ball   = true;
        si.lobe_facet  = true;
        si.lobe_ggx    = ggx;
        if (random_double() < F) {
            vec3 h = ggx ? ggx_normal(n, rough)                       // micro-facet normal
                         : unit_vector(n + rough * random_in_unit_ball());
            if (dot(h, unit_dir) >= 0) h = n;
            vec3 dir = reflect(unit_dir, h);
            if (dot(dir, rec.normal) <= 0) dir = mirror;
            if (dot(dir, rec.normal) <= 0) dir = reflect(unit_dir, rec.normal);
            si.scattered   = ray(rec.p, dir);
            si.attenuation = coat_color;
            si.diffuse     = false;
        } else {
            vec3 dir = n + random_unit_vector();
            if (dir.near_zero() || dot(dir, rec.normal) <= 0) dir = rec.normal;
            si.scattered   = ray(rec.p, dir);
            si.attenuation = base;
            si.diffuse     = true;
        }
        return true;
    }

    color albedo_hint(const hit_record& rec) const override {
        return albedo->value(rec.u, rec.v, rec.p);
    }

  private:
    shared_ptr<texture> albedo;
    double roughness, coat, ior;

    // Random micro-facet normal around n from the GGX distribution, sampled proportionally to
    // D(h) cos(theta_h): tan^2(theta_h) = alpha^2 u / (1 - u).
    static vec3 ggx_normal(const vec3& n, double alpha) {
        double u = random_double(), phi = 2 * pi * random_double();
        double t2 = alpha * alpha * u / (1 - u + 1e-12);
        double cos_t = 1 / std::sqrt(1 + t2);
        double sin_t = std::sqrt(std::fmax(0.0, 1 - cos_t * cos_t));
        vec3 helper = std::fabs(n.x()) > 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0);
        vec3 e1 = unit_vector(cross(helper, n)), e2 = cross(n, e1);
        return unit_vector(sin_t * std::cos(phi) * e1 + sin_t * std::sin(phi) * e2 + cos_t * n);
    }

    static double schlick(double cosine, double ior) {
        double r0 = (1 - ior) / (1 + ior);
        r0 = r0 * r0;
        double m = 1 - cosine;
        return r0 + (1 - r0) * m * m * m * m * m;
    }
};


#endif
