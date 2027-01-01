//==============================================================================================
// GPU CODE 3/6: PROCEDURAL NOISE, TEXTURES AND BUMP MAPS
//
// CPU twins: proc_noise.h (namespace pnoise -> prefix pn_), texture.h (solid_color) and the
// textures and bump maps of neon_coast/nc_materials.h.
//
// All textures of the neon coast are computed from the position (no image files), with an
// integer hash instead of a random generator, so the GPU gets the same patterns as the CPU.
// OpenCL already has functions called smoothstep, mix and fract, with slightly different
// rules; the CPU versions are therefore copied here under the names pn_smoothstep, nc_mix and
// nc_fract.
//==============================================================================================

// pnoise::hash2 / hash3: integer hash of the grid point, a value in [0, 1].
float pn_hash2(int x, int y) {
    uint h = (uint)x * 374761393u + (uint)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xffffffu) / 16777215.0f;
}

float pn_hash3(int x, int y, int z) {
    uint h = (uint)x * 374761393u + (uint)y * 668265263u + (uint)z * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xffffffu) / 16777215.0f;
}

float pn_smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// pnoise::smoothstep (also works with a > b, unlike OpenCL's smoothstep).
float pn_smoothstep(float a, float b, float x) {
    float t = (x - a) / (b - a);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

float pn_noise2(float x, float y) {
    const float fxi = floor(x), fyi = floor(y);
    const int xi = (int)fxi, yi = (int)fyi;
    const float fx = pn_smooth(x - fxi), fy = pn_smooth(y - fyi);
    const float a = pn_hash2(xi, yi),     b = pn_hash2(xi + 1, yi);
    const float c = pn_hash2(xi, yi + 1), d = pn_hash2(xi + 1, yi + 1);
    const float ab = a + (b - a) * fx, cd = c + (d - c) * fx;
    return ab + (cd - ab) * fy;
}

float pn_noise3(float x, float y, float z) {
    const float fxi = floor(x), fyi = floor(y), fzi = floor(z);
    const int xi = (int)fxi, yi = (int)fyi, zi = (int)fzi;
    const float fx = pn_smooth(x - fxi), fy = pn_smooth(y - fyi), fz = pn_smooth(z - fzi);
    float v[2];
    for (int k = 0; k < 2; k++) {
        const float a = pn_hash3(xi, yi, zi + k),     b = pn_hash3(xi + 1, yi, zi + k);
        const float c = pn_hash3(xi, yi + 1, zi + k), d = pn_hash3(xi + 1, yi + 1, zi + k);
        const float ab = a + (b - a) * fx, cd = c + (d - c) * fx;
        v[k] = ab + (cd - ab) * fy;
    }
    return v[0] + (v[1] - v[0]) * fz;
}

float pn_fbm2(float x, float y, int octaves) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    for (int i = 0; i < octaves; i++) {
        sum += amp * pn_noise2(x, y);
        norm += amp;
        x = x * 2.03f + 17.1f; y = y * 2.03f - 9.3f;
        amp *= 0.5f;
    }
    return sum / norm;
}

float pn_fbm3(float x, float y, float z, int octaves) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    for (int i = 0; i < octaves; i++) {
        sum += amp * pn_noise3(x, y, z);
        norm += amp;
        x = x * 2.03f + 17.1f; y = y * 2.03f - 9.3f; z = z * 2.03f + 5.7f;
        amp *= 0.5f;
    }
    return sum / norm;
}

float  nc_fract(float x) { return x - floor(x); }
float3 nc_mix(float3 a, float3 b, float t) { return (1.0f - t) * a + t * b; }


//----------------------------------------------------------------------------------------------
// Textures (neon_coast/nc_materials.h)
//----------------------------------------------------------------------------------------------

// nc::puddle: rain puddles on the asphalt (shared by its color, coat and roughness).
float puddle(float3 p) {
    const float n = pn_fbm2(p.x * 0.22f + 3.1f, p.z * 0.16f - 7.7f, 5);
    const float edge = pn_smoothstep(3.0f, 6.8f, fabs(p.x));   // more water near the curbs
    return pn_smoothstep(0.53f - 0.10f * edge, 0.60f - 0.10f * edge, n);
}

