#ifndef GPU_EXPORT_H
#define GPU_EXPORT_H
//==============================================================================================
// FROM THE CPU SCENE TO FLAT GPU ARRAYS (Checkpoint 6, naive GPU version)
//
// The scene is built on the CPU exactly as for the CPU renderer (neon_coast/, about 0.9 s).
// gpu_exporter then walks it once and writes every part into flat arrays (gpu_types.h):
//
//   BVH (bvh.h)               -> nodes[]      the SAME binary tree the CPU renderer uses with
//                                             --bvh binary; children are indices, not pointers
//   triangle, sphere, quad,   -> prims[]      one gpu_primitive per object
//   capsule
//   materials                 -> materials[]  type + parameters, every C++ object once
//   textures                  -> textures[]
//   tube_light_list (lights.h)-> tubes[], light_cdf[], light_pglob[], grid_idx[], grid_cdf[]
//   camera, sky, settings     -> params
//
// Doubles become floats here. The CPU scene itself is not changed. An object of a type the GPU
// version does not know (the volumes or image textures of the book scenes, for example) stops
// the export with an error message: the GPU version renders the neon coast (scenes 11, 12).
//
// Nothing here uses OpenCL: the same arrays (gpu_scene.h) can be given to another GPU API.
//==============================================================================================

#include "rtweekend.h"            // first, as in every file of the project
#include "gpu/gpu_scene.h"

#include "bvh.h"
#include "camera.h"
#include "capsule.h"
#include "hittable_list.h"
#include "lights.h"
#include "material.h"
#include "path_tracer.h"
#include "quad.h"
#include "sky.h"
#include "sphere.h"
#include "texture.h"
#include "triangle.h"
#include "neon_coast/nc_materials.h"
#include "neon_coast/nc_props.h"

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <typeinfo>
#include <vector>


class gpu_exporter {
  public:
    // Fills `out` from the CPU scene (world = the list of BVHs the scene builder made, the
    // camera after prepare(), the lighting of the neon coast). Returns false and the reason in
    // `error` if the scene contains something the GPU version cannot render.
    bool export_scene(const hittable_list& world, const camera& cam, const scene_lighting& L,
                      unsigned seed, gpu_scene& out, std::string& error) {
        S = &out;
        err.clear();
        texture_index.clear();
        out = gpu_scene();
        std::memset(&out.params, 0, sizeof(out.params));

        // The BVHs: one root per object of the world list (objects and the huge surfaces).
        if (world.objects.empty() || world.objects.size() > 4) {
            error = "the world list must contain 1 to 4 objects (BVHs)";
            return false;
        }
        out.params.n_roots = int(world.objects.size());
        for (size_t i = 0; i < world.objects.size(); i++)
            out.params.roots[i] = add_object(world.objects[i].get());

        camera_params(cam, out.params);
        export_lighting(L);
        out.params.seed = int(seed);

        if (err.empty()) check_indices(out);
        error = err;
        return err.empty();
    }

