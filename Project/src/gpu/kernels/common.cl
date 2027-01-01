//==============================================================================================
// GPU CODE 1/6: COMMON PARTS - scene data, random numbers, rays, hit records.
//
// The GPU code is OpenCL C (C99 with vector types). The host program (opencl_render.cc) joins
// gpu_types.h and the six kernel files into one source text, in this order:
//   gpu_types.h, common.cl, geometry.cl, textures.cl, materials.cl, sky_lights.cl,
//   path_tracer.cl
// and the OpenCL driver compiles it for the GPU when the program starts.
//
// Every function here has a twin in the CPU code with the same name and the same steps (see
// the comments). Differences that the GPU forces:
//   - float instead of double (the GPU has no double): all constants end in f;
//   - float3, the vector type OpenCL has built in, instead of the class vec3
//     (+, -, *, dot, cross, length, normalize work on it directly);
//   - indices into arrays instead of pointers, a switch instead of virtual functions;
//   - no recursion and no dynamic memory (OpenCL C has neither).
//==============================================================================================

#define PI 3.1415926535897932385f


// All data of the scene the kernel reads: read-only and shared by all threads. On the CPU this
// is `const hittable& world` plus `const scene_lighting& L`. The arrays are in global memory
// (the GPU's main memory), the small parameter block in constant memory.
typedef struct {
    __global const gpu_bvh_node*  nodes;
    __global const gpu_primitive* prims;
    __global const gpu_material*  materials;
    __global const gpu_texture*   textures;
    __global const gpu_tube*      tubes;
    __global const float*         light_cdf;
    __global const float*         light_pglob;
    __global const int*           grid_idx;
    __global const float*         grid_cdf;
    __constant gpu_params*        P;
} scene_data;


//----------------------------------------------------------------------------------------------
// Random numbers (CPU: rtw_generator() / random_double() in rtweekend.h)
//
// Every thread has its own tiny generator, PCG (a permuted congruential generator, 4 bytes of
// state). The CPU's std::mt19937 needs 2.5 KB per thread, far too much for hundreds of
// thousands of GPU threads. The seed is a hash of (image seed, pixel, sample), so every pixel
// and every sample get their own sequence and the image is the same on every run.
//----------------------------------------------------------------------------------------------

typedef struct { uint state; } rng_t;

// Mixes the bits of z (the same finalizer the CPU uses for its row seeds, camera.h).
uint hash_u32(uint z) {
    z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13)) * 0xC2B2AE35u;
    return z ^ (z >> 16);
}

rng_t rng_for_sample(uint seed, uint pixel, uint sample) {
    rng_t g;
    g.state = hash_u32(hash_u32(seed * 0x9E3779B9u + pixel + 1u) ^ (sample * 0x68E31DA4u + 0x1B873593u));
    return g;
}

uint rng_next(rng_t* g) {
    g->state = g->state * 747796405u + 2891336453u;
    uint s = g->state;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

// Random float in [0, 1) (24 random bits, all a float can hold).
float random_float(rng_t* g) {
    return (float)(rng_next(g) >> 8) * (1.0f / 16777216.0f);
}

float random_range(rng_t* g, float lo, float hi) {
    return lo + (hi - lo) * random_float(g);
}


//----------------------------------------------------------------------------------------------
// Vectors (CPU: vec3.h)
//----------------------------------------------------------------------------------------------

float luminance(float3 c) {                                   // pt_luminance
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

bool near_zero(float3 v) {
    const float s = 1e-8f;
    return fabs(v.x) < s && fabs(v.y) < s && fabs(v.z) < s;
}

float3 reflect_dir(float3 v, float3 n) {                       // reflect
    return v - 2.0f * dot(v, n) * n;
}

// Random unit vector (rejection sampling, as on the CPU).
float3 random_unit_vector(rng_t* g) {
    while (true) {
        float x = random_range(g, -1.0f, 1.0f);
        float y = random_range(g, -1.0f, 1.0f);
        float z = random_range(g, -1.0f, 1.0f);
        float3 p = (float3)(x, y, z);
        float lensq = dot(p, p);
        if (1e-30f < lensq && lensq <= 1.0f) return p / sqrt(lensq);
    }
}

// Random point inside the unit ball (material.h).
float3 random_in_unit_ball(rng_t* g) {
    while (true) {
        float x = random_range(g, -1.0f, 1.0f);
        float y = random_range(g, -1.0f, 1.0f);
        float z = random_range(g, -1.0f, 1.0f);
        float3 p = (float3)(x, y, z);
        if (dot(p, p) < 1.0f) return p;
    }
}

// Random point inside the unit disk (x, y), for the lens of the camera.
float2 random_in_unit_disk(rng_t* g) {
    while (true) {
        float x = random_range(g, -1.0f, 1.0f);
        float y = random_range(g, -1.0f, 1.0f);
        if (x * x + y * y < 1.0f) return (float2)(x, y);
    }
}


//----------------------------------------------------------------------------------------------
// Rays and hit records (CPU: ray.h, hittable.h)
//----------------------------------------------------------------------------------------------

typedef struct {
    float3 orig;
    float3 dir;      // not necessarily of length 1, as on the CPU
} ray;

ray make_ray(float3 origin, float3 direction) {
    ray r;
    r.orig = origin;
    r.dir = direction;
    return r;
}

float3 ray_at(ray r, float t) { return r.orig + t * r.dir; }

typedef struct {
    float3 p;            // hit point
    float3 normal;       // against the ray (front_face tells which side was hit)
    int    mat;          // index into the material array (CPU: const material*)
    float  t, u, v;
    bool   front_face;
} hit_record;

void set_face_normal(hit_record* rec, ray r, float3 outward_normal) {
    rec->front_face = dot(r.dir, outward_normal) < 0.0f;
    rec->normal = rec->front_face ? outward_normal : -outward_normal;
}
