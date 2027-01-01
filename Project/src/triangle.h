#ifndef TRIANGLE_H
#define TRIANGLE_H
//==============================================================================================
// TRIANGLE: the basic primitive of every real-time and GPU ray tracer.
//
// A triangle is given by three vertices (a, b, c). The ray-triangle test is the Moller-Trumbore
// algorithm: it solves  origin + t*dir = a + u*(b-a) + v*(c-a)  for (t, u, v) directly, without
// first intersecting the plane of the triangle. The hit is inside when u >= 0, v >= 0, u+v <= 1.
//
// Optional per-vertex normals (na, nb, nc) give SMOOTH shading: the normal at the hit point is
// interpolated from the three vertex normals, so a mesh of flat triangles (car body, palm trunk)
// looks curved. The geometric (flat) normal still decides which side was hit (front_face).
//
// Optional per-vertex texture coordinates (ta, tb, tc, only their x and y are used) are
// interpolated into rec.u / rec.v; without them (u, v) are the barycentric coordinates.
//
// Triangles are built by mesh_builder (mesh.h), usually thousands at a time.
//==============================================================================================

#include "hittable.h"


class triangle : public hittable {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    // Flat triangle.
    triangle(const point3& a, const point3& b, const point3& c, shared_ptr<material> mat)
      : a(a), e1(b - a), e2(c - a), mat(mat), smooth(false), has_uv(false)
    {
        init();
    }

    // Smooth triangle with per-vertex normals (unit length) and optional texture coordinates.
    triangle(const point3& a, const point3& b, const point3& c,
             const vec3& na, const vec3& nb, const vec3& nc,
             shared_ptr<material> mat)
      : a(a), e1(b - a), e2(c - a), na(na), nb(nb), nc(nc), mat(mat), smooth(true), has_uv(false)
    {
        init();
    }

    void set_uv(const vec3& ta_, const vec3& tb_, const vec3& tc_) {
        ta = ta_; tb = tb_; tc = tc_;
        has_uv = true;
    }

    aabb bounding_box() const override { return bbox; }

    bool hit(const ray& r, interval ray_t, hit_record& rec) const override {
        // Moller-Trumbore.
        const vec3 pvec = cross(r.direction(), e2);
        const double det = dot(e1, pvec);
        if (std::fabs(det) < 1e-12) return false;          // ray parallel to the triangle

        const double inv_det = 1.0 / det;
        const vec3 tvec = r.origin() - a;
        const double u = dot(tvec, pvec) * inv_det;
        if (u < 0.0 || u > 1.0) return false;

        const vec3 qvec = cross(tvec, e1);
        const double v = dot(r.direction(), qvec) * inv_det;
        if (v < 0.0 || u + v > 1.0) return false;

        const double t = dot(e2, qvec) * inv_det;
        if (!ray_t.surrounds(t)) return false;

        rec.t = t;
        rec.p = r.at(t);
        rec.mat = mat.get();

        const double w = 1.0 - u - v;
        rec.front_face = dot(r.direction(), geo_normal) < 0;
        if (smooth) {
            vec3 n = unit_vector(w * na + u * nb + v * nc);
            // Keep the shading normal on the side the ray came from.
            rec.normal = rec.front_face ? n : -n;
            // Very rarely an interpolated normal points away from the viewer on a silhouette;
            // fall back to the flat normal there (avoids black dots).
            if (dot(rec.normal, r.direction()) > 0)
                rec.normal = rec.front_face ? geo_normal : -geo_normal;
        } else {
            rec.normal = rec.front_face ? geo_normal : -geo_normal;
        }

        if (has_uv) {
            rec.u = w * ta.x() + u * tb.x() + v * tc.x();
            rec.v = w * ta.y() + u * tb.y() + v * tc.y();
        } else {
            rec.u = u;
            rec.v = v;
        }
        return true;
    }

    // Read access for exporters / GPU upload.
    point3 vertex(int i) const { return i == 0 ? a : (i == 1 ? a + e1 : a + e2); }

  private:
    point3 a;
    vec3   e1, e2;           // b - a, c - a
    vec3   na, nb, nc;       // vertex normals (smooth only)
    vec3   ta, tb, tc;       // texture coordinates (has_uv only)
    vec3   geo_normal;
    shared_ptr<material> mat;
    bool   smooth;
    bool   has_uv;
    aabb   bbox;

    void init() {
        vec3 n = cross(e1, e2);
        double len = n.length();
        geo_normal = len > 0 ? n / len : vec3(0, 1, 0);
        bbox = aabb(aabb(a, a + e1), aabb(a + e2, a + e2));
    }
};


#endif
