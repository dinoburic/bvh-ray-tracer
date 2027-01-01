#ifndef NC_MATERIALS_H
#define NC_MATERIALS_H
//==============================================================================================
// NEON COAST: procedural textures and special materials of the scene.
//
// Textures (color as a function of the position, no image files):
//   asphalt with lane markings, crosswalks and rain puddles; concrete sidewalk tiles; sand that
//   gets darker and shinier towards the water; stucco of the hotels; palm trunk rings; awning
//   stripes; window grids of the far skyline.
//
// Materials:
//   leaf             thin leaf that lets part of the light through (palms glow against the sun)
//   glossy_emissive  shiny glass with light behind it (shop windows, lit hotel windows)
//   thin_glass       a pane of glass: reflects with Fresnel, otherwise lets the ray pass straight
//   curtain_wall     mirror glass facade of a skyscraper: mirror panels, each tilted a tiny bit,
//                    dark metal frames between them, a few lit offices
//   sea_waves        bump map of the sea: a sum of waves in several directions + fine noise
//   asphalt_bump     bump map of the street: gentle unevenness and the grain of the stones
//==============================================================================================

#include "rtweekend.h"
#include "material.h"
#include "proc_noise.h"
#include "texture.h"

#include <vector>


namespace nc {

inline double fract(double x) { return x - std::floor(x); }
inline color mix(const color& a, const color& b, double t) { return (1 - t) * a + t * b; }

// Positions (z) and half-width of the cross streets; the asphalt texture draws crosswalks there.
struct street_layout {
    std::vector<double> cross_z;
    double cross_half = 8.0;
    double road_half  = 7.0;     // main road: |x| < road_half
    double shore_x    = 48.0;    // where sand meets the water
};


// --- rain puddles on the asphalt (shared by color, coat and roughness) ---------------------
inline double puddle(const point3& p) {
    double n = pnoise::fbm2(p.x() * 0.22 + 3.1, p.z() * 0.16 - 7.7, 5);
    // More water near the curbs (the road is slightly arched).
    double edge = pnoise::smoothstep(3.0, 6.8, std::fabs(p.x()));
    return pnoise::smoothstep(0.53 - 0.10 * edge, 0.60 - 0.10 * edge, n);
}

class asphalt_color : public texture {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    asphalt_color(const street_layout& s) : s(s) {}
    color value(double, double, const point3& p) const override {
        double x = p.x(), z = p.z();
        double g = 0.052 + 0.030 * pnoise::fbm2(x * 0.6, z * 0.6, 4)
                         + 0.018 * pnoise::noise2(x * 9.0, z * 9.0);
        color c(g, g, g * 1.04);
        double wear = 0.70 + 0.30 * pnoise::fbm2(x * 3.0 + 40, z * 3.0, 3);

        bool on_main = std::fabs(x) < s.road_half;
        bool in_cross = false;
        double cz = 0;
        for (size_t i = 0; i < s.cross_z.size(); i++)
            if (std::fabs(z - s.cross_z[i]) < s.cross_half) { in_cross = true; cz = s.cross_z[i]; }

        if (on_main && !in_cross) {
            // Double yellow center line.
            if (std::fabs(std::fabs(x) - 0.17) < 0.06) c = mix(c, color(0.72, 0.50, 0.06), wear);
            // White lane dashes.
            if (std::fabs(std::fabs(x) - 3.5) < 0.07 && fract(z / 12.0) < 0.3)
                c = mix(c, color(0.62, 0.62, 0.60), wear);
            // Solid edge lines.
            if (std::fabs(std::fabs(x) - 6.55) < 0.08) c = mix(c, color(0.60, 0.60, 0.58), wear);
        }
        if (on_main && in_cross) {
            // Zebra crosswalks on both sides of the intersection.
            double dz = std::fabs(z - cz);
            if (dz > s.cross_half - 4.0 && dz < s.cross_half - 0.8 && fract(x / 1.2) < 0.55)
                c = mix(c, color(0.66, 0.66, 0.64), wear);
        }
        // Wet asphalt is darker.
        return c * (1 - 0.45 * puddle(p));
    }
  private:
    street_layout s;
};

// Coat (wetness) of the asphalt: damp everywhere after the rain, mirror-like in the puddles.
class asphalt_coat : public texture {
  public:
    double damp = 0.22;
    color value(double, double, const point3& p) const override {
        double w = damp + (1 - damp) * puddle(p);
        return color(w, w, w);
    }
};

class asphalt_roughness : public texture {
  public:
    color value(double, double, const point3& p) const override {
        double r = 1.0 - 0.93 * puddle(p);
        return color(r, r, r);
    }
};

// Uneven surface of the asphalt (bump map): gentle unevenness over a meter or two and the fine
// grain of the stones, given as slopes. The water in the puddles is flat.
class asphalt_bump : public normal_perturbation {
  public:
    double coarse = 0.01, fine = 0.03;
    vec3 perturb(const point3& p, const vec3& n) const override {
        if (n.y() < 0.9) return n;
        double dry = 1 - puddle(p);
        if (dry <= 0) return n;
        double sx = 0, sz = 0;
        auto slope = [&](double f, double amp, double ox, double oz, int octaves) {
            const double e = 0.25;                      // step in noise units
            double x = p.x() * f + ox, z = p.z() * f + oz;
            double h0 = pnoise::fbm2(x, z, octaves);
            sx += amp * (pnoise::fbm2(x + e, z, octaves) - h0) / e;
            sz += amp * (pnoise::fbm2(x, z + e, octaves) - h0) / e;
        };
        slope(0.6, coarse * dry, 11.0, 5.0, 3);
        slope(28.0, fine * dry, -3.0, 8.0, 2);
        return unit_vector(vec3(-sx, 1.0, -sz));
    }
};


// --- concrete sidewalk tiles ---------------------------------------------------------------
class sidewalk_color : public texture {
  public:
    color value(double, double, const point3& p) const override {
        double x = p.x(), z = p.z();
        double n = pnoise::fbm2(x * 1.3, z * 1.3, 4);
        color c = color(0.50, 0.47, 0.43) * (0.82 + 0.25 * n);
        double fx = fract(x / 1.5), fz = fract(z / 1.5);
        if (fx < 0.015 || fx > 0.985 || fz < 0.015 || fz > 0.985) c = c * 0.55;
        // Each tile slightly different.
        double t = pnoise::hash2(int(std::floor(x / 1.5)), int(std::floor(z / 1.5)));
        return c * (0.92 + 0.12 * t);
    }
};

// Polished stone in front of hotel entrances (alternating light and dark slabs).
class terrazzo_color : public texture {
  public:
    color value(double, double, const point3& p) const override {
        int ix = int(std::floor(p.x() / 0.8)), iz = int(std::floor(p.z() / 0.8));
        bool dark = ((ix + iz) & 1) != 0;
        double n = pnoise::noise2(p.x() * 25, p.z() * 25);
        color c = dark ? color(0.08, 0.07, 0.08) : color(0.78, 0.74, 0.70);
        return c * (0.9 + 0.15 * n);
    }
};


// --- sand ----------------------------------------------------------------------------------
class sand_color : public texture {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    sand_color(double shore_x) : shore(shore_x) {}
    color value(double, double, const point3& p) const override {
        double x = p.x(), z = p.z();
        double n = pnoise::fbm2(x * 0.9, z * 0.9, 5);
        double ripple = 0.5 + 0.5 * std::sin(x * 3.0 + 2.0 * pnoise::noise2(x * 0.5, z * 0.5) + z * 0.4);
        color c = color(0.80, 0.66, 0.48) * (0.82 + 0.22 * n + 0.05 * ripple);
        double wet = pnoise::smoothstep(shore - 9.0, shore - 1.0, x);
        return c * (1 - 0.5 * wet);
    }
  private:
    double shore;
};

class sand_coat : public texture {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    sand_coat(double shore_x) : shore(shore_x) {}
    color value(double, double, const point3& p) const override {
        double wet = pnoise::smoothstep(shore - 9.0, shore - 1.0, p.x());
        double w = 0.03 + 0.95 * wet;
        return color(w, w, w);
    }
  private:
    double shore;
};


// --- sea -----------------------------------------------------------------------------------
class sea_color : public texture {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    sea_color(double shore_x) : shore(shore_x) {}
    color value(double, double, const point3& p) const override {
        double d = p.x() - shore + 2.0 * (pnoise::fbm2(p.z() * 0.05, 1.3, 3) - 0.5);
        double shallow = std::exp(-std::fmax(0.0, d) / 18.0);
        color c = mix(color(0.004, 0.022, 0.035), color(0.05, 0.22, 0.20), shallow);
        // Foam where the waves break on the beach.
        double band = 1 - pnoise::smoothstep(0.0, 2.5 + 2.0 * pnoise::noise2(p.z() * 0.3, 7.0), d);
        double froth = pnoise::smoothstep(0.42, 0.62, pnoise::fbm2(p.x() * 1.5, p.z() * 1.5, 4));
        double foam = band * froth;
        // A second, thinner line of foam a bit further out.
        double band2 = std::exp(-std::pow((d - 9.0 - 3.0 * pnoise::noise2(p.z() * 0.12, 3.0)) / 1.2, 2));
        foam = std::fmax(foam, 0.6 * band2 * froth);
        return mix(c, color(0.75, 0.75, 0.72), foam);
    }
  private:
    double shore;
};

class sea_waves : public normal_perturbation {
  public:
    vec3 perturb(const point3& p, const vec3& n) const override {
        if (n.y() <= 0) return n;
        static const double dirs[7][2] = {
            {0.96, 0.28}, {0.80, -0.60}, {0.30, 0.95}, {-0.55, 0.83},
            {0.99, -0.10}, {0.62, 0.78}, {-0.20, -0.98}};
        static const double wl[7]  = {9.0, 5.3, 3.1, 2.2, 1.3, 0.8, 0.55};   // wavelengths (m)
        static const double amp[7] = {0.050, 0.030, 0.018, 0.011, 0.006, 0.0035, 0.002};
        double sx = 0, sz = 0;
        for (int i = 0; i < 7; i++) {
            double k = 2 * pi / wl[i];
            double ph = k * (dirs[i][0] * p.x() + dirs[i][1] * p.z()) + 1.7 * i;
            double s = amp[i] * k * std::cos(ph);
            sx += s * dirs[i][0];
            sz += s * dirs[i][1];
        }
        // Fine ripples from noise (finite differences).
        double e = 0.05, f = 1.7;
        double h0 = pnoise::fbm2(p.x() * f, p.z() * f, 3);
        double hx = pnoise::fbm2((p.x() + e) * f, p.z() * f, 3);
        double hz = pnoise::fbm2(p.x() * f, (p.z() + e) * f, 3);
        sx += 0.06 * (hx - h0) / e;
        sz += 0.06 * (hz - h0) / e;
        return unit_vector(vec3(-sx, 1.0, -sz));
    }
};


// --- buildings -----------------------------------------------------------------------------
class stucco : public texture {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    stucco(const color& c) : base(c) {}
    color value(double, double, const point3& p) const override {
        double n = pnoise::fbm3(p.x() * 0.9, p.y() * 0.9, p.z() * 0.9, 4);
        double streak = pnoise::noise2(p.x() * 0.3 + p.z() * 0.3, p.y() * 0.08);
        return base * (0.86 + 0.16 * n - 0.05 * streak);
    }
  private:
    color base;
};

class stripes : public texture {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    stripes(const color& a, const color& b, double count) : a(a), b(b), count(count) {}
    color value(double u, double, const point3&) const override {
        return (int(std::floor(u * count)) & 1) ? a : b;
    }
  private:
    color a, b;
    double count;
};

class trunk_texture : public texture {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    trunk_texture(double rings, const color& base) : rings(rings), base(base) {}
    color value(double u, double v, const point3&) const override {
        double f = fract(v * rings + 0.3 * pnoise::noise2(u * 6, v * 20));
        double ring = 0.70 + 0.30 * pnoise::smoothstep(0.0, 0.25, f) * pnoise::smoothstep(1.0, 0.6, f);
        double n = pnoise::fbm2(u * 12, v * 60, 3);
        return base * ring * (0.85 + 0.25 * n);
    }
  private:
    double rings;
    color base;
};


// --- materials -----------------------------------------------------------------------------

// Thin leaf: diffuse reflection on the lit side, part of the light passes to the other side.
class leaf : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    leaf(const color& front, const color& through, double transmit)
      : front(front), through(through), transmit(transmit) {}

