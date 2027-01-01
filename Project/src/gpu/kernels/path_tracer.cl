//==============================================================================================
// GPU CODE 6/6: THE PATH TRACER AND THE KERNELS
//
// CPU twins: path_tracer.h (sample_sun, lobe_eval, sample_sun_lobe, sample_tubes,
// sun_inscatter, trace_path) and camera.h (get_ray, render_row).
//
// The kernels (the functions the host starts on the GPU, marked __kernel):
//   render_samples   one thread per pixel: traces `count` paths through the pixel and adds
//                    their sum to the accumulation buffer (the image is the sum / spp)
//   primary_hits     one thread per pixel: the ray through the pixel center, for the geometry
//                    check against the CPU (--gpu-check)
//   struct_sizes     sizes and offsets of the shared structures, so the host can check that
//                    the GPU sees the same memory layout as the C++ code
//
// This is a "naive" GPU port: every thread runs the whole algorithm of the CPU for its pixel,
// one path after another (a "megakernel"). Threads whose paths are short wait for those whose
// paths are long, and materials with different code paths make neighbouring threads diverge.
// Faster GPU renderers split the work into stages (wavefront path tracing), sort rays, and
// use the ray tracing hardware; none of that is done here on purpose.
//==============================================================================================

// The `add` lambda of trace_path: after a diffuse bounce a single contribution is limited to
// luminance clamp_indirect (removes fireflies).
void add_light(float3* radiance, float3 c, bool had_diffuse, float clamp_indirect) {
    if (had_diffuse) {
        const float lum = luminance(c);
        if (lum > clamp_indirect) { *radiance += c * (clamp_indirect / lum); return; }
    }
    *radiance += c;
}

// sample_sun: direct light of the sun at p for a Lambert surface with albedo 1, 0 in shadow.
float3 sample_sun(const scene_data* S, float3 p, float3 n, float3 geo_n, rng_t* rng) {
    __constant gpu_sky* k = &S->P->sky;
    const float3 l = sky_sample_sun(k, rng);
    const float cos_s = dot(n, l);
    if (cos_s <= 0.0f || dot(geo_n, l) <= 0.0f) return (float3)(0.0f);
    hit_record tmp;
    if (world_hit(S, make_ray(p, l), 0.001f, INFINITY, &tmp)) return (float3)(0.0f);
    return k->sun_irradiance.xyz * (cos_s / PI);
}


//----------------------------------------------------------------------------------------------
// lobe_eval: how a surface point reflects light coming from unit direction l (see the long
// comment in path_tracer.h for the formulas).
//----------------------------------------------------------------------------------------------

typedef struct {
    bool   diffuse;
    float3 n;          // shading normal (diffuse)
    float3 axis;       // mirror direction (fuzzy mirror) or normal (micro-facet)
    float  r;          // spread
    bool   ball;       // random vector in the ball (true) or on the sphere
    bool   facet;      // micro-facet lobe
    float3 v;          // towards the viewer (micro-facet)
    bool   ggx;        // GGX micro-facet normals
} lobe_eval;

lobe_eval diffuse_lobe(float3 n) {
    lobe_eval f;
    f.diffuse = true;
    f.n = n;
    f.axis = (float3)(0.0f);
    f.r = 0.0f;
    f.ball = false;
    f.facet = false;
    f.v = (float3)(0.0f);
    f.ggx = false;
    return f;
}

lobe_eval reflection_lobe(float3 n, const scatter_info* si, float spread, float3 view) {
    lobe_eval f;
    f.diffuse = false;
    f.n = n;
    f.axis = si->lobe_axis;
    f.r = spread;
    f.ball = si->lobe_ball;
    f.facet = si->lobe_facet;
    f.v = view;
    f.ggx = si->lobe_ggx;
    return f;
}

float ggx_density(float c, float alpha) {
    if (c <= 1e-6f) return 0.0f;
    const float c2 = c * c, t2 = (1.0f - c2) / c2, a2 = alpha * alpha;
    const float k = a2 + t2;
    return a2 / (PI * c2 * c * k * k);
}

float cone_density(float a, float r, bool ball) {
    if (a <= 0.0f) return 0.0f;
    const float D = a * a - 1.0f + r * r;
    if (D <= 0.0f) return 0.0f;
    float s = sqrt(D);
    if (ball) return s * (3.0f * a * a + D) / (2.0f * PI * r * r * r);
    s = fmax(s, 0.05f * r);                                  // infinite at the cone edge
    return (a * a + D) / (2.0f * PI * r * s);
}