float3 asphalt_color(__global const gpu_texture* t, float3 p) {
    const float x = p.x, z = p.z;
    const float g = 0.052f + 0.030f * pn_fbm2(x * 0.6f, z * 0.6f, 4)
                           + 0.018f * pn_noise2(x * 9.0f, z * 9.0f);
    float3 c = (float3)(g, g, g * 1.04f);
    const float wear = 0.70f + 0.30f * pn_fbm2(x * 3.0f + 40.0f, z * 3.0f, 3);

    const bool on_main = fabs(x) < t->p.asphalt.road_half;
    const float cross_half = t->p.asphalt.cross_half;
    const float cross_z[4] = {t->p.asphalt.cross_z.x, t->p.asphalt.cross_z.y,
                              t->p.asphalt.cross_z.z, t->p.asphalt.cross_z.w};
    bool in_cross = false;
    float cz = 0.0f;
    for (int i = 0; i < t->p.asphalt.n_cross; i++)
        if (fabs(z - cross_z[i]) < cross_half) { in_cross = true; cz = cross_z[i]; }

    if (on_main && !in_cross) {
        if (fabs(fabs(x) - 0.17f) < 0.06f) c = nc_mix(c, (float3)(0.72f, 0.50f, 0.06f), wear);  // yellow center line
        if (fabs(fabs(x) - 3.5f) < 0.07f && nc_fract(z / 12.0f) < 0.3f)
            c = nc_mix(c, (float3)(0.62f, 0.62f, 0.60f), wear);                                // lane dashes
        if (fabs(fabs(x) - 6.55f) < 0.08f) c = nc_mix(c, (float3)(0.60f, 0.60f, 0.58f), wear);  // edge lines
    }
    if (on_main && in_cross) {                                                                // crosswalks
        const float dz = fabs(z - cz);
        if (dz > cross_half - 4.0f && dz < cross_half - 0.8f && nc_fract(x / 1.2f) < 0.55f)
            c = nc_mix(c, (float3)(0.66f, 0.66f, 0.64f), wear);
    }
    return c * (1.0f - 0.45f * puddle(p));                    // wet asphalt is darker
}

float3 sidewalk_color(float3 p) {
    const float x = p.x, z = p.z;
    const float n = pn_fbm2(x * 1.3f, z * 1.3f, 4);
    float3 c = (float3)(0.50f, 0.47f, 0.43f) * (0.82f + 0.25f * n);
    const float fx = nc_fract(x / 1.5f), fz = nc_fract(z / 1.5f);
    if (fx < 0.015f || fx > 0.985f || fz < 0.015f || fz > 0.985f) c = c * 0.55f;
    const float t = pn_hash2((int)floor(x / 1.5f), (int)floor(z / 1.5f));
    return c * (0.92f + 0.12f * t);
}

float3 terrazzo_color(float3 p) {
    const int ix = (int)floor(p.x / 0.8f), iz = (int)floor(p.z / 0.8f);
    const bool dark = ((ix + iz) & 1) != 0;
    const float n = pn_noise2(p.x * 25.0f, p.z * 25.0f);
    const float3 c = dark ? (float3)(0.08f, 0.07f, 0.08f) : (float3)(0.78f, 0.74f, 0.70f);
    return c * (0.9f + 0.15f * n);
}

float3 sand_color(float shore, float3 p) {
    const float x = p.x, z = p.z;
    const float n = pn_fbm2(x * 0.9f, z * 0.9f, 5);
    const float ripple = 0.5f + 0.5f * sin(x * 3.0f + 2.0f * pn_noise2(x * 0.5f, z * 0.5f) + z * 0.4f);
    const float3 c = (float3)(0.80f, 0.66f, 0.48f) * (0.82f + 0.22f * n + 0.05f * ripple);
    const float wet = pn_smoothstep(shore - 9.0f, shore - 1.0f, x);
    return c * (1.0f - 0.5f * wet);
}

float3 sea_color(float shore, float3 p) {
    const float d = p.x - shore + 2.0f * (pn_fbm2(p.z * 0.05f, 1.3f, 3) - 0.5f);
    const float shallow = exp(-fmax(0.0f, d) / 18.0f);
    const float3 c = nc_mix((float3)(0.004f, 0.022f, 0.035f), (float3)(0.05f, 0.22f, 0.20f), shallow);
    const float band = 1.0f - pn_smoothstep(0.0f, 2.5f + 2.0f * pn_noise2(p.z * 0.3f, 7.0f), d);
    const float froth = pn_smoothstep(0.42f, 0.62f, pn_fbm2(p.x * 1.5f, p.z * 1.5f, 4));
    float foam = band * froth;
    const float e = (d - 9.0f - 3.0f * pn_noise2(p.z * 0.12f, 3.0f)) / 1.2f;
    const float band2 = exp(-e * e);
    foam = fmax(foam, 0.6f * band2 * froth);
    return nc_mix(c, (float3)(0.75f, 0.75f, 0.72f), foam);
}

float3 stucco_color(float3 base, float3 p) {
    const float n = pn_fbm3(p.x * 0.9f, p.y * 0.9f, p.z * 0.9f, 4);
    const float streak = pn_noise2(p.x * 0.3f + p.z * 0.3f, p.y * 0.08f);
    return base * (0.86f + 0.16f * n - 0.05f * streak);
}

float3 trunk_color(float3 base, float rings, float u, float v) {
    const float f = nc_fract(v * rings + 0.3f * pn_noise2(u * 6.0f, v * 20.0f));
    const float ring = 0.70f + 0.30f * pn_smoothstep(0.0f, 0.25f, f) * pn_smoothstep(1.0f, 0.6f, f);
    const float n = pn_fbm2(u * 12.0f, v * 60.0f, 3);
    return base * ring * (0.85f + 0.25f * n);
}