    // Every index in the arrays must point inside its array: the GPU does not check, and an
    // index outside an array reads whatever memory lies there (a different value in every run).
    void check_indices(const gpu_scene& sc) {
        const long n_nodes = long(sc.nodes.size()), n_prims = long(sc.prims.size());
        const long n_mats = long(sc.materials.size()), n_tex = long(sc.textures.size());
        const long n_tubes = long(sc.tubes.size());
        auto child_ok = [&](int ref) { return ref >= 0 ? ref < n_nodes : (-1L - ref) < n_prims; };
        auto tex_ok = [&](int t, bool optional) { return (optional && t == -1) || (t >= 0 && t < n_tex); };

        for (int i = 0; i < sc.params.n_roots; i++)
            if (!child_ok(sc.params.roots[i])) {
                fail("root " + std::to_string(i) + " is outside the arrays");
                return;
            }
        for (size_t i = 0; i < sc.nodes.size(); i++)
            if (!child_ok(sc.nodes[i].left) || !child_ok(sc.nodes[i].right)) {
                fail("BVH node " + std::to_string(i) + " has a child outside the arrays");
                return;
            }
        for (size_t i = 0; i < sc.prims.size(); i++)
            if (sc.prims[i].material < 0 || sc.prims[i].material >= n_mats) {
                fail("primitive " + std::to_string(i) + " has no valid material");
                return;
            }
        for (size_t i = 0; i < sc.materials.size(); i++) {
            const gpu_material& m = sc.materials[i];
            bool ok = true;
            if (m.type == MAT_LAMBERTIAN) ok = tex_ok(m.p.lambertian.albedo_tex, false);
            if (m.type == MAT_GLOSSY)
                ok = tex_ok(m.p.glossy.albedo_tex, false) && tex_ok(m.p.glossy.roughness_tex, true) &&
                     tex_ok(m.p.glossy.coat_tex, true);
            if (!ok) {
                fail("material " + std::to_string(i) + " has a texture index outside the array");
                return;
            }
        }
        for (size_t i = 0; i < sc.grid_idx.size(); i++)
            if (sc.grid_idx[i] < 0 || sc.grid_idx[i] >= n_tubes) {
                fail("light grid entry " + std::to_string(i) + " is not a tube");
                return;
            }
        // The light grid: nx * nz columns, 2 layers (below and above grid_y_split), K tubes each.
        const size_t entries = size_t(sc.params.grid_nx) * size_t(sc.params.grid_nz) * 2 *
                               size_t(sc.params.grid_K);
        if (sc.params.grid_K > 0 && (sc.grid_idx.size() != entries || sc.grid_cdf.size() != entries))
            fail("the light grid arrays do not match its size");
        if (long(sc.light_cdf.size()) != n_tubes || long(sc.light_pglob.size()) != n_tubes ||
            sc.params.n_tubes != n_tubes)
            fail("the light tables do not match the number of tubes");
    }

    // The ray through the center of pixel (i, j), without jitter and lens: the same ray as
    // camera::primary_hit and the GPU kernel primary_hits (used by the geometry check).
    static ray center_ray(const camera& cam, int i, int j) {
        return ray(cam.center, cam.pixel00_loc + i * cam.pixel_delta_u + j * cam.pixel_delta_v - cam.center);
    }

    // The camera part of the parameters, from a camera after prepare(): the ray of pixel (i, j)
    // starts at `center` (or on the defocus disk) and goes through
    // pixel00 + (i + dx) * delta_u + (j + dy) * delta_v. export_scene uses it, and the
    // interactive program after every camera move (the rest of the parameters stays the same).
    static void camera_params(const camera& cam, gpu_params& P) {
        P.center    = f4(cam.center);
        P.pixel00   = f4(cam.pixel00_loc);
        P.delta_u   = f4(cam.pixel_delta_u);
        P.delta_v   = f4(cam.pixel_delta_v);
        P.defocus_u = f4(cam.defocus_disk_u);
        P.defocus_v = f4(cam.defocus_disk_v);
        P.use_defocus = cam.defocus_angle > 0 ? 1 : 0;
        P.width     = cam.image_width;
        P.height    = cam.image_height;
        P.max_depth = cam.max_depth;
    }

  private:
    gpu_scene*                    S = nullptr;
    std::map<const texture*, int> texture_index;
    std::string                   err;           // first error, empty = ok

    static float4 f4(const vec3& v, double w = 0) {
        float4 r = {float(v.x()), float(v.y()), float(v.z()), float(w)};
        return r;
    }

    // Box corners: rounded down (min) or up (max) to float, so that the float box always
    // contains the double box of the CPU (plain rounding could cut a tiny slice off it).
    static float round_down(double x) {
        float f = float(x);
        return double(f) > x ? std::nextafter(f, -INFINITY) : f;
    }
    static float round_up(double x) {
        float f = float(x);
        return double(f) < x ? std::nextafter(f, INFINITY) : f;
    }

    void fail(const std::string& what) { if (err.empty()) err = what; }