// lobe_eval::operator()
float lobe_value(const lobe_eval* f, float3 l) {
    if (f->diffuse) { const float c = dot(f->n, l); return c > 0.0f ? c / PI : 0.0f; }
    if (f->facet) {
        const float3 hv = f->v + l;
        const float len = length(hv);
        if (len < 1e-9f) return 0.0f;
        const float3 h = hv / len;
        const float vh = dot(f->v, h);
        if (vh <= 1e-4f) return 0.0f;
        const float ph = f->ggx ? ggx_density(dot(h, f->axis), f->r)
                                : cone_density(dot(h, f->axis), f->r, true);
        return ph / (4.0f * vh);
    }
    return cone_density(dot(l, f->axis), f->r, f->ball);
}

// sample_sun_lobe: direct light of the sun through the blurry reflection lobe f.
float3 sample_sun_lobe(const scene_data* S, float3 p, const lobe_eval* f, float3 geo_n, rng_t* rng) {
    __constant gpu_sky* k = &S->P->sky;
    const float3 l = sky_sample_sun(k, rng);
    if (dot(geo_n, l) <= 0.0f) return (float3)(0.0f);
    const float fl = lobe_value(f, l);
    if (fl <= 0.0f) return (float3)(0.0f);
    hit_record tmp;
    if (world_hit(S, make_ray(p, l), 0.001f, INFINITY, &tmp)) return (float3)(0.0f);
    return k->sun_irradiance.xyz * (fl * S->P->sun_lobe_scale);
}

// sample_tubes: direct light of the neon tubes at p for the lobe f, one tube chosen with RIS
// (resampled importance sampling: M candidates, one kept with probability ~ its contribution).
float3 sample_tubes(const scene_data* S, float3 p, const lobe_eval* f, float3 geo_n,
                    float max_lum, rng_t* rng) {
    const int M = S->P->ris_candidates;
    float  w_sum = 0.0f;
    float3 chosen_f = (float3)(0.0f);
    float  chosen_phat = 0.0f;
    float3 chosen_s = (float3)(0.0f);
    float  chosen_r = 0.0f;

    for (int m = 0; m < M; m++) {
        float prob;
        const int k = pick_light_at(S, p, random_float(rng), &prob);
        __global const gpu_tube* t = &S->tubes[k];
        const float3 axis = t->b.xyz - t->a.xyz;
        const float len = length(axis);
        const float radius = t->a.w, cap_area = t->b.w;
        const float3 s = t->a.xyz + random_float(rng) * axis;
        const float3 d = s - p;
        const float dist2 = dot(d, d);
        const float dist = sqrt(dist2);
        const float3 l = d / dist;
        if (dot(geo_n, l) <= 0.0f) continue;
        const float fl = lobe_value(f, l);
        if (fl <= 0.0f) continue;
        const float sin_phi = len > 0.0f ? length(cross(axis / len, l)) : 1.0f;
        const float proj_area = 2.0f * radius * len * sin_phi + cap_area;
        const float denom = fmax(dist2, 4.0f * radius * radius);
        const float3 fc = t->radiance.xyz * fl * (proj_area / denom);
        const float phat = luminance(fc);
        if (phat <= 0.0f) continue;
        const float w = phat / prob;
        w_sum += w;
        if (random_float(rng) * w_sum < w) {
            chosen_f = fc; chosen_phat = phat; chosen_s = s; chosen_r = radius;
        }
    }
    if (w_sum <= 0.0f || chosen_phat <= 0.0f) return (float3)(0.0f);

    // One shadow ray to the chosen point, stopping just before the tube surface.
    const float3 d = chosen_s - p;
    const float dist = length(d);
    const float t_max = (dist - 1.05f * chosen_r) / dist;
    if (t_max > 0.0f) {
        hit_record tmp;
        if (world_hit(S, make_ray(p, d), 0.001f / dist, t_max, &tmp) &&
            !S->materials[tmp.mat].sampled_light)
            return (float3)(0.0f);
    }
    float3 result = chosen_f * (w_sum / ((float)M * chosen_phat));
    if (max_lum > 0.0f) {
        const float lum = luminance(result);
        if (lum > max_lum) result = result * (max_lum / lum);
    }
    return result;
}