    bool scatter(const ray& r_in, const hit_record& rec, color& att, ray& sc) const override {
        scatter_info si;
        bool ok = sample(r_in, rec, si);
        att = si.attenuation; sc = si.scattered;
        return ok;
    }

    bool sample(const ray&, const hit_record& rec, scatter_info& si) const override {
        si.diffuse = true;
        if (random_double() < transmit) {
            si.normal = -rec.normal;
            si.attenuation = through;
        } else {
            si.normal = rec.normal;
            si.attenuation = front;
        }
        vec3 dir = si.normal + random_unit_vector();
        if (dir.near_zero()) dir = si.normal;
        si.scattered = ray(rec.p, dir);
        return true;
    }

    color albedo_hint(const hit_record&) const override { return front; }

  private:
    color front, through;
    double transmit;
};


// Shiny glass with a lit room behind it (shop windows, lit hotel windows).
class glossy_emissive : public glossy {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    glossy_emissive(const color& albedo, double roughness, const color& emit)
      : glossy(albedo, roughness, 1.0, 1.5), emit(emit) {}
    color emitted(double, double, const point3&) const override { return emit; }
  private:
    color emit;
};


// A pane of glass (balcony railing, bus stop): reflects with Fresnel, otherwise the ray goes on
// in the same direction, slightly tinted.
class thin_glass : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    thin_glass(const color& tint, double ior = 1.5) : tint(tint), ior(ior) {}
    bool scatter(const ray& r_in, const hit_record& rec, color& att, ray& sc) const override {
        vec3 d = unit_vector(r_in.direction());
        double c = std::fmin(1.0, std::fabs(dot(d, rec.normal)));
        double r0 = (1 - ior) / (1 + ior); r0 *= r0;
        double F = r0 + (1 - r0) * std::pow(1 - c, 5);
        F = std::fmin(1.0, 2 * F / (1 + F));        // two surfaces of the pane
        if (random_double() < F) {
            sc = ray(rec.p, reflect(d, rec.normal));
            att = color(1, 1, 1);
        } else {
            sc = ray(rec.p, d);
            att = tint;
        }
        return true;
    }
  private:
    color tint;
    double ior;
};


