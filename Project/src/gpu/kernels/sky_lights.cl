//==============================================================================================
// GPU CODE 5/6: SKY, SUN AND THE CHOICE OF A NEON TUBE
//
// CPU twins: sky.h (sunset_sky) and lights.h (tube_light_list::pick_at and pick).
//==============================================================================================

//----------------------------------------------------------------------------------------------
// Sunset sky (sky.h)
//----------------------------------------------------------------------------------------------

// sunset_sky::gradient: warm horizon -> violet zenith, warmer towards the sun, halo around it.
float3 sky_gradient(__constant gpu_sky* k, float3 d) {
    const float3 sun_dir = k->sun_dir.xyz;
    const float e = d.y;
    const float cos_g = dot(d, sun_dir);
    const float sunward = pown(0.5f * (1.0f + cos_g), 3);         // 1 at the sun, 0 opposite
    const float3 dh = (float3)(d.x, 0.0f, d.z), sh = (float3)(sun_dir.x, 0.0f, sun_dir.z);
    const float hl = length(dh) * length(sh);
    const float az_close = hl > 0.0f ? 0.5f * (1.0f + dot(dh, sh) / hl) : 0.5f;
    const float band = pown(az_close, 4);

    if (e < 0.0f) {                                           // below the horizon
        const float3 h = nc_mix(k->horizon_away.xyz, k->horizon_sun.xyz, band);
        return nc_mix(h, k->below.xyz, pn_smoothstep(0.0f, 0.08f, -e));
    }
    const float3 horizon = nc_mix(k->horizon_away.xyz, k->horizon_sun.xyz, band);
    float3 c = nc_mix(horizon, k->upper.xyz, pn_smoothstep(0.0f, 0.22f + 0.12f * band, e));
    c = nc_mix(c, k->zenith.xyz, pn_smoothstep(0.15f, 0.85f, e));

    const float g = acos(fmin(1.0f, fmax(-1.0f, cos_g)));     // halo: core and soft glow
    c += k->halo_strength * k->sun_color.xyz * (0.9f * exp(-g / 0.035f) + 0.22f * exp(-g / 0.22f));
    c += 0.15f * sunward * k->horizon_sun.xyz * exp(-e / 0.08f);
    return c;
}

// sunset_sky::cloud: a layer of thin clouds (noise on a plane high above), lit from below.
float3 sky_cloud(__constant gpu_sky* k, float3 d, float* alpha) {
    const float t = k->cloud_height / d.y;                    // where the ray meets the plane (km)
    const float x = d.x * t / 1000.0f, z = d.z * t / 1000.0f;
    const float n  = pn_fbm2(x * 0.55f + 3.7f, z * 0.18f - 1.3f, 6);
    const float n2 = pn_fbm2(x * 2.2f - 11.0f, z * 0.9f + 4.0f, 4);
    const float amount = k->cloud_amount;
    const float dens = pn_smoothstep(1.0f - amount, 1.05f - amount * 0.55f, 0.75f * n + 0.25f * n2);
    const float fade = pn_smoothstep(0.004f, 0.10f, d.y);    // far clouds fade into the haze
    *alpha = 0.85f * dens * fade;

    const float cos_g = dot(d, k->sun_dir.xyz);
    const float sunward = pown(0.5f * (1.0f + cos_g), 6);
    const float low = 1.0f - pn_smoothstep(0.02f, 0.35f, d.y);
    const float3 dark = (float3)(0.16f, 0.08f, 0.20f);
    const float3 pink = (float3)(1.20f, 0.42f, 0.52f);
    const float3 gold = (float3)(3.20f, 1.45f, 0.45f);
    float3 c = nc_mix(dark, pink, 0.35f + 0.65f * low);
    c = nc_mix(c, gold, fmin(1.0f, sunward * 1.6f));
    c += (1.0f - dens) * 0.8f * sunward * gold;               // golden lining
    return c * k->cloud_tint.xyz;
}

// sunset_sky::radiance: light arriving from unit direction d (with or without the sun disk).
float3 sky_radiance(__constant gpu_sky* k, float3 d, bool with_sun, float sun_blur) {
    float3 c = sky_gradient(k, d);
    if (k->cloud_amount > 0.0f && d.y > 0.004f) {
        float alpha;
        const float3 cc = sky_cloud(k, d, &alpha);
        c = (1.0f - alpha) * c + alpha * cc;
    }
    if (with_sun) {
        const float cos_g = dot(d, k->sun_dir.xyz);
        if (sun_blur <= k->sun_radius) {
            const float cos_r = k->cos_sun_radius;
            if (cos_g > cos_r) {                              // limb darkening
                const float one_minus_cos_r = k->solid_angle / (2.0f * PI);   // exact (host, double)
                const float x = sqrt(fmax(0.0f, 1.0f - (1.0f - cos_g) / one_minus_cos_r));
                c += k->sun_disk_radiance.xyz * (0.55f + 0.45f * x);
            }
        } else {                                              // blurred sun, same power
            const float cos_b = cos(sun_blur);
            const float hb = sin(0.5f * sun_blur);
            const float one_minus_cos_b = 2.0f * hb * hb;     // = 1 - cos_b, accurate in float
            if (cos_g > cos_b)
                c += k->sun_disk_radiance.xyz * (k->solid_angle / (2.0f * PI * one_minus_cos_b));
        }
    }
    return k->sky_scale * c;
}