// texture::value(u, v, p): the virtual call becomes a switch on the texture type.
float3 texture_value(const scene_data* S, int index, float u, float v, float3 p) {
    __global const gpu_texture* t = &S->textures[index];
    switch (t->type) {
        case TEX_SOLID:             return t->p.solid.color.xyz;
        case TEX_ASPHALT_COLOR:     return asphalt_color(t, p);
        case TEX_ASPHALT_COAT: {
            const float damp = t->p.asphalt_coat.damp;
            const float w = damp + (1.0f - damp) * puddle(p);
            return (float3)(w, w, w);
        }
        case TEX_ASPHALT_ROUGHNESS: {
            const float r = 1.0f - 0.93f * puddle(p);
            return (float3)(r, r, r);
        }
        case TEX_SIDEWALK:          return sidewalk_color(p);
        case TEX_TERRAZZO:          return terrazzo_color(p);
        case TEX_SAND_COLOR:        return sand_color(t->p.sand.shore_x, p);
        case TEX_SAND_COAT: {
            const float shore = t->p.sand.shore_x;
            const float wet = pn_smoothstep(shore - 9.0f, shore - 1.0f, p.x);
            const float w = 0.03f + 0.95f * wet;
            return (float3)(w, w, w);
        }
        case TEX_SEA_COLOR:         return sea_color(t->p.sand.shore_x, p);
        case TEX_STUCCO:            return stucco_color(t->p.stucco.base.xyz, p);
        case TEX_STRIPES:
            return ((int)floor(u * t->p.stripes.count) & 1) ? t->p.stripes.a.xyz : t->p.stripes.b.xyz;
        case TEX_TRUNK:             return trunk_color(t->p.trunk.base.xyz, t->p.trunk.rings, u, v);
    }
    return (float3)(1.0f, 0.0f, 1.0f);                        // unknown type: magenta
}


//----------------------------------------------------------------------------------------------
// Bump maps (nc::asphalt_bump, nc::sea_waves): a perturbed shading normal.
//----------------------------------------------------------------------------------------------

// Slope of fbm2 noise at frequency f (finite differences), added to (sx, sz).
void bump_slope(float3 p, float f, float amp, float ox, float oz, int octaves, float* sx, float* sz) {
    const float e = 0.25f;                                    // step in noise units
    const float x = p.x * f + ox, z = p.z * f + oz;
    const float h0 = pn_fbm2(x, z, octaves);
    *sx += amp * (pn_fbm2(x + e, z, octaves) - h0) / e;
    *sz += amp * (pn_fbm2(x, z + e, octaves) - h0) / e;
}

float3 asphalt_bump(float coarse, float fine, float3 p, float3 n) {
    if (n.y < 0.9f) return n;
    const float dry = 1.0f - puddle(p);                       // the water in puddles is flat
    if (dry <= 0.0f) return n;
    float sx = 0.0f, sz = 0.0f;
    bump_slope(p, 0.6f, coarse * dry, 11.0f, 5.0f, 3, &sx, &sz);
    bump_slope(p, 28.0f, fine * dry, -3.0f, 8.0f, 2, &sx, &sz);
    return normalize((float3)(-sx, 1.0f, -sz));
}

float3 sea_waves(float3 p, float3 n) {
    if (n.y <= 0.0f) return n;
    const float dirs[7][2] = {
        {0.96f, 0.28f}, {0.80f, -0.60f}, {0.30f, 0.95f}, {-0.55f, 0.83f},
        {0.99f, -0.10f}, {0.62f, 0.78f}, {-0.20f, -0.98f}};
    const float wl[7]  = {9.0f, 5.3f, 3.1f, 2.2f, 1.3f, 0.8f, 0.55f};            // wavelengths (m)
    const float amp[7] = {0.050f, 0.030f, 0.018f, 0.011f, 0.006f, 0.0035f, 0.002f};
    float sx = 0.0f, sz = 0.0f;
    for (int i = 0; i < 7; i++) {
        const float k = 2.0f * PI / wl[i];
        const float ph = k * (dirs[i][0] * p.x + dirs[i][1] * p.z) + 1.7f * (float)i;
        const float s = amp[i] * k * cos(ph);
        sx += s * dirs[i][0];
        sz += s * dirs[i][1];
    }
    const float e = 0.05f, f = 1.7f;                          // fine ripples from noise
    const float h0 = pn_fbm2(p.x * f, p.z * f, 3);
    const float hx = pn_fbm2((p.x + e) * f, p.z * f, 3);
    const float hz = pn_fbm2(p.x * f, (p.z + e) * f, 3);
    sx += 0.06f * (hx - h0) / e;
    sz += 0.06f * (hz - h0) / e;
    return normalize((float3)(-sx, 1.0f, -sz));
}