    // A node of the BVH or a primitive. Returns the child reference used in gpu_bvh_node:
    // >= 0 the index of a node, < 0 a primitive (-1 - index). Depth first, parent first.
    int add_object(const hittable* h) {
        if (const bvh_node* n = dynamic_cast<const bvh_node*>(h)) {
            const int index = int(S->nodes.size());
            S->nodes.push_back(gpu_bvh_node());
            const int left  = add_object(n->left.get());
            const int right = (n->right == n->left) ? left : add_object(n->right.get());
            gpu_bvh_node& g = S->nodes[size_t(index)];     // (the vector may have grown)
            float4 lo = {round_down(n->bbox.x.min), round_down(n->bbox.y.min), round_down(n->bbox.z.min), 0.0f};
            float4 hi = {round_up(n->bbox.x.max), round_up(n->bbox.y.max), round_up(n->bbox.z.max), 0.0f};
            g.box_min = lo;
            g.box_max = hi;
            g.left  = left;
            g.right = right;
            g.pad0 = g.pad1 = 0;
            return index;
        }
        return -1 - add_primitive(h);
    }

    int add_primitive(const hittable* h) {
        gpu_primitive p;
        std::memset(&p, 0, sizeof(p));

        if (const triangle* t = dynamic_cast<const triangle*>(h)) {
            p.type = PRIM_TRIANGLE;
            p.a = f4(t->a);
            p.b = f4(t->e1);
            p.c = f4(t->e2);
            if (t->smooth) {
                p.flags |= PRIM_SMOOTH;
                p.n0 = f4(t->na); p.n1 = f4(t->nb); p.n2 = f4(t->nc);
            }
            if (t->has_uv) {
                p.flags |= PRIM_HAS_UV;
                float4 uv01 = {float(t->ta.x()), float(t->ta.y()), float(t->tb.x()), float(t->tb.y())};
                float4 uv2  = {float(t->tc.x()), float(t->tc.y()), 0.0f, 0.0f};
                p.uv01 = uv01; p.uv2 = uv2;
            }
            p.extra = f4(t->geo_normal);
            p.material = material_id(t->mat.get());
        } else if (const sphere* s = dynamic_cast<const sphere*>(h)) {
            p.type = PRIM_SPHERE;
            p.a = f4(s->center, s->radius);
            p.material = material_id(s->mat.get());
        } else if (const quad* q = dynamic_cast<const quad*>(h)) {
            p.type = PRIM_QUAD;
            p.a = f4(q->Q);
            p.b = f4(q->u);
            p.c = f4(q->v);
            p.n0 = f4(q->w);
            p.extra = f4(q->normal, q->D);
            p.material = material_id(q->mat.get());
        } else if (const capsule* c = dynamic_cast<const capsule*>(h)) {
            p.type = PRIM_CAPSULE;
            p.a = f4(c->a, c->radius);
            p.b = f4(c->b);
            p.c = f4(c->ba, c->baba);
            p.material = material_id(c->mat.get());
        } else {
            fail(std::string("object type not supported on the GPU: ") + typeid(*h).name());
            return 0;
        }
        S->prims.push_back(p);
        return int(S->prims.size()) - 1;
    }

