//==============================================================================================
// GPU CODE 4/6: MATERIALS
//
// CPU twins: material.h (lambertian, metal, glossy, diffuse_light), neon_coast/nc_materials.h
// (leaf, glossy_emissive, thin_glass, curtain_wall, skyline_facade, interior_window) and
// nc_props.h (poster_light).
//
// On the CPU every material is a class with the virtual functions sample() (where does the ray
// go next, with what weight) and emitted_ray() (light the surface gives off). Here a material
// is an element of the material array with a `type`, and material_sample / material_emitted
// choose the code with a switch. The body of every case is the CPU function, line by line.
//==============================================================================================

// scatter_info (material.h): what the path tracer needs to know about one bounce.
typedef struct {
    float3 attenuation;
    ray    scattered;
    bool   diffuse;          // the new direction came from a diffuse (Lambert) lobe
    float3 normal;           // shading normal (possibly bump-mapped)
    float  spread;           // width of a blurry reflection (0 = sharp mirror)
    float3 lobe_axis;        // mirror direction (or normal for micro-facets), 0 = no lobe
    bool   lobe_ball, lobe_facet, lobe_ggx;
    bool   layered;          // glossy: clear coat over a diffuse base
    float3 nee_diffuse, nee_coat;
} scatter_info;

void scatter_info_clear(scatter_info* si) {
    si->attenuation = (float3)(0.0f);
    si->scattered = make_ray((float3)(0.0f), (float3)(0.0f));
    si->diffuse = false;
    si->normal = (float3)(0.0f);
    si->spread = 0.0f;
    si->lobe_axis = (float3)(0.0f);
    si->lobe_ball = false;
    si->lobe_facet = false;
    si->lobe_ggx = false;
    si->layered = false;
    si->nee_diffuse = (float3)(0.0f);
    si->nee_coat = (float3)(0.0f);
}

// A diffuse bounce around the normal n (the same in lambertian, leaf, the frames of the
// curtain wall, ...): direction n + random unit vector.
ray diffuse_bounce(float3 p, float3 n, rng_t* rng) {
    float3 dir = n + random_unit_vector(rng);
    if (near_zero(dir)) dir = n;
    return make_ray(p, dir);
}

float schlick(float cosine, float ior) {
    float r0 = (1.0f - ior) / (1.0f + ior);
    r0 = r0 * r0;
    const float m = 1.0f - cosine;
    return r0 + (1.0f - r0) * m * m * m * m * m;
}

// glossy::ggx_normal: random micro-facet normal around n from the GGX distribution.
float3 ggx_normal(float3 n, float alpha, rng_t* rng) {
    const float u = random_float(rng);
    const float phi = 2.0f * PI * random_float(rng);
    const float t2 = alpha * alpha * u / (1.0f - u + 1e-12f);
    const float cos_t = 1.0f / sqrt(1.0f + t2);
    const float sin_t = sqrt(fmax(0.0f, 1.0f - cos_t * cos_t));
    const float3 helper = fabs(n.x) > 0.9f ? (float3)(0.0f, 1.0f, 0.0f) : (float3)(1.0f, 0.0f, 0.0f);
    const float3 e1 = normalize(cross(helper, n)), e2 = cross(n, e1);
    return normalize(sin_t * cos(phi) * e1 + sin_t * sin(phi) * e2 + cos_t * n);
}


//----------------------------------------------------------------------------------------------
// sample() of every material type
//----------------------------------------------------------------------------------------------

bool lambertian_sample(const scene_data* S, __global const gpu_material* m,
                       const hit_record* rec, scatter_info* si, rng_t* rng) {
    si->scattered = diffuse_bounce(rec->p, rec->normal, rng);
    si->attenuation = texture_value(S, m->p.lambertian.albedo_tex, rec->u, rec->v, rec->p);
    si->diffuse = true;
    si->normal = rec->normal;
    return true;
}

