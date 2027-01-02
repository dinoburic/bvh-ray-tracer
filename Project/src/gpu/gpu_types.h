#ifndef GPU_TYPES_H
#define GPU_TYPES_H
//==============================================================================================
// GPU DATA: the flat structures of the naive GPU renderer (Checkpoint 6).
//
// This file is compiled TWICE: by the C++ compiler (the host program fills these structures,
// gpu_export.h) and by the OpenCL compiler (the kernels read them, kernels/*.cl). Both sides
// therefore see exactly the same memory layout, which is what makes it possible to copy the
// arrays to the GPU byte by byte.
//
// Why flat structures? On the CPU the scene is a tree of C++ objects connected by pointers
// (shared_ptr) with virtual functions (hittable::hit, material::sample, texture::value). A GPU
// kernel can use neither: it receives a few large arrays of plain numbers. So
//   - every object becomes one element of an array (gpu_primitive, gpu_material, ...);
//   - a pointer becomes an index into an array (material, texture, BVH child);
//   - a virtual function becomes a `type` field and a switch in the kernel.
//
// Rules that keep the layout the same on both sides:
//   - vectors are float4 (16 bytes; the 4th component is unused or holds one extra number);
//   - inside every structure the float4 members come first and the scalars after them;
//   - the GPU has no double, so all numbers are float (the CPU renderer uses double);
//   - at start-up the host compares sizeof() of every structure with the GPU's (kernel
//     struct_sizes), so a mismatch stops the program instead of producing garbage.
//
// A union holds the parameters of a material (or texture): the same bytes are read as the
// parameters of whatever `type` says, like the fields of the different C++ classes.
//==============================================================================================

#if !defined(__OPENCL_VERSION__) && !defined(__CUDACC__)
// Host (C++): the 16-byte vector type that OpenCL and CUDA have built in.
struct alignas(16) float4 { float x, y, z, w; };
#endif


//----------------------------------------------------------------------------------------------
// Geometry: primitives and the BVH (the same tree as bvh.h on the CPU)
//----------------------------------------------------------------------------------------------

enum { PRIM_TRIANGLE = 0, PRIM_SPHERE = 1, PRIM_QUAD = 2, PRIM_CAPSULE = 3 };
enum { PRIM_SMOOTH = 1, PRIM_HAS_UV = 2 };                  // bits of gpu_primitive.flags

// One primitive of any type. The fields mean (the same names as the private members of the
// C++ classes triangle.h, sphere.h, quad.h, capsule.h):
//   TRIANGLE  a = vertex a, b = e1 (b - a), c = e2 (c - a), n0/n1/n2 = vertex normals,
//             uv01 = (u, v) of vertices a and b, uv2.xy = (u, v) of vertex c,
//             extra = geometric normal
//   SPHERE    a.xyz = center, a.w = radius
//   QUAD      a = Q, b = u, c = v, n0 = w (= n / n.n), extra.xyz = normal, extra.w = D
//   CAPSULE   a.xyz = end a, a.w = radius, b.xyz = end b, c.xyz = b - a, c.w = (b-a).(b-a)
typedef struct {
    float4 a, b, c;
    float4 n0, n1, n2;
    float4 uv01, uv2;
    float4 extra;
    int    type;       // PRIM_...
    int    material;   // index into the material array
    int    flags;      // PRIM_SMOOTH | PRIM_HAS_UV (triangles)
    int    pad;
} gpu_primitive;

// One node of the binary BVH. A child reference >= 0 is the index of another node, a
// reference < 0 is a primitive: index = -1 - reference. A leaf of bvh.h with one object has
// left == right (the same primitive twice); the kernel then tests it once.
typedef struct {
    float4 box_min;    // xyz (w unused)
    float4 box_max;
    int    left, right;
    int    pad0, pad1;
} gpu_bvh_node;


//----------------------------------------------------------------------------------------------
// Materials and textures (material.h, texture.h, neon_coast/nc_materials.h, nc_props.h)
//----------------------------------------------------------------------------------------------

enum {
    MAT_LAMBERTIAN = 0,      // lambertian
    MAT_METAL,               // metal
    MAT_GLOSSY,              // glossy and glossy_emissive (emit != 0)
    MAT_THIN_GLASS,          // nc::thin_glass
    MAT_LEAF,                // nc::leaf
    MAT_CURTAIN_WALL,        // nc::curtain_wall
    MAT_SKYLINE_FACADE,      // nc::skyline_facade
    MAT_INTERIOR_WINDOW,     // nc::interior_window
    MAT_POSTER_LIGHT,        // nc::poster_light
    MAT_DIFFUSE_LIGHT        // diffuse_light and neon_light (sampled_light = 1)
};

enum { BUMP_NONE = 0, BUMP_ASPHALT = 1, BUMP_SEA = 2 };     // glossy.bump