// Mirror glass facade of a skyscraper. (u, v) of the surface times (panels_u, panels_v) give
// the panel grid. Panels are mirrors tinted by `tint` (more reflective at grazing angles),
// each tilted by a tiny random angle, like real glass panes (the reflection breaks up a bit at
// the panel edges). The frames are dark metal; a few panels are lit offices.
class curtain_wall : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    curtain_wall(const color& tint, double panels_u, double panels_v, double lit_fraction = 0.025)
      : tint(tint), nu(panels_u), nv(panels_v), lit(lit_fraction) {}

    bool scatter(const ray& r_in, const hit_record& rec, color& att, ray& sc) const override {
        scatter_info si;
        bool ok = sample(r_in, rec, si);
        att = si.attenuation; sc = si.scattered;
        return ok;
    }

    bool sample(const ray& r_in, const hit_record& rec, scatter_info& si) const override {
        double pu = rec.u * nu, pv = rec.v * nv;
        double fu = fract(pu), fv = fract(pv);
        si.normal = rec.normal;
        if (fu < 0.05 || fu > 0.95 || fv < 0.07 || fv > 0.93) {
            // Frame: dark anodized metal (diffuse + a bit of shine through the glossy path).
            vec3 dir = rec.normal + random_unit_vector();
            if (dir.near_zero()) dir = rec.normal;
            si.scattered = ray(rec.p, dir);
            si.attenuation = color(0.035, 0.035, 0.04);
            si.diffuse = true;
            return true;
        }
        int iu = int(std::floor(pu)), iv = int(std::floor(pv));
        double h1 = pnoise::hash2(iu * 7 + 3, iv * 13 + 1) - 0.5;
        double h2 = pnoise::hash2(iu * 11 + 5, iv * 3 + 9) - 0.5;
        vec3 n = rec.normal;
        vec3 helper = std::fabs(n.y()) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0);
        vec3 t1 = unit_vector(cross(helper, n)), t2 = cross(n, t1);
        n = unit_vector(n + 0.012 * h1 * t1 + 0.012 * h2 * t2);
        vec3 d = unit_vector(r_in.direction());
        vec3 refl = reflect(d, n);
        if (dot(refl, rec.normal) <= 0) refl = reflect(d, rec.normal);
        double c = std::fmin(1.0, std::fmax(0.0, dot(-d, n)));
        double F = std::pow(1 - c, 5);
        double shade = 0.85 + 0.3 * pnoise::hash2(iu * 5 + 1, iv * 17 + 2);
        si.attenuation = mix(tint * shade, color(0.95, 0.95, 0.95), F);
        si.scattered = ray(rec.p, refl);
        si.diffuse = false;
        si.lobe_axis = refl;
        si.lobe_ball = true;
        return true;
    }

    color emitted(double u, double v, const point3&) const override {
        double pu = u * nu, pv = v * nv;
        double fu = fract(pu), fv = fract(pv);
        if (fu < 0.05 || fu > 0.95 || fv < 0.07 || fv > 0.93) return color(0, 0, 0);
        double h = pnoise::hash2(int(std::floor(pu)) * 19 + 7, int(std::floor(pv)) * 23 + 4);
        if (h < lit) return color(1.1, 0.8, 0.5) * (0.3 + 0.5 * pnoise::hash2(int(pu) + 99, int(pv)));
        return color(0, 0, 0);
    }

  private:
    color tint;
    double nu, nv, lit;
};