bool metal_sample(__global const gpu_material* m, ray r_in, const hit_record* rec,
                  scatter_info* si, rng_t* rng) {
    const float fuzz = m->p.metal.fuzz;
    float3 reflected = reflect_dir(r_in.dir, rec->normal);
    reflected = normalize(reflected) + fuzz * random_unit_vector(rng);
    si->scattered = make_ray(rec->p, reflected);
    si->attenuation = m->p.metal.albedo.xyz;
    si->diffuse = false;
    si->normal = rec->normal;
    si->spread = fuzz;
    si->lobe_axis = normalize(reflect_dir(r_in.dir, rec->normal));
    return dot(reflected, rec->normal) > 0.0f;
}

// glossy (and glossy_emissive): clear coat over a diffuse base, the coat is chosen with the
// Fresnel probability F, otherwise the base (see material.h for the full explanation).
bool glossy_sample(const scene_data* S, __global const gpu_material* m, ray r_in,
                   const hit_record* rec, scatter_info* si, rng_t* rng) {
    const float3 unit_dir = normalize(r_in.dir);
    float3 n = rec->normal;
    if (m->p.glossy.bump != BUMP_NONE) {
        const float3 bn = m->p.glossy.bump == BUMP_ASPHALT
                        ? asphalt_bump(m->p.glossy.bump_coarse, m->p.glossy.bump_fine, rec->p, n)
                        : sea_waves(rec->p, n);
        if (dot(bn, -unit_dir) > 0.02f) n = bn;             // keep it facing the viewer
    }

    float cos_theta = fmin(dot(-unit_dir, n), 1.0f);
    if (cos_theta < 0.0f) cos_theta = 0.0f;
    float k = m->p.glossy.coat;
    if (m->p.glossy.coat_tex >= 0) k *= texture_value(S, m->p.glossy.coat_tex, rec->u, rec->v, rec->p).x;
    const float F = k * schlick(cos_theta, m->p.glossy.ior);

    si->normal = n;
    float rough = m->p.glossy.roughness;
    if (m->p.glossy.roughness_tex >= 0)
        rough *= texture_value(S, m->p.glossy.roughness_tex, rec->u, rec->v, rec->p).x;
    const float3 base = texture_value(S, m->p.glossy.albedo_tex, rec->u, rec->v, rec->p);
    const float3 coat_color = m->p.glossy.coat_color.xyz;
    const float3 mirror = reflect_dir(unit_dir, n);
    si->layered     = true;
    si->nee_diffuse = (1.0f - F) * base;
    si->nee_coat    = F * coat_color;
    si->spread      = rough;
    si->lobe_axis   = n;
    si->lobe_ball   = true;
    si->lobe_facet  = true;
    si->lobe_ggx    = m->p.glossy.ggx != 0;
    if (random_float(rng) < F) {
        float3 h = m->p.glossy.ggx ? ggx_normal(n, rough, rng)              // micro-facet normal
                                   : normalize(n + rough * random_in_unit_ball(rng));
        if (dot(h, unit_dir) >= 0.0f) h = n;
        float3 dir = reflect_dir(unit_dir, h);
        if (dot(dir, rec->normal) <= 0.0f) dir = mirror;
        if (dot(dir, rec->normal) <= 0.0f) dir = reflect_dir(unit_dir, rec->normal);
        si->scattered   = make_ray(rec->p, dir);
        si->attenuation = coat_color;
        si->diffuse     = false;
    } else {
        float3 dir = n + random_unit_vector(rng);
        if (near_zero(dir) || dot(dir, rec->normal) <= 0.0f) dir = rec->normal;
        si->scattered   = make_ray(rec->p, dir);
        si->attenuation = base;
        si->diffuse     = true;
    }
    return true;
}