// sun_inscatter: sunlight scattered towards the viewer by the haze on the segment
// o + s * dir, s in [0, len] (one random point on the segment).
float3 sun_inscatter(const scene_data* S, float3 o, float3 dir, float len, rng_t* rng) {
    __constant gpu_params* P = S->P;
    __constant gpu_sky* k = &P->sky;
    if (len <= 0.0f) return (float3)(0.0f);
    const float s = random_float(rng) * len;
    const float3 p = o + s * dir;
    const float3 l = sky_sample_sun(k, rng);
    hit_record tmp;
    if (world_hit(S, make_ray(p, l), 0.001f, INFINITY, &tmp)) return (float3)(0.0f);
    const float sigma = P->shaft_strength * k->haze_density;
    const float T = exp(-k->haze_density * s);
    const float g = P->shaft_g, c = dot(dir, k->sun_dir.xyz);
    const float phase = (1.0f - g * g) / (4.0f * PI * pow(1.0f + g * g - 2.0f * g * c, 1.5f));
    return k->sun_irradiance.xyz * (len * T * sigma * phase);
}


//----------------------------------------------------------------------------------------------
// trace_path: the radiance arriving along ray r0. The same loop as path_tracer.h, line by line.
//----------------------------------------------------------------------------------------------

float3 trace_path(const scene_data* S, ray r0, rng_t* rng) {
    __constant gpu_params* P = S->P;
    __constant gpu_sky* sky = &P->sky;
    float3 radiance = (float3)(0.0f), beta = (float3)(1.0f);
    bool  count_sun = true;          // false right after a diffuse bounce (the sun was sampled)
    bool  count_tubes = true;        // false after a bounce that sampled the tubes
    float sun_blur = 0.0f;           // filter glossy
    bool  had_diffuse = false;       // the path has passed a diffuse surface
    ray   r = r0;
    const bool has_sky = P->has_sky != 0;
    const bool has_tubes = P->has_tubes != 0;
    const float clamp_ind = P->clamp_indirect;

    for (int bounce = 0; bounce < P->max_depth; bounce++) {
        const bool shafts = has_sky && P->shaft_strength > 0.0f && !had_diffuse;
        hit_record rec;
        if (!world_hit(S, r, 0.001f, INFINITY, &rec)) {
            if (has_sky) {
                const float3 d = normalize(r.dir);
                add_light(&radiance, beta * sky_radiance(sky, d, count_sun, sun_blur), had_diffuse, clamp_ind);
                if (shafts)
                    add_light(&radiance, beta * sun_inscatter(S, r.orig, d, P->shaft_range, rng), had_diffuse, clamp_ind);
            }
            break;
        }

        const float dlen = length(r.dir);
        const float3 dir = r.dir / dlen;

        // Haze over the segment from the ray origin to the hit point.
        if (has_sky && sky->haze_density > 0.0f) {
            const float T = exp(-sky->haze_density * rec.t * dlen);
            add_light(&radiance, beta * (1.0f - T) * sky_haze_color(sky, dir), had_diffuse, clamp_ind);
            if (shafts)
                add_light(&radiance, beta * sun_inscatter(S, r.orig, dir, fmin(rec.t * dlen, P->shaft_range), rng),
                          had_diffuse, clamp_ind);
            beta = beta * T;
        }

        const bool sampled_light = S->materials[rec.mat].sampled_light != 0;
        const float3 e = material_emitted(S, rec.mat, r, &rec);
        if ((e.x > 0.0f || e.y > 0.0f || e.z > 0.0f) && (count_tubes || !sampled_light))
            add_light(&radiance, beta * e, had_diffuse, clamp_ind);

        scatter_info si;
        scatter_info_clear(&si);
        if (!material_sample(S, rec.mat, r, &rec, &si, rng)) break;

        // Width of the reflection lobe for light sampling (filter glossy, see path_tracer.h).
        const bool has_lobe = dot(si.lobe_axis, si.lobe_axis) > 0.5f;
        float sp = si.spread;
        if (had_diffuse && has_lobe) sp = fmax(sp, P->filter_glossy);
        const bool rough_lobe = has_lobe && sp >= P->glossy_nee_min && sp < 1.0f;

        if (si.layered) {
            // Clear coat over a diffuse base: light sampling for both layers.
            const float3 geo_n = rec.normal;
            float3 direct = (float3)(0.0f);
            if (luminance(si.nee_diffuse) > 1e-3f) {
                float3 d = (float3)(0.0f);
                if (has_sky) d += sample_sun(S, rec.p, si.normal, geo_n, rng);
                if (has_tubes) {
                    const lobe_eval f = diffuse_lobe(si.normal);
                    d += sample_tubes(S, rec.p, &f, geo_n, 0.0f, rng);
                }
                direct += si.nee_diffuse * d;
            }
            if (rough_lobe) {
                const lobe_eval f = reflection_lobe(rec.normal, &si, sp, -dir);
                float3 d = (float3)(0.0f);
                if (has_sky)   d += sample_sun_lobe(S, rec.p, &f, geo_n, rng);
                if (has_tubes) d += sample_tubes(S, rec.p, &f, geo_n, P->clamp_lobe_tubes, rng);
                direct += si.nee_coat * d;
            }
            add_light(&radiance, beta * direct, had_diffuse, clamp_ind);
            if (si.diffuse || rough_lobe) {
                count_sun = false;
                count_tubes = false;
                had_diffuse = true;
            } else {
                count_sun = !had_diffuse;
                count_tubes = true;
                sun_blur = fmax(sun_blur, P->sun_blur_scale * si.spread);
            }
        } else if (si.diffuse) {
            // The side the light is gathered on: the side the ray came from, or the other side
            // for light passing through a thin leaf.
            const float3 geo_n = dot(si.normal, rec.normal) >= 0.0f ? rec.normal : -rec.normal;
            float3 direct = (float3)(0.0f);
            if (has_sky) direct += sample_sun(S, rec.p, si.normal, geo_n, rng);
            if (has_tubes) {
                const lobe_eval f = diffuse_lobe(si.normal);
                direct += sample_tubes(S, rec.p, &f, geo_n, 0.0f, rng);
            }
            add_light(&radiance, beta * si.attenuation * direct, had_diffuse, clamp_ind);
            count_sun = false;
            count_tubes = false;
            had_diffuse = true;
        } else if (rough_lobe) {
            // Blurry reflection: the sun and the tubes are sampled through the lobe.
            const lobe_eval f = reflection_lobe(rec.normal, &si, sp, -dir);
            float3 direct = (float3)(0.0f);
            if (has_sky)   direct += sample_sun_lobe(S, rec.p, &f, rec.normal, rng);
            if (has_tubes) direct += sample_tubes(S, rec.p, &f, rec.normal, P->clamp_lobe_tubes, rng);
            add_light(&radiance, beta * si.attenuation * direct, had_diffuse, clamp_ind);
            count_sun = false;
            count_tubes = false;
            had_diffuse = true;
        } else {
            count_sun = !had_diffuse;
            count_tubes = true;
            sun_blur = fmax(sun_blur, P->sun_blur_scale * si.spread);
        }

        beta = beta * si.attenuation;

        // Russian roulette.
        if (bounce >= P->rr_start) {
            float q = fmax(beta.x, fmax(beta.y, beta.z));
            if (q < 1.0f) {
                if (q < 0.05f) q = 0.05f;
                if (random_float(rng) >= q) break;
                beta = beta / q;
            }
        }
        r = si.scattered;
    }
    return radiance;
}