// Far skyline towers: dark facade (diffuse) with a grid of windows, some lit.
class skyline_facade : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    skyline_facade(const color& wall, double cols, double rows, double lit_fraction, int seed)
      : wall(wall), cols(cols), rows(rows), lit(lit_fraction), seed(seed) {}

    bool scatter(const ray&, const hit_record& rec, color& att, ray& sc) const override {
        vec3 dir = rec.normal + random_unit_vector();
        if (dir.near_zero()) dir = rec.normal;
        sc = ray(rec.p, dir);
        att = wall;
        return true;
    }
    bool sample(const ray& r, const hit_record& rec, scatter_info& si) const override {
        si.diffuse = true; si.normal = rec.normal;
        return scatter(r, rec, si.attenuation, si.scattered);
    }
    color emitted(double u, double v, const point3&) const override {
        double pu = u * cols, pv = v * rows;
        double fu = fract(pu), fv = fract(pv);
        if (fu < 0.25 || fu > 0.8 || fv < 0.3 || fv > 0.8) return color(0, 0, 0);
        double h = pnoise::hash2(int(std::floor(pu)) + 31 * seed, int(std::floor(pv)) * 7 + seed);
        if (h < lit) {
            double k = pnoise::hash2(int(pu) * 3 + seed, int(pv) + 5);
            return k < 0.8 ? color(1.4, 1.05, 0.65) : color(0.7, 0.9, 1.3);
        }
        return color(0, 0, 0);
    }
  private:
    color wall;
    double cols, rows, lit;
    int seed;
};