// nc::thin_glass: reflects with Fresnel, otherwise goes straight on, slightly tinted.
bool thin_glass_sample(__global const gpu_material* m, ray r_in, const hit_record* rec,
                       scatter_info* si, rng_t* rng) {
    const float3 d = normalize(r_in.dir);
    const float c = fmin(1.0f, fabs(dot(d, rec->normal)));
    const float ior = m->p.thin_glass.ior;
    float r0 = (1.0f - ior) / (1.0f + ior);
    r0 *= r0;
    float F = r0 + (1.0f - r0) * pown(1.0f - c, 5);
    F = fmin(1.0f, 2.0f * F / (1.0f + F));                   // two surfaces of the pane
    if (random_float(rng) < F) {
        si->scattered = make_ray(rec->p, reflect_dir(d, rec->normal));
        si->attenuation = (float3)(1.0f);
    } else {
        si->scattered = make_ray(rec->p, d);
        si->attenuation = m->p.thin_glass.tint.xyz;
    }
    si->diffuse = false;
    si->normal = rec->normal;
    return true;
}

// nc::leaf: diffuse on the lit side, part of the light passes to the other side.
bool leaf_sample(__global const gpu_material* m, const hit_record* rec, scatter_info* si, rng_t* rng) {
    si->diffuse = true;
    if (random_float(rng) < m->p.leaf.transmit) {
        si->normal = -rec->normal;
        si->attenuation = m->p.leaf.through.xyz;
    } else {
        si->normal = rec->normal;
        si->attenuation = m->p.leaf.front.xyz;
    }
    si->scattered = diffuse_bounce(rec->p, si->normal, rng);
    return true;
}

// nc::curtain_wall: mirror glass panels, each tilted a tiny bit, dark metal frames.
bool curtain_wall_sample(__global const gpu_material* m, ray r_in, const hit_record* rec,
                         scatter_info* si, rng_t* rng) {
    const float pu = rec->u * m->p.curtain_wall.panels_u, pv = rec->v * m->p.curtain_wall.panels_v;
    const float fu = nc_fract(pu), fv = nc_fract(pv);
    si->normal = rec->normal;
    if (fu < 0.05f || fu > 0.95f || fv < 0.07f || fv > 0.93f) {
        // Frame: dark anodized metal.
        si->scattered = diffuse_bounce(rec->p, rec->normal, rng);
        si->attenuation = (float3)(0.035f, 0.035f, 0.04f);
        si->diffuse = true;
        return true;
    }
    const int iu = (int)floor(pu), iv = (int)floor(pv);
    const float h1 = pn_hash2(iu * 7 + 3, iv * 13 + 1) - 0.5f;
    const float h2 = pn_hash2(iu * 11 + 5, iv * 3 + 9) - 0.5f;
    float3 n = rec->normal;
    const float3 helper = fabs(n.y) < 0.9f ? (float3)(0.0f, 1.0f, 0.0f) : (float3)(1.0f, 0.0f, 0.0f);
    const float3 t1 = normalize(cross(helper, n)), t2 = cross(n, t1);
    n = normalize(n + 0.012f * h1 * t1 + 0.012f * h2 * t2);
    const float3 d = normalize(r_in.dir);
    float3 refl = reflect_dir(d, n);
    if (dot(refl, rec->normal) <= 0.0f) refl = reflect_dir(d, rec->normal);
    const float c = fmin(1.0f, fmax(0.0f, dot(-d, n)));
    const float F = pown(1.0f - c, 5);
    const float shade = 0.85f + 0.3f * pn_hash2(iu * 5 + 1, iv * 17 + 2);
    si->attenuation = nc_mix(m->p.curtain_wall.tint.xyz * shade, (float3)(0.95f, 0.95f, 0.95f), F);
    si->scattered = make_ray(rec->p, refl);
    si->diffuse = false;
    si->lobe_axis = refl;
    si->lobe_ball = true;
    return true;
}

// nc::interior_window: the glass reflects with Fresnel (sharp mirror).
float window_fresnel(__global const gpu_material* m, float3 d) {
    const float c = fmin(1.0f, fabs(dot(d, m->p.window.en.xyz)));
    const float r0 = 0.04f;
    return r0 + (1.0f - r0) * pown(1.0f - c, 5);
}

bool interior_window_sample(__global const gpu_material* m, ray r_in, const hit_record* rec,
                            scatter_info* si) {
    const float3 d = normalize(r_in.dir);
    const float F = window_fresnel(m, d);
    si->normal = rec->normal;
    si->diffuse = false;
    si->scattered = make_ray(rec->p, reflect_dir(d, rec->normal));
    si->attenuation = (float3)(F, F, F);
    si->lobe_axis = si->scattered.dir;
    si->lobe_ball = true;
    return true;
}