    // Index of material m in the material array (added the first time it is seen).
    int material_id(const material* m) {
        std::map<const material*, int>::const_iterator it = S->material_index.find(m);
        if (it != S->material_index.end()) return it->second;

        gpu_material g;
        std::memset(&g, 0, sizeof(g));

        // Derived classes before their base classes (glossy_emissive is a glossy, neon_light a
        // diffuse_light).
        if (const lambertian* x = dynamic_cast<const lambertian*>(m)) {
            g.type = MAT_LAMBERTIAN;
            g.p.lambertian.albedo_tex = texture_id(x->tex);
        } else if (const nc::glossy_emissive* x = dynamic_cast<const nc::glossy_emissive*>(m)) {
            fill_glossy(*x, g);
            g.emit = f4(x->emit);
        } else if (const glossy* x = dynamic_cast<const glossy*>(m)) {
            fill_glossy(*x, g);
        } else if (const metal* x = dynamic_cast<const metal*>(m)) {
            g.type = MAT_METAL;
            g.p.metal.albedo = f4(x->albedo);
            g.p.metal.fuzz = float(x->fuzz);
        } else if (const nc::thin_glass* x = dynamic_cast<const nc::thin_glass*>(m)) {
            g.type = MAT_THIN_GLASS;
            g.p.thin_glass.tint = f4(x->tint);
            g.p.thin_glass.ior = float(x->ior);
        } else if (const nc::leaf* x = dynamic_cast<const nc::leaf*>(m)) {
            g.type = MAT_LEAF;
            g.p.leaf.front = f4(x->front);
            g.p.leaf.through = f4(x->through);
            g.p.leaf.transmit = float(x->transmit);
        } else if (const nc::curtain_wall* x = dynamic_cast<const nc::curtain_wall*>(m)) {
            g.type = MAT_CURTAIN_WALL;
            g.p.curtain_wall.tint = f4(x->tint);
            g.p.curtain_wall.panels_u = float(x->nu);
            g.p.curtain_wall.panels_v = float(x->nv);
            g.p.curtain_wall.lit = float(x->lit);
        } else if (const nc::skyline_facade* x = dynamic_cast<const nc::skyline_facade*>(m)) {
            g.type = MAT_SKYLINE_FACADE;
            g.p.skyline.wall = f4(x->wall);
            g.p.skyline.cols = float(x->cols);
            g.p.skyline.rows = float(x->rows);
            g.p.skyline.lit = float(x->lit);
            g.p.skyline.seed = x->seed;
        } else if (const nc::interior_window* x = dynamic_cast<const nc::interior_window*>(m)) {
            g.type = MAT_INTERIOR_WINDOW;
            g.p.window.Q = f4(x->Q);
            g.p.window.eu = f4(x->eu);
            g.p.window.ev = f4(x->ev);
            g.p.window.en = f4(x->en);
            g.p.window.light = f4(x->light);
            g.p.window.wall = f4(x->wall);
            g.p.window.floor_col = f4(x->floor_col);
            g.p.window.accent = f4(x->accent);
            g.p.window.curtain = f4(x->curtain);
            g.p.window.W = float(x->W);
            g.p.window.H = float(x->H);
            g.p.window.depth = float(x->depth);
            g.p.window.rx0 = float(x->rx0);
            g.p.window.rx1 = float(x->rx1);
            g.p.window.ry0 = float(x->ry0);
            g.p.window.ry1 = float(x->ry1);
            g.p.window.intensity = float(x->intensity);
            g.p.window.blind = float(x->blind);
            g.p.window.kind = x->kind;
            g.p.window.seed = x->rseed;
            g.p.window.lit = x->lit ? 1 : 0;
        } else if (const nc::poster_light* x = dynamic_cast<const nc::poster_light*>(m)) {
            g.type = MAT_POSTER_LIGHT;
            g.p.poster.top = f4(x->top);
            g.p.poster.bottom = f4(x->bottom);
            g.p.poster.intensity = float(x->intensity);
        } else if (const diffuse_light* x = dynamic_cast<const diffuse_light*>(m)) {
            // emitted() = tex->value(u, v, p); the neon coast only has solid colors here.
            const solid_color* c = dynamic_cast<const solid_color*>(x->tex.get());
            if (!c) fail("diffuse_light with a texture that is not a solid color");
            g.type = MAT_DIFFUSE_LIGHT;
            if (c) g.emit = f4(c->albedo);
            g.sampled_light = m->is_sampled_light() ? 1 : 0;      // neon_light
        } else {
            fail(std::string("material not supported on the GPU: ") + typeid(*m).name());
        }

        const int index = int(S->materials.size());
        S->materials.push_back(g);
        S->material_index[m] = index;
        return index;
    }

