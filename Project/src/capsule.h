#ifndef CAPSULE_H
#define CAPSULE_H
//==============================================================================================
// CAPSULE: all points closer than `radius` to the segment a-b (a cylinder with two half-sphere
// caps). It is the shape of a neon tube, and with a small radius also of poles, wires, railings
// and the ribs of palm leaves.
//
// The ray-capsule test intersects the infinite cylinder around the segment (keeping the hit
// only if it lies between a and b) and the two cap spheres, and returns the nearest entry
// point. The shape is the union of those three parts, so the nearest entry of any part is the
// entry of the capsule. Rays starting inside the capsule are ignored (only opaque or emitting
// capsules are used, so a ray is never inside one).
//
// The normal at a hit point p is the direction from the closest point of the segment to p.
// u runs from 0 at a to 1 at b, v is the angle around the axis in [0, 1).
//==============================================================================================

#include "hittable.h"


class capsule : public hittable {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    capsule(const point3& a, const point3& b, double radius, shared_ptr<material> mat)
      : a(a), b(b), radius(radius), mat(mat)
    {
        vec3 rv(radius, radius, radius);
        bbox = aabb(aabb(a - rv, a + rv), aabb(b - rv, b + rv));
        ba = b - a;
        baba = dot(ba, ba);
    }

    aabb bounding_box() const override { return bbox; }

    bool hit(const ray& r, interval ray_t, hit_record& rec) const override {
        const double dlen = r.direction().length();
        const vec3   rd   = r.direction() / dlen;            // unit direction
        const vec3   oa   = r.origin() - a;
        const double r2   = radius * radius;

        double best = infinity;                               // in units of the unit direction

        // Infinite cylinder around the axis, hit kept only between a and b.
        if (baba > 0) {
            const double bard = dot(ba, rd);
            const double baoa = dot(ba, oa);
            const double A = baba - bard * bard;
            if (A > 1e-12) {
                const double B = baba * dot(rd, oa) - baoa * bard;
                const double C = baba * dot(oa, oa) - baoa * baoa - r2 * baba;
                const double h = B * B - A * C;
                if (h >= 0) {
                    const double t = (-B - std::sqrt(h)) / A;
                    const double y = baoa + t * bard;
                    if (y > 0 && y < baba && ray_t.surrounds(t / dlen)) best = t;
                }
            }
        }

        // Cap spheres.
        sphere_entry(oa, rd, r2, ray_t, dlen, best);
        sphere_entry(r.origin() - b, rd, r2, ray_t, dlen, best);

        if (best == infinity) return false;

        rec.t = best / dlen;
        rec.p = r.at(rec.t);
        const double s = (baba > 0) ? std::fmax(0.0, std::fmin(1.0, dot(rec.p - a, ba) / baba)) : 0;
        const point3 axis_pt = a + s * ba;
        vec3 outward = (rec.p - axis_pt) / radius;
        rec.set_face_normal(r, outward);
        rec.u = s;
        rec.v = 0.5 + std::atan2(outward.z(), outward.x()) / (2 * pi);
        rec.mat = mat.get();
        return true;
    }

    const point3& end_a() const { return a; }
    const point3& end_b() const { return b; }
    double        tube_radius() const { return radius; }

  private:
    point3 a, b;
    double radius;
    shared_ptr<material> mat;
    vec3   ba;
    double baba;
    aabb   bbox;

    static void sphere_entry(const vec3& oc, const vec3& rd, double r2, const interval& ray_t,
                             double dlen, double& best) {
        const double bq = dot(oc, rd);
        const double c  = dot(oc, oc) - r2;
        const double h  = bq * bq - c;
        if (h < 0) return;
        const double t = -bq - std::sqrt(h);
        if (t < best && ray_t.surrounds(t / dlen)) best = t;
    }
};


#endif