// sunset_sky::haze_color: the horizon color in direction d, slightly dimmer.
float3 sky_haze_color(__constant gpu_sky* k, float3 d) {
    const float3 h = normalize((float3)(d.x, 0.03f, d.z));
    return 0.85f * k->sky_scale * sky_gradient(k, h);
}

// sunset_sky::sample_sun: random direction inside the sun disk (uniform over its solid angle).
// In float, 1 - cos(0.012) has only a few correct digits, so the host gives it exactly (as
// solid_angle / 2 pi) and s = sqrt(1 - z^2) is computed as sqrt((1 - z)(1 + z)).
float3 sky_sample_sun(__constant gpu_sky* k, rng_t* rng) {
    const float3 sun_dir = k->sun_dir.xyz;
    const float one_minus_z = random_float(rng) * (k->solid_angle / (2.0f * PI));
    const float z = 1.0f - one_minus_z;
    const float phi = 2.0f * PI * random_float(rng);
    const float s = sqrt(fmax(0.0f, one_minus_z * (2.0f - one_minus_z)));
    const float3 helper = fabs(sun_dir.y) < 0.9f ? (float3)(0.0f, 1.0f, 0.0f) : (float3)(1.0f, 0.0f, 0.0f);
    const float3 e1 = normalize(cross(helper, sun_dir)), e2 = cross(sun_dir, e1);
    return s * cos(phi) * e1 + s * sin(phi) * e2 + z * sun_dir;
}


//----------------------------------------------------------------------------------------------
// Choosing a neon tube (lights.h): from the table of the light grid cell the point is in, or
// from the global table (probability proportional to the power of the tube).
//----------------------------------------------------------------------------------------------

// std::upper_bound: the first index i with a[i] > value (n if there is none).
int upper_bound_float(__global const float* a, int n, float value) {
    int lo = 0, hi = n;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (a[mid] > value) hi = mid; else lo = mid + 1;
    }
    return lo;
}

// std::lower_bound: the first index i with a[i] >= value (n if there is none).
int lower_bound_int(__global const int* a, int n, int value) {
    int lo = 0, hi = n;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (a[mid] >= value) hi = mid; else lo = mid + 1;
    }
    return lo;
}

// tube_light_list::pick: a tube with probability power / total.
int pick_light_global(const scene_data* S, float xi, float* prob) {
    const int n = S->P->n_tubes;
    int i = upper_bound_float(S->light_cdf, n, xi * S->P->light_total);
    if (i >= n) i = n - 1;
    *prob = S->light_pglob[i];
    return i;
}

// tube_light_list::pick_at: a candidate for shading point p, and the probability it had.
int pick_light_at(const scene_data* S, float3 p, float xi, float* prob) {
    __constant gpu_params* P = S->P;
    if (P->grid_K == 0) return pick_light_global(S, xi, prob);
    const int ix = (int)floor((p.x - P->grid_x0) / P->grid_cell);
    const int iz = (int)floor((p.z - P->grid_z0) / P->grid_cell);
    if (ix < 0 || iz < 0 || ix >= P->grid_nx || iz >= P->grid_nz) return pick_light_global(S, xi, prob);
    const int layer = p.y < P->grid_y_split ? 0 : 1;
    const int K = P->grid_K;
    const int base = ((layer * P->grid_nz + iz) * P->grid_nx + ix) * K;
    __global const float* c = &S->grid_cdf[base];
    __global const int* idx = &S->grid_idx[base];

    int k;
    float p_cell;
    if (xi < P->cell_share) {                                 // from the table of the cell
        int j = upper_bound_float(c, K, xi / P->cell_share);
        if (j >= K) j = K - 1;
        // The clamp changes nothing for correct data (the host checks every index, check_indices
        // in gpu_export.h). Without it Apple's OpenCL on the M5 now and then read light_pglob[k]
        // of a different k (k comes straight from the read idx[j]), so the image differed a
        // little from run to run. See the report, chapter on the GPU version.
        k = clamp(idx[j], 0, P->n_tubes - 1);
        p_cell = c[j] - (j == 0 ? 0.0f : c[j - 1]);
    } else {                                                  // from the global table
        float pg;
        k = pick_light_global(S, (xi - P->cell_share) / (1.0f - P->cell_share), &pg);
        const int j = lower_bound_int(idx, K, k);
        p_cell = (j < K && idx[j] == k) ? c[j] - (j == 0 ? 0.0f : c[j - 1]) : 0.0f;
    }
    float pr = P->cell_share * p_cell + (1.0f - P->cell_share) * S->light_pglob[k];
    if (pr <= 0.0f) pr = 1e-12f;
    *prob = pr;
    return k;
}
