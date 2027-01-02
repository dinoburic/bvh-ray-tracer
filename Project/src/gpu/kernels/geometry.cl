//==============================================================================================
// GPU CODE 2/6: GEOMETRY - ray / primitive intersections and the BVH traversal.
//
// CPU twins: triangle.h, sphere.h, quad.h, capsule.h, aabb.h, bvh.h, hittable_list.h.
//
// BVH traversal without recursion. On the CPU bvh_node::hit calls itself for both children.
// A GPU function cannot call itself, so the nodes still to visit are kept on a small stack (an
// array in the thread's private memory): pop a node, test its box, push its two children. The
// left child is pushed last so it is visited first, like on the CPU. The tree of bvh.h is about
// 25 levels deep for the neon coast, so 64 entries are plenty.
//
// Precision of the round shapes (spheres, capsules). The CPU solves their quadratic equations
// in double from the start of the ray. In float that fails for the thin neon tubes: for a tube
// 100 m away, "distance^2 - radius^2" is 10 000 - 0.00003, and a long tube adds terms with its
// length^4 that cancel again. So the GPU first moves the start of the ray to the point of the
// ray CLOSEST to the object (to the center of a sphere, to the axis of a cylinder) and solves
// the equation from there: then every number in it is about as small as the radius, and float
// is accurate enough. In exact arithmetic it is the same equation (the same hit). The normal is
// computed from the same small vectors, not as (hit point - center) / radius in world
// coordinates (a float coordinate near 100 m is only accurate to about 0.01 mm, a lot for a
// tube of 5 mm radius).
//==============================================================================================

#define BVH_STACK_SIZE 64


// triangle.h: Moller-Trumbore. a, e1 = b - a, e2 = c - a; (u, v) = barycentric coordinates.
bool hit_triangle(__global const gpu_primitive* pr, ray r, float t_min, float t_max, hit_record* rec) {
    const float3 a = pr->a.xyz, e1 = pr->b.xyz, e2 = pr->c.xyz;
    const float3 pvec = cross(r.dir, e2);
    const float det = dot(e1, pvec);
    if (fabs(det) < 1e-12f) return false;                    // ray parallel to the triangle
    const float inv_det = 1.0f / det;

    const float3 tvec = r.orig - a;
    const float u = dot(tvec, pvec) * inv_det;
    if (u < 0.0f || u > 1.0f) return false;

    const float3 qvec = cross(tvec, e1);
    const float v = dot(r.dir, qvec) * inv_det;
    if (v < 0.0f || u + v > 1.0f) return false;

    const float t = dot(e2, qvec) * inv_det;
    if (!(t_min < t && t < t_max)) return false;

    rec->t = t;
    rec->p = ray_at(r, t);
    rec->mat = pr->material;
    const float w = 1.0f - u - v;
    const float3 geo_normal = pr->extra.xyz;
    rec->front_face = dot(r.dir, geo_normal) < 0.0f;
    if (pr->flags & PRIM_SMOOTH) {
        float3 n = normalize(w * pr->n0.xyz + u * pr->n1.xyz + v * pr->n2.xyz);
        rec->normal = rec->front_face ? n : -n;
        if (dot(rec->normal, r.dir) > 0.0f)                   // interpolated normal points away
            rec->normal = rec->front_face ? geo_normal : -geo_normal;
    } else {
        rec->normal = rec->front_face ? geo_normal : -geo_normal;
    }
    if (pr->flags & PRIM_HAS_UV) {
        rec->u = w * pr->uv01.x + u * pr->uv01.z + v * pr->uv2.x;
        rec->v = w * pr->uv01.y + u * pr->uv01.w + v * pr->uv2.y;
    } else {
        rec->u = u;
        rec->v = v;
    }
    return true;
}


// The nearer root s of |q + s v|^2 = r^2: where the line q + s v enters a ball of radius r
// around the origin. q is the start point relative to the center, so small numbers. With q and v
// the parts perpendicular to an axis it is the entry into an infinite cylinder.
bool entry_root(float3 q, float3 v, float r2, float* s) {
    const float A = dot(v, v), B = dot(q, v), C = dot(q, q) - r2;
    const float h = B * B - A * C;
    if (A <= 0.0f || h < 0.0f) return false;
    *s = (-B - sqrt(h)) / A;
    return true;
}