// Window with a room behind it ("interior mapping", a technique from games). The window is a
// flat pane; behind it we imagine a box-shaped room (walls, floor, ceiling, a lamp and some
// furniture) and, for every ray that hits the glass, find analytically which surface of that
// imagined room the ray would hit and what color it has there. No extra geometry is needed,
// but the rooms show depth and parallax: they change with the viewing angle like real rooms.
// The glass reflects with Fresnel (sharp mirror); the rest of the light is the room's.
//
// kind 0 = shop (shelves with goods, a counter), 1 = hotel room (a picture, a bed, sometimes
// curtains). Every window gets its own colors and light from its seed.
class interior_window : public material {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    interior_window(const point3& Q, const vec3& U, const vec3& V, int kind, int seed,
                    double lit_probability)
      : Q(Q), kind(kind) {
        W = U.length(); H = V.length();
        eu = U / W; ev = V / H; en = unit_vector(cross(U, V));
        auto h = [&](int k) { return pnoise::hash2(seed * 7 + 13, k * 31 + 5); };
        lit = h(0) < lit_probability;
        depth = kind == 0 ? 4.5 + 2.0 * h(1) : 3.8 + 1.5 * h(1);
        rx0 = kind == 0 ? -0.15 * W : -(0.3 + 0.6 * h(2)) * W;
        rx1 = kind == 0 ? 1.15 * W : W + (0.3 + 0.6 * h(3)) * W;
        ry0 = kind == 0 ? -0.45 : -0.75;
        ry1 = H + 0.55;
        const color warm(1.0, 0.70, 0.42), neutral(1.0, 0.86, 0.68), cool(0.72, 0.88, 1.0);
        const color pink(1.0, 0.45, 0.75), teal(0.45, 1.0, 0.9);
        double hc = h(4);
        if (kind == 0) light = hc < 0.55 ? neutral : hc < 0.8 ? warm : hc < 0.9 ? pink : teal;
        else           light = hc < 0.7 ? warm : hc < 0.9 ? neutral : cool;
        intensity = lit ? (kind == 0 ? 2.4 + 1.8 * h(5) : 0.9 + 1.1 * h(5)) : 0.0;
        const color walls[] = {color(0.85, 0.80, 0.72), color(0.80, 0.62, 0.60), color(0.62, 0.75, 0.72),
                               color(0.90, 0.88, 0.84), color(0.70, 0.66, 0.80), color(0.88, 0.74, 0.55)};
        wall = walls[int(h(6) * 6) % 6];
        floor_col = h(7) < 0.5 ? color(0.35, 0.22, 0.12) : color(0.55, 0.52, 0.48);
        accent = walls[int(h(8) * 6) % 6] * 0.6 + color(0.25, 0.05, 0.1) * h(9);
        blind = (kind == 1 && h(10) < 0.4) ? H * (0.35 + 0.6 * h(11)) : -1;
        curtain = h(12) < 0.5 ? color(0.95, 0.85, 0.7) : color(0.9, 0.6, 0.55);
        rseed = seed;
    }