// material::sample - the virtual call becomes a switch.
bool material_sample(const scene_data* S, int index, ray r_in, const hit_record* rec,
                     scatter_info* si, rng_t* rng) {
    __global const gpu_material* m = &S->materials[index];
    switch (m->type) {
        case MAT_LAMBERTIAN:      return lambertian_sample(S, m, rec, si, rng);
        case MAT_METAL:           return metal_sample(m, r_in, rec, si, rng);
        case MAT_GLOSSY:          return glossy_sample(S, m, r_in, rec, si, rng);
        case MAT_THIN_GLASS:      return thin_glass_sample(m, r_in, rec, si, rng);
        case MAT_LEAF:            return leaf_sample(m, rec, si, rng);
        case MAT_CURTAIN_WALL:    return curtain_wall_sample(m, r_in, rec, si, rng);
        case MAT_INTERIOR_WINDOW: return interior_window_sample(m, r_in, rec, si);
        case MAT_SKYLINE_FACADE:                              // diffuse wall
            si->scattered = diffuse_bounce(rec->p, rec->normal, rng);
            si->attenuation = m->p.skyline.wall.xyz;
            si->diffuse = true;
            si->normal = rec->normal;
            return true;
        case MAT_POSTER_LIGHT:                                // dark diffuse surface
            si->scattered = diffuse_bounce(rec->p, rec->normal, rng);
            si->attenuation = (float3)(0.05f, 0.05f, 0.05f);
            si->diffuse = true;
            si->normal = rec->normal;
            return true;
        case MAT_DIFFUSE_LIGHT:                               // emits, does not scatter
            si->diffuse = false;
            si->normal = rec->normal;
            return false;
    }
    return false;
}


//----------------------------------------------------------------------------------------------
// emitted_ray() of the materials that give off light
//----------------------------------------------------------------------------------------------

float3 curtain_wall_emitted(__global const gpu_material* m, float u, float v) {
    const float pu = u * m->p.curtain_wall.panels_u, pv = v * m->p.curtain_wall.panels_v;
    const float fu = nc_fract(pu), fv = nc_fract(pv);
    if (fu < 0.05f || fu > 0.95f || fv < 0.07f || fv > 0.93f) return (float3)(0.0f);
    const float h = pn_hash2((int)floor(pu) * 19 + 7, (int)floor(pv) * 23 + 4);
    if (h < m->p.curtain_wall.lit)                            // a lit office
        return (float3)(1.1f, 0.8f, 0.5f) * (0.3f + 0.5f * pn_hash2((int)pu + 99, (int)pv));
    return (float3)(0.0f);
}

float3 skyline_emitted(__global const gpu_material* m, float u, float v) {
    const float pu = u * m->p.skyline.cols, pv = v * m->p.skyline.rows;
    const float fu = nc_fract(pu), fv = nc_fract(pv);
    if (fu < 0.25f || fu > 0.8f || fv < 0.3f || fv > 0.8f) return (float3)(0.0f);
    const int seed = m->p.skyline.seed;
    const float h = pn_hash2((int)floor(pu) + 31 * seed, (int)floor(pv) * 7 + seed);
    if (h < m->p.skyline.lit) {
        const float k = pn_hash2((int)pu * 3 + seed, (int)pv + 5);
        return k < 0.8f ? (float3)(1.4f, 1.05f, 0.65f) : (float3)(0.7f, 0.9f, 1.3f);
    }
    return (float3)(0.0f);
}