// sphere.h: nearest root in (t_min, t_max), otherwise the far one (a ray from inside).
bool hit_sphere(__global const gpu_primitive* pr, ray r, float t_min, float t_max, hit_record* rec) {
    const float3 center = pr->a.xyz;
    const float radius = pr->a.w;
    const float a = dot(r.dir, r.dir);
    const float t0 = dot(center - r.orig, r.dir) / a;          // point of the ray closest to the center
    const float3 q = ray_at(r, t0) - center;                   // from the center to that point (small)
    const float B = dot(q, r.dir);
    const float h = B * B - a * (dot(q, q) - radius * radius);
    if (h < 0.0f) return false;
    const float sqrth = sqrt(h);

    float dt = (-B - sqrth) / a;                               // root, measured from t0
    if (!(t_min < t0 + dt && t0 + dt < t_max)) {
        dt = (-B + sqrth) / a;
        if (!(t_min < t0 + dt && t0 + dt < t_max)) return false;
    }
    rec->t = t0 + dt;
    rec->p = ray_at(r, rec->t);
    const float3 outward = (q + dt * r.dir) / radius;          // (hit point - center) / radius
    set_face_normal(rec, r, outward);
    // get_sphere_uv
    const float theta = acos(clamp(-outward.y, -1.0f, 1.0f));
    const float phi = atan2(-outward.z, outward.x) + PI;
    rec->u = phi / (2.0f * PI);
    rec->v = theta / PI;
    rec->mat = pr->material;
    return true;
}


// quad.h: plane of the parallelogram Q + a u + b v, then check 0 <= a, b <= 1.
bool hit_quad(__global const gpu_primitive* pr, ray r, float t_min, float t_max, hit_record* rec) {
    const float3 Q = pr->a.xyz, u = pr->b.xyz, v = pr->c.xyz, w = pr->n0.xyz;
    const float3 normal = pr->extra.xyz;
    const float D = pr->extra.w;

    const float denom = dot(normal, r.dir);
    if (fabs(denom) < 1e-8f) return false;                   // ray parallel to the plane
    const float t = (D - dot(normal, r.orig)) / denom;
    if (!(t_min <= t && t <= t_max)) return false;           // interval::contains, as quad.h

    const float3 hitpt = ray_at(r, t);
    const float3 planar = hitpt - Q;
    const float alpha = dot(w, cross(planar, v));
    const float beta  = dot(w, cross(u, planar));
    if (alpha < 0.0f || alpha > 1.0f || beta < 0.0f || beta > 1.0f) return false;

    rec->u = alpha;
    rec->v = beta;
    rec->t = t;
    rec->p = hitpt;
    rec->mat = pr->material;
    set_face_normal(rec, r, normal);
    return true;
}


// capsule.h: a cylinder of radius r around the segment a-b with a ball at each end; the
// nearest entry into one of the three parts. Distances s are along the unit direction rd from
// the start of the ray (t = s / |dir|), as on the CPU.

// Entry into the end ball around c, started from the point of the ray closest to c.
void capsule_end(float3 c, ray r, float3 rd, float dlen, float radius, float t_min, float t_max,
                 float* best, float3* best_n) {
    const float s1 = dot(c - r.orig, rd);
    const float3 q = r.orig + s1 * rd - c;                    // small
    float ds;
    if (!entry_root(q, rd, radius * radius, &ds)) return;
    const float t = (s1 + ds) / dlen;
    if (s1 + ds < *best && t_min < t && t < t_max) {
        *best = s1 + ds;
        *best_n = (q + ds * rd) / radius;
    }
}

bool hit_capsule(__global const gpu_primitive* pr, ray r, float t_min, float t_max, hit_record* rec) {
    const float3 a = pr->a.xyz, b = pr->b.xyz, ba = pr->c.xyz;
    const float radius = pr->a.w, baba = pr->c.w;
    const float dlen = length(r.dir);
    const float3 rd = r.dir / dlen;                           // unit direction
    float  best = INFINITY;                                   // s of the nearest entry
    float3 best_n = (float3)(0.0f);                           // its outward normal

    // The cylinder, started from the point of the ray closest to the axis line. Only the parts
    // perpendicular to the axis count for the distance to it (q_perp, v).
    if (baba > 0.0f) {
        const float L = sqrt(baba);
        const float3 u = ba / L;                              // unit axis
        const float ru = dot(rd, u);
        const float sin2 = 1.0f - ru * ru;                    // 0: ray parallel to the axis
        if (sin2 > 1e-6f) {
            const float3 w = r.orig - a;
            const float s1 = (ru * dot(w, u) - dot(w, rd)) / sin2;   // closest point to the axis
            const float3 q = r.orig + s1 * rd - a;            // from a to that point
            const float k = dot(q, u);                        // its position along the axis
            const float3 q_perp = q - k * u;                  // its offset from the axis (small)
            const float3 v = rd - ru * u;
            float ds;
            if (entry_root(q_perp, v, radius * radius, &ds)) {
                const float y = k + ds * ru;                  // position of the entry along the axis
                const float t = (s1 + ds) / dlen;
                if (y > 0.0f && y < L && t_min < t && t < t_max) {
                    best = s1 + ds;
                    best_n = (q_perp + ds * v) / radius;
                }
            }
        }
    }
    capsule_end(a, r, rd, dlen, radius, t_min, t_max, &best, &best_n);
    capsule_end(b, r, rd, dlen, radius, t_min, t_max, &best, &best_n);
    if (best == INFINITY) return false;

    rec->t = best / dlen;
    rec->p = ray_at(r, rec->t);
    set_face_normal(rec, r, best_n);
    rec->u = baba > 0.0f ? clamp(dot(rec->p - a, ba) / baba, 0.0f, 1.0f) : 0.0f;   // along the axis
    rec->v = 0.5f + atan2(best_n.z, best_n.x) / (2.0f * PI);                       // around it
    rec->mat = pr->material;
    return true;
}