    bool scatter(const ray& r_in, const hit_record& rec, color& att, ray& sc) const override {
        scatter_info si;
        bool ok = sample(r_in, rec, si);
        att = si.attenuation; sc = si.scattered;
        return ok;
    }

    bool sample(const ray& r_in, const hit_record& rec, scatter_info& si) const override {
        vec3 d = unit_vector(r_in.direction());
        double F = fresnel(d);
        si.normal = rec.normal;
        si.diffuse = false;
        si.scattered = ray(rec.p, reflect(d, rec.normal));
        si.attenuation = color(F, F, F);
        si.lobe_axis = si.scattered.direction();
        si.lobe_ball = true;
        return true;
    }

    color emitted_ray(const ray& r_in, const hit_record& rec) const override {
        vec3 d = unit_vector(r_in.direction());
        if (dot(d, en) >= 0) return color(0, 0, 0);          // seen from behind
        return (1 - fresnel(d)) * room(rec.p, d);
    }

  private:
    point3 Q;
    vec3 eu, ev, en;
    double W, H, depth, rx0, rx1, ry0, ry1;
    int kind, rseed;
    bool lit;
    color light, wall, floor_col, accent, curtain;
    double intensity, blind;

    double fresnel(const vec3& d) const {
        double c = std::fmin(1.0, std::fabs(dot(d, en)));
        double r0 = 0.04;
        return r0 + (1 - r0) * std::pow(1 - c, 5);
    }