float3 poster_emitted(__global const gpu_material* m, float u, float v) {
    float3 c = nc_mix(m->p.poster.bottom.xyz, m->p.poster.top.xyz, v);
    const float dx = u - 0.5f, dy = v - 0.58f;
    const float r = sqrt(dx * dx + dy * dy * 0.45f);
    if (r < 0.28f) {                                          // the sun, cut by stripes
        const float band = fmod(v * 22.0f, 1.0f);
        const bool cut = v < 0.58f && band < (0.58f - v) * 1.6f;
        if (!cut) c = nc_mix((float3)(1.0f, 0.85f, 0.3f), (float3)(1.0f, 0.3f, 0.45f), (0.86f - v) * 2.2f);
    }
    if (v < 0.30f) c = nc_mix((float3)(0.05f, 0.02f, 0.12f), (float3)(0.15f, 0.05f, 0.3f), v / 0.30f);   // ground
    if (u < 0.04f || u > 0.96f || v < 0.03f || v > 0.97f) c = (float3)(0.9f, 0.9f, 0.95f);              // frame
    return m->p.poster.intensity * c;
}

// interior_window::lighting: the ceiling lamp (falls off with distance) + a little street light.
float3 window_lighting(__global const gpu_material* m, float3 hp, float k) {
    const float rx0 = m->p.window.rx0, rx1 = m->p.window.rx1, ry1 = m->p.window.ry1;
    const float3 lamp = (float3)(0.5f * (rx0 + rx1), ry1 - 0.1f, m->p.window.depth * 0.55f);
    const float3 dd = hp - lamp;
    const float d2 = dot(dd, dd);
    const float3 street = (float3)(0.10f, 0.07f, 0.08f);
    return street + m->p.window.light.xyz * (m->p.window.intensity * k * 2.2f / (1.0f + 0.6f * d2));
}