typedef struct {
    int    type;            // MAT_...
    int    sampled_light;   // 1: a neon tube whose light the path tracer samples directly
    int    pad0, pad1;
    float4 emit;            // constant emitted light (diffuse_light, glossy_emissive), else 0
    union {
        struct { int albedo_tex; } lambertian;
        struct { float4 albedo; float fuzz; } metal;
        struct {
            float4 coat_color;
            int    albedo_tex, roughness_tex, coat_tex;   // texture indices, -1 = none
            int    bump;                                  // BUMP_...
            float  roughness, coat, ior;
            int    ggx;                                   // 1: GGX micro-facet normals
            float  bump_coarse, bump_fine;                // strengths of the asphalt bump
        } glossy;
        struct { float4 tint; float ior; } thin_glass;
        struct { float4 front, through; float transmit; } leaf;
        struct { float4 tint; float panels_u, panels_v, lit; } curtain_wall;
        struct { float4 wall; float cols, rows, lit; int seed; } skyline;
        struct { float4 top, bottom; float intensity; } poster;
        struct {
            float4 Q, eu, ev, en;
            float4 light, wall, floor_col, accent, curtain;
            float  W, H, depth, rx0, rx1, ry0, ry1, intensity, blind;
            int    kind, seed, lit;
        } window;
    } p;
} gpu_material;

enum {
    TEX_SOLID = 0,           // solid_color
    TEX_ASPHALT_COLOR,       // nc::asphalt_color
    TEX_ASPHALT_COAT,        // nc::asphalt_coat
    TEX_ASPHALT_ROUGHNESS,   // nc::asphalt_roughness
    TEX_SIDEWALK,            // nc::sidewalk_color
    TEX_TERRAZZO,            // nc::terrazzo_color
    TEX_SAND_COLOR,          // nc::sand_color
    TEX_SAND_COAT,           // nc::sand_coat
    TEX_SEA_COLOR,           // nc::sea_color
    TEX_STUCCO,              // nc::stucco
    TEX_STRIPES,             // nc::stripes
    TEX_TRUNK                // nc::trunk_texture
};

typedef struct {
    int type;               // TEX_...
    int pad0, pad1, pad2;
    union {
        struct { float4 color; } solid;
        struct { float4 cross_z; int n_cross; float cross_half, road_half; } asphalt;  // <= 4 cross streets
        struct { float damp; } asphalt_coat;
        struct { float shore_x; } sand;          // sand_color, sand_coat and sea_color
        struct { float4 base; } stucco;
        struct { float4 a, b; float count; } stripes;
        struct { float4 base; float rings; } trunk;
    } p;
} gpu_texture;


//----------------------------------------------------------------------------------------------
// Lights and sky (lights.h, sky.h)
//----------------------------------------------------------------------------------------------

// One piece of a neon tube (tube_light in lights.h).
typedef struct {
    float4 a;           // xyz = end a, w = radius
    float4 b;           // xyz = end b, w = cap_area
    float4 radiance;
} gpu_tube;

// The sunset sky. The derived values at the end are computed on the host in double precision
// (1 - cos(0.012) has only a few correct digits in float).
typedef struct {
    float4 sun_dir, sun_color, zenith, upper, horizon_away, horizon_sun, below, cloud_tint;
    float4 sun_disk_radiance;     // sky.sun_disk_radiance()
    float4 sun_irradiance;        // sky.sun_irradiance()
    float  sun_radius, cos_sun_radius, solid_angle, sky_scale;
    float  halo_strength, cloud_amount, cloud_height, haze_density;
} gpu_sky;


//----------------------------------------------------------------------------------------------
// Everything else: camera, path tracer settings, light grid. The same for every thread, so the
// kernel reads it from constant memory.
//----------------------------------------------------------------------------------------------

typedef struct {
    // camera (camera.h, after prepare())
    float4 center, pixel00, delta_u, delta_v, defocus_u, defocus_v;
    int    width, height, max_depth, use_defocus;

    // scene: the BVH roots (one per object of the world list) and the random seed
    int    roots[4];
    int    n_roots, seed, has_sky, has_tubes;

    // path tracer settings (scene_lighting in path_tracer.h)
    float  clamp_indirect, filter_glossy, clamp_lobe_tubes, shaft_strength;
    float  shaft_range, shaft_g, glossy_nee_min, sun_blur_scale;
    float  sun_lobe_scale;
    int    rr_start, ris_candidates, pad0;

    // tube lights and light grid (tube_light_list in lights.h)
    int    n_tubes, grid_K, grid_nx, grid_nz;
    float  light_total, cell_share, grid_x0, grid_z0;
    float  grid_cell, grid_y_split, pad1, pad2;

    gpu_sky sky;
} gpu_params;

#endif