    color room(const point3& p, const vec3& d) const {
        double x = dot(p - Q, eu), y = dot(p - Q, ev);
        if (blind > 0 && y > blind)                          // curtain just behind the glass
            return curtain * (lit ? 0.45 * intensity : 0.015) * (0.8 + 0.2 * std::sin(x * 9.0));
        double dx = dot(d, eu), dy = dot(d, ev), dz = -dot(d, en);
        const double inf = 1e30;
        double tx = dx > 1e-9 ? (rx1 - x) / dx : dx < -1e-9 ? (rx0 - x) / dx : inf;
        double ty = dy > 1e-9 ? (ry1 - y) / dy : dy < -1e-9 ? (ry0 - y) / dy : inf;
        double tz = depth / std::fmax(dz, 1e-9);
        double t = std::fmin(tx, std::fmin(ty, tz));
        int surf = t == tz ? 0 : (t == tx ? 1 : (dy > 0 ? 2 : 3));    // back, side, ceiling, floor
        double hx = x + t * dx, hy = y + t * dy, hz = t * dz;

        // Furniture plane parallel to the glass (shop counter / bed): seen in front of the walls.
        double zf = depth * (kind == 0 ? 0.45 : 0.6);
        double ft = zf / std::fmax(dz, 1e-9);
        if (ft < t) {
            double fx = x + ft * dx, fy = y + ft * dy;
            double top = kind == 0 ? ry0 + 1.0 : ry0 + 0.55;
            double fx0 = rx0 + 0.25 * (rx1 - rx0), fx1 = rx1 - 0.2 * (rx1 - rx0);
            if (fy < top && fx > fx0 && fx < fx1) {
                color base = kind == 0 ? color(0.25, 0.15, 0.08) : color(0.92, 0.9, 0.86);
                double edge = (top - fy) < 0.05 ? 1.6 : 1.0;
                return base * edge * lighting(point3(fx, fy, zf), 0.75);
            }
        }

        point3 hp(hx, hy, hz);
        color albedo;
        double cx = 0.5 * (rx0 + rx1);
        if (surf == 0) {                                     // back wall
            albedo = wall;
            if (kind == 0) {
                // Shelves with goods.
                if (hy > ry0 + 0.35 && hy < ry1 - 0.7) {
                    double sh = (hy - ry0 - 0.35) / 0.42;
                    double fs = sh - std::floor(sh);
                    if (fs < 0.08) albedo = color(0.15, 0.1, 0.06);
                    else {
                        double g = pnoise::hash2(int(std::floor(hx / 0.16)) + rseed * 3, int(std::floor(sh)) + 17);
                        if (g < 0.75 && fs < 0.75) {
                            double hu = pnoise::hash2(int(std::floor(hx / 0.16)) * 5, int(std::floor(sh)) + rseed);
                            albedo = hu < 0.3 ? color(0.9, 0.2, 0.3) : hu < 0.5 ? color(0.2, 0.6, 0.9)
                                   : hu < 0.7 ? color(0.95, 0.8, 0.3) : hu < 0.85 ? color(0.9, 0.9, 0.88) : color(0.3, 0.8, 0.5);
                        }
                    }
                }
            } else {
                // A picture above the bed.
                if (std::fabs(hx - cx) < 0.45 && hy > ry0 + 1.25 && hy < ry0 + 1.85) albedo = accent;
                if (hy < ry0 + 0.95 && std::fabs(hx - cx) < 1.0) albedo = wall * 0.55;   // headboard
            }
        } else if (surf == 1) {
            albedo = wall * 0.9;
            if (kind == 1 && hz > depth * 0.2 && hz < depth * 0.45 && hy > ry0 + 0.9 && hy < ry1 - 0.5)
                albedo = accent * 0.8;                       // a door or a wardrobe
        } else if (surf == 2) {
            albedo = color(0.9, 0.9, 0.88);
            double lx = hx - cx, lz = hz - depth * 0.55;
            if (lit && lx * lx + lz * lz < 0.06) return light * intensity * 4.0;  // the lamp
        } else {
            albedo = floor_col;
        }
        // Darker corners (ambient occlusion).
        double e1 = std::fmin(std::fmin(hx - rx0, rx1 - hx), std::fmin(hy - ry0, ry1 - hy));
        double e2 = std::fmin(e1, depth - hz);
        double ao = 0.55 + 0.45 * pnoise::smoothstep(0.0, 0.6, std::fmin(e1, e2 + 0.3));
        return albedo * ao * lighting(hp, surf == 2 ? 0.4 : 1.0);
    }

    // Light at a point of the room: the ceiling lamp (falls off with distance) + a little
    // light from the street.
    color lighting(const point3& hp, double k) const {
        point3 lamp(0.5 * (rx0 + rx1), ry1 - 0.1, depth * 0.55);
        double d2 = (hp - lamp).length_squared();
        color street(0.10, 0.07, 0.08);
        return street + light * (intensity * k * 2.2 / (1.0 + 0.6 * d2));
    }
};

}  // namespace nc


#endif