// interior_window::room ("interior mapping"): which surface of the imagined room behind the
// glass the ray would hit, and its color there.
float3 window_room(__global const gpu_material* m, float3 p, float3 d) {
    const float3 Q = m->p.window.Q.xyz, eu = m->p.window.eu.xyz, ev = m->p.window.ev.xyz, en = m->p.window.en.xyz;
    const float depth = m->p.window.depth;
    const float rx0 = m->p.window.rx0, rx1 = m->p.window.rx1, ry0 = m->p.window.ry0, ry1 = m->p.window.ry1;
    const float intensity = m->p.window.intensity, blind = m->p.window.blind;
    const int kind = m->p.window.kind, rseed = m->p.window.seed;
    const bool lit = m->p.window.lit != 0;
    const float3 wall = m->p.window.wall.xyz, accent = m->p.window.accent.xyz;

    const float x = dot(p - Q, eu), y = dot(p - Q, ev);
    if (blind > 0.0f && y > blind)                            // curtain just behind the glass
        return m->p.window.curtain.xyz * (lit ? 0.45f * intensity : 0.015f) * (0.8f + 0.2f * sin(x * 9.0f));
    const float dx = dot(d, eu), dy = dot(d, ev), dz = -dot(d, en);
    const float inf = 1e30f;
    const float tx = dx > 1e-9f ? (rx1 - x) / dx : dx < -1e-9f ? (rx0 - x) / dx : inf;
    const float ty = dy > 1e-9f ? (ry1 - y) / dy : dy < -1e-9f ? (ry0 - y) / dy : inf;
    const float tz = depth / fmax(dz, 1e-9f);
    const float t = fmin(tx, fmin(ty, tz));
    const int surf = t == tz ? 0 : (t == tx ? 1 : (dy > 0.0f ? 2 : 3));    // back, side, ceiling, floor
    const float hx = x + t * dx, hy = y + t * dy, hz = t * dz;

    // Furniture plane parallel to the glass (shop counter / bed), in front of the walls.
    const float zf = depth * (kind == 0 ? 0.45f : 0.6f);
    const float ft = zf / fmax(dz, 1e-9f);
    if (ft < t) {
        const float fx = x + ft * dx, fy = y + ft * dy;
        const float top = kind == 0 ? ry0 + 1.0f : ry0 + 0.55f;
        const float fx0 = rx0 + 0.25f * (rx1 - rx0), fx1 = rx1 - 0.2f * (rx1 - rx0);
        if (fy < top && fx > fx0 && fx < fx1) {
            const float3 base = kind == 0 ? (float3)(0.25f, 0.15f, 0.08f) : (float3)(0.92f, 0.9f, 0.86f);
            const float edge = (top - fy) < 0.05f ? 1.6f : 1.0f;
            return base * edge * window_lighting(m, (float3)(fx, fy, zf), 0.75f);
        }
    }

    const float3 hp = (float3)(hx, hy, hz);
    float3 albedo;
    const float cx = 0.5f * (rx0 + rx1);
    if (surf == 0) {                                          // back wall
        albedo = wall;
        if (kind == 0) {
            if (hy > ry0 + 0.35f && hy < ry1 - 0.7f) {        // shelves with goods
                const float sh = (hy - ry0 - 0.35f) / 0.42f;
                const float fs = sh - floor(sh);
                if (fs < 0.08f) albedo = (float3)(0.15f, 0.1f, 0.06f);
                else {
                    const float g = pn_hash2((int)floor(hx / 0.16f) + rseed * 3, (int)floor(sh) + 17);
                    if (g < 0.75f && fs < 0.75f) {
                        const float hu = pn_hash2((int)floor(hx / 0.16f) * 5, (int)floor(sh) + rseed);
                        albedo = hu < 0.3f ? (float3)(0.9f, 0.2f, 0.3f) : hu < 0.5f ? (float3)(0.2f, 0.6f, 0.9f)
                               : hu < 0.7f ? (float3)(0.95f, 0.8f, 0.3f) : hu < 0.85f ? (float3)(0.9f, 0.9f, 0.88f)
                               : (float3)(0.3f, 0.8f, 0.5f);
                    }
                }
            }
        } else {
            if (fabs(hx - cx) < 0.45f && hy > ry0 + 1.25f && hy < ry0 + 1.85f) albedo = accent;   // picture
            if (hy < ry0 + 0.95f && fabs(hx - cx) < 1.0f) albedo = wall * 0.55f;                   // headboard
        }
    } else if (surf == 1) {
        albedo = wall * 0.9f;
        if (kind == 1 && hz > depth * 0.2f && hz < depth * 0.45f && hy > ry0 + 0.9f && hy < ry1 - 0.5f)
            albedo = accent * 0.8f;                           // a door or a wardrobe
    } else if (surf == 2) {
        albedo = (float3)(0.9f, 0.9f, 0.88f);
        const float lx = hx - cx, lz = hz - depth * 0.55f;
        if (lit && lx * lx + lz * lz < 0.06f) return m->p.window.light.xyz * intensity * 4.0f;   // the lamp
    } else {
        albedo = m->p.window.floor_col.xyz;
    }
    // Darker corners (ambient occlusion).
    const float e1 = fmin(fmin(hx - rx0, rx1 - hx), fmin(hy - ry0, ry1 - hy));
    const float e2 = fmin(e1, depth - hz);
    const float ao = 0.55f + 0.45f * pn_smoothstep(0.0f, 0.6f, fmin(e1, e2 + 0.3f));
    return albedo * ao * window_lighting(m, hp, surf == 2 ? 0.4f : 1.0f);
}

// material::emitted_ray - light the surface gives off towards the viewer of ray r_in.
float3 material_emitted(const scene_data* S, int index, ray r_in, const hit_record* rec) {
    __global const gpu_material* m = &S->materials[index];
    switch (m->type) {
        case MAT_GLOSSY:                                      // glossy_emissive (else emit = 0)
        case MAT_DIFFUSE_LIGHT:   return m->emit.xyz;
        case MAT_CURTAIN_WALL:    return curtain_wall_emitted(m, rec->u, rec->v);
        case MAT_SKYLINE_FACADE:  return skyline_emitted(m, rec->u, rec->v);
        case MAT_POSTER_LIGHT:    return poster_emitted(m, rec->u, rec->v);
        case MAT_INTERIOR_WINDOW: {
            const float3 d = normalize(r_in.dir);
            if (dot(d, m->p.window.en.xyz) >= 0.0f) return (float3)(0.0f);   // seen from behind
            return (1.0f - window_fresnel(m, d)) * window_room(m, rec->p, d);
        }
    }
    return (float3)(0.0f);
}