    void fill_glossy(const glossy& x, gpu_material& g) {
        g.type = MAT_GLOSSY;
        g.p.glossy.coat_color = f4(x.coat_color);
        g.p.glossy.albedo_tex = texture_id(x.albedo);
        g.p.glossy.roughness_tex = texture_id(x.roughness_tex);
        g.p.glossy.coat_tex = texture_id(x.coat_tex);
        g.p.glossy.roughness = float(x.roughness);
        g.p.glossy.coat = float(x.coat);
        g.p.glossy.ior = float(x.ior);
        g.p.glossy.ggx = x.ggx ? 1 : 0;
        g.p.glossy.bump = BUMP_NONE;
        if (const normal_perturbation* bump = x.bump.get()) {
            if (const nc::asphalt_bump* b = dynamic_cast<const nc::asphalt_bump*>(bump)) {
                g.p.glossy.bump = BUMP_ASPHALT;
                g.p.glossy.bump_coarse = float(b->coarse);
                g.p.glossy.bump_fine = float(b->fine);
            } else if (dynamic_cast<const nc::sea_waves*>(bump)) {
                g.p.glossy.bump = BUMP_SEA;
            } else {
                fail(std::string("bump map not supported on the GPU: ") + typeid(*bump).name());
            }
        }
    }

    // Index of the texture in the texture array, -1 for "no texture".
    int texture_id(const shared_ptr<texture>& tp) {
        if (!tp) return -1;
        const texture* t = tp.get();
        std::map<const texture*, int>::const_iterator it = texture_index.find(t);
        if (it != texture_index.end()) return it->second;

        gpu_texture g;
        std::memset(&g, 0, sizeof(g));
        if (const solid_color* x = dynamic_cast<const solid_color*>(t)) {
            g.type = TEX_SOLID;
            g.p.solid.color = f4(x->albedo);
        } else if (const nc::asphalt_color* x = dynamic_cast<const nc::asphalt_color*>(t)) {
            g.type = TEX_ASPHALT_COLOR;
            const std::vector<double>& cz = x->s.cross_z;
            if (cz.size() > 4) fail("asphalt texture: more than 4 cross streets");
            float z[4] = {0, 0, 0, 0};
            for (size_t i = 0; i < cz.size() && i < 4; i++) z[i] = float(cz[i]);
            float4 zz = {z[0], z[1], z[2], z[3]};
            g.p.asphalt.cross_z = zz;
            g.p.asphalt.n_cross = int(cz.size() < 4 ? cz.size() : 4);
            g.p.asphalt.cross_half = float(x->s.cross_half);
            g.p.asphalt.road_half = float(x->s.road_half);
        } else if (const nc::asphalt_coat* x = dynamic_cast<const nc::asphalt_coat*>(t)) {
            g.type = TEX_ASPHALT_COAT;
            g.p.asphalt_coat.damp = float(x->damp);
        } else if (dynamic_cast<const nc::asphalt_roughness*>(t)) {
            g.type = TEX_ASPHALT_ROUGHNESS;
        } else if (dynamic_cast<const nc::sidewalk_color*>(t)) {
            g.type = TEX_SIDEWALK;
        } else if (dynamic_cast<const nc::terrazzo_color*>(t)) {
            g.type = TEX_TERRAZZO;
        } else if (const nc::sand_color* x = dynamic_cast<const nc::sand_color*>(t)) {
            g.type = TEX_SAND_COLOR;
            g.p.sand.shore_x = float(x->shore);
        } else if (const nc::sand_coat* x = dynamic_cast<const nc::sand_coat*>(t)) {
            g.type = TEX_SAND_COAT;
            g.p.sand.shore_x = float(x->shore);
        } else if (const nc::sea_color* x = dynamic_cast<const nc::sea_color*>(t)) {
            g.type = TEX_SEA_COLOR;
            g.p.sand.shore_x = float(x->shore);
        } else if (const nc::stucco* x = dynamic_cast<const nc::stucco*>(t)) {
            g.type = TEX_STUCCO;
            g.p.stucco.base = f4(x->base);
        } else if (const nc::stripes* x = dynamic_cast<const nc::stripes*>(t)) {
            g.type = TEX_STRIPES;
            g.p.stripes.a = f4(x->a);
            g.p.stripes.b = f4(x->b);
            g.p.stripes.count = float(x->count);
        } else if (const nc::trunk_texture* x = dynamic_cast<const nc::trunk_texture*>(t)) {
            g.type = TEX_TRUNK;
            g.p.trunk.base = f4(x->base);
            g.p.trunk.rings = float(x->rings);
        } else {
            fail(std::string("texture not supported on the GPU: ") + typeid(*t).name());
        }

        const int index = int(S->textures.size());
        S->textures.push_back(g);
        texture_index[t] = index;
        return index;
    }