// camera::get_ray: random point in the pixel (anti-aliasing), start on the lens (defocus).
ray camera_ray(__constant gpu_params* P, int i, int j, rng_t* rng) {
    const float ox = random_float(rng) - 0.5f;
    const float oy = random_float(rng) - 0.5f;
    const float3 pixel_sample = P->pixel00.xyz + ((float)i + ox) * P->delta_u.xyz
                                               + ((float)j + oy) * P->delta_v.xyz;
    float3 origin = P->center.xyz;
    if (P->use_defocus) {
        const float2 d = random_in_unit_disk(rng);
        origin = P->center.xyz + d.x * P->defocus_u.xyz + d.y * P->defocus_v.xyz;
    }
    return make_ray(origin, pixel_sample - origin);
}


// Builds the scene_data from the kernel arguments (the same list in every kernel).
#define SCENE_ARGS                                                                          \
    __global const gpu_bvh_node* nodes, __global const gpu_primitive* prims,                 \
    __global const gpu_material* materials, __global const gpu_texture* textures,            \
    __global const gpu_tube* tubes, __global const float* light_cdf,                         \
    __global const float* light_pglob, __global const int* grid_idx,                         \
    __global const float* grid_cdf, __constant gpu_params* P

#define MAKE_SCENE(S)                                                                       \
    scene_data S;                                                                           \
    S.nodes = nodes; S.prims = prims; S.materials = materials; S.textures = textures;       \
    S.tubes = tubes; S.light_cdf = light_cdf; S.light_pglob = light_pglob;                  \
    S.grid_idx = grid_idx; S.grid_cdf = grid_cdf; S.P = P