// The virtual call hittable::hit becomes a switch on the primitive type.
bool hit_primitive(const scene_data* S, int index, ray r, float t_min, float t_max, hit_record* rec) {
    __global const gpu_primitive* pr = &S->prims[index];
    switch (pr->type) {
        case PRIM_TRIANGLE: return hit_triangle(pr, r, t_min, t_max, rec);
        case PRIM_SPHERE:   return hit_sphere(pr, r, t_min, t_max, rec);
        case PRIM_QUAD:     return hit_quad(pr, r, t_min, t_max, rec);
        case PRIM_CAPSULE:  return hit_capsule(pr, r, t_min, t_max, rec);
    }
    return false;
}


// aabb.h hit_scalar: the slab test, axis by axis.
bool hit_box(__global const gpu_bvh_node* n, ray r, float t_min, float t_max) {
    const float3 lo = n->box_min.xyz, hi = n->box_max.xyz;
    const float3 inv = 1.0f / r.dir;
    const float3 t0 = (lo - r.orig) * inv;
    const float3 t1 = (hi - r.orig) * inv;
    // x
    if (t0.x < t1.x) { if (t0.x > t_min) t_min = t0.x; if (t1.x < t_max) t_max = t1.x; }
    else             { if (t1.x > t_min) t_min = t1.x; if (t0.x < t_max) t_max = t0.x; }
    if (t_max <= t_min) return false;
    // y
    if (t0.y < t1.y) { if (t0.y > t_min) t_min = t0.y; if (t1.y < t_max) t_max = t1.y; }
    else             { if (t1.y > t_min) t_min = t1.y; if (t0.y < t_max) t_max = t0.y; }
    if (t_max <= t_min) return false;
    // z
    if (t0.z < t1.z) { if (t0.z > t_min) t_min = t0.z; if (t1.z < t_max) t_max = t1.z; }
    else             { if (t1.z > t_min) t_min = t1.z; if (t0.z < t_max) t_max = t0.z; }
    return t_max > t_min;
}


// bvh.h: the nearest hit in the tree that starts at `root` (a node, or a single primitive).
bool hit_bvh(const scene_data* S, int root, ray r, float t_min, float t_max, hit_record* rec) {
    int stack[BVH_STACK_SIZE];
    int sp = 0;
    stack[sp++] = root;
    bool hit_anything = false;
    float closest = t_max;

    while (sp > 0) {
        const int ref = stack[--sp];
        if (ref < 0) {                                        // a primitive
            if (hit_primitive(S, -1 - ref, r, t_min, closest, rec)) {
                hit_anything = true;
                closest = rec->t;
            }
            continue;
        }
        __global const gpu_bvh_node* n = &S->nodes[ref];
        if (!hit_box(n, r, t_min, closest)) continue;        // the ray misses this whole branch
        if (sp + 2 > BVH_STACK_SIZE) continue;               // cannot happen for this tree depth
        if (n->right != n->left) stack[sp++] = n->right;
        stack[sp++] = n->left;                                // visited first
    }
    return hit_anything;
}


// hittable_list.h: the world is a list of BVHs (the objects and the huge ground surfaces).
bool world_hit(const scene_data* S, ray r, float t_min, float t_max, hit_record* rec) {
    bool hit_anything = false;
    float closest = t_max;
    for (int i = 0; i < S->P->n_roots; i++) {
        if (hit_bvh(S, S->P->roots[i], r, t_min, closest, rec)) {
            hit_anything = true;
            closest = rec->t;
        }
    }
    return hit_anything;
}