    void export_lighting(const scene_lighting& L) {
        gpu_params& P = S->params;
        P.clamp_indirect   = float(L.clamp_indirect);
        P.filter_glossy    = float(L.filter_glossy);
        P.clamp_lobe_tubes = float(L.clamp_lobe_tubes);
        P.shaft_strength   = float(L.shaft_strength);
        P.shaft_range      = float(L.shaft_range);
        P.shaft_g          = float(L.shaft_g);
        P.glossy_nee_min   = float(L.glossy_nee_min);
        P.sun_blur_scale   = float(L.sun_blur_scale);
        P.sun_lobe_scale   = float(L.sun_lobe_scale);
        P.rr_start         = L.rr_start;
        P.ris_candidates   = L.ris_candidates;

        // Sky and sun.
        P.has_sky = L.sky ? 1 : 0;
        if (L.sky) {
            const sunset_sky& k = *L.sky;
            gpu_sky& g = P.sky;
            g.sun_dir      = f4(k.sun_dir);
            g.sun_color    = f4(k.sun_color);
            g.zenith       = f4(k.zenith);
            g.upper        = f4(k.upper);
            g.horizon_away = f4(k.horizon_away);
            g.horizon_sun  = f4(k.horizon_sun);
            g.below        = f4(k.below);
            g.cloud_tint   = f4(k.cloud_tint);
            g.sun_disk_radiance = f4(k.sun_disk_radiance());
            g.sun_irradiance    = f4(k.sun_irradiance());
            g.sun_radius     = float(k.sun_radius);
            g.cos_sun_radius = float(std::cos(k.sun_radius));
            g.solid_angle    = float(k.solid_angle());
            g.sky_scale      = float(k.sky_scale);
            g.halo_strength  = float(k.halo_strength);
            g.cloud_amount   = float(k.cloud_amount);
            g.cloud_height   = float(k.cloud_height);
            g.haze_density   = float(k.haze_density);
        }

        // Neon tubes: the pieces, the global power table and the light grid.
        const tube_light_list& T = L.tubes;
        P.has_tubes = T.empty() ? 0 : 1;
        P.n_tubes = int(T.lights.size());
        for (size_t i = 0; i < T.lights.size(); i++) {
            const tube_light& l = T.lights[i];
            gpu_tube g;
            g.a = f4(l.a, l.radius);
            g.b = f4(l.b, l.cap_area);
            g.radiance = f4(l.radiance);
            S->tubes.push_back(g);
        }
        for (size_t i = 0; i < T.cdf.size(); i++) S->light_cdf.push_back(float(T.cdf[i]));
        for (size_t i = 0; i < T.pglob.size(); i++) S->light_pglob.push_back(float(T.pglob[i]));
        P.light_total = float(T.total);
        P.cell_share  = float(T.cell_share);
        if (!T.gcdf.empty()) {
            P.grid_K       = int(T.K);
            P.grid_nx      = T.gnx;
            P.grid_nz      = T.gnz;
            P.grid_x0      = float(T.gx0);
            P.grid_z0      = float(T.gz0);
            P.grid_cell    = float(T.gcell);
            P.grid_y_split = float(T.gy_split);
            S->grid_idx = T.gidx;
            S->grid_cdf = T.gcdf;
        }
    }
};


#endif