// One thread per pixel: `count` samples (paths), numbers first_sample .. first_sample+count-1.
// accum[pixel].xyz += the sum of their radiance; accum[pixel].w += the number of samples that
// came out as NaN or infinity and were left out (should stay 0; the host reports it).
__kernel void render_samples(SCENE_ARGS, __global float4* accum, int first_sample, int count) {
    const int i = get_global_id(0), j = get_global_id(1);
    if (i >= P->width || j >= P->height) return;              // threads outside the image
    MAKE_SCENE(S);

    const int pixel = j * P->width + i;
    float3 sum = (float3)(0.0f);
    float bad = 0.0f;
    for (int s = 0; s < count; s++) {
        rng_t rng = rng_for_sample((uint)P->seed, (uint)pixel, (uint)(first_sample + s));
        const ray r = camera_ray(P, i, j, &rng);
        const float3 c = trace_path(&S, r, &rng);
        if (isfinite(c.x) && isfinite(c.y) && isfinite(c.z)) sum += c;
        else bad += 1.0f;
    }
    accum[pixel] += (float4)(sum, bad);
}


// One thread per pixel: the ray through the pixel center (no jitter, no lens), as
// camera::primary_hit on the CPU. out_hit = (normal, t), out_mat = material index or -1.
__kernel void primary_hits(SCENE_ARGS, __global float4* out_hit, __global int* out_mat) {
    const int i = get_global_id(0), j = get_global_id(1);
    if (i >= P->width || j >= P->height) return;
    MAKE_SCENE(S);

    const int pixel = j * P->width + i;
    const float3 target = P->pixel00.xyz + (float)i * P->delta_u.xyz + (float)j * P->delta_v.xyz;
    const ray r = make_ray(P->center.xyz, target - P->center.xyz);
    hit_record rec;
    if (world_hit(&S, r, 0.001f, INFINITY, &rec)) {
        out_hit[pixel] = (float4)(rec.normal, rec.t);
        out_mat[pixel] = rec.mat;
    } else {
        out_hit[pixel] = (float4)(0.0f);
        out_mat[pixel] = -1;
    }
}


// Sizes and a few offsets of the shared structures, compared with the C++ values at start-up.
#define OFFSET_OF(var, member) (int)((__private char*)&(var).member - (__private char*)&(var))

__kernel void struct_sizes(__global int* out) {
    if (get_global_id(0) != 0) return;
    gpu_primitive pr; gpu_bvh_node nd; gpu_material mt; gpu_texture tx; gpu_params pa;
    out[0]  = (int)sizeof(gpu_primitive);
    out[1]  = (int)sizeof(gpu_bvh_node);
    out[2]  = (int)sizeof(gpu_material);
    out[3]  = (int)sizeof(gpu_texture);
    out[4]  = (int)sizeof(gpu_tube);
    out[5]  = (int)sizeof(gpu_sky);
    out[6]  = (int)sizeof(gpu_params);
    out[7]  = OFFSET_OF(pr, type);
    out[8]  = OFFSET_OF(nd, left);
    out[9]  = OFFSET_OF(mt, p);
    out[10] = OFFSET_OF(mt, p.glossy.bump_fine);
    out[11] = OFFSET_OF(mt, p.window.lit);
    out[12] = OFFSET_OF(tx, p.asphalt.road_half);
    out[13] = OFFSET_OF(pa, roots);
    out[14] = OFFSET_OF(pa, n_tubes);
    out[15] = OFFSET_OF(pa, sky);
    out[16] = OFFSET_OF(pa, sky.haze_density);
}
