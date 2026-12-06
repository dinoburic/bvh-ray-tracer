#ifndef AABB_H
#define AABB_H

#include <cmath>
#include <limits>

#if defined(__AVX2__)
#include <immintrin.h>
#endif
//==============================================================================================
// This header defines an Axis-Aligned Bounding Box (AABB), which encloses objects using
// three intervals representing their minimum and maximum coordinates on the X, Y, and Z axes.
// 
// AABBs are used to quickly test whether a ray could intersect an object before testing the
// object's actual geometry, which significantly improves ray-tracing performance.
// 
// The class can be constructed from three intervals, two points, or two existing bounding boxes.
// 
// Its hit method uses the slab method to determine whether a ray passes through the box.
// 
// The longest_axis method identifies the box's largest dimension and is useful when building
// acceleration structures such as a Bounding Volume Hierarchy (BVH).
// 
// Very thin boxes are slightly padded to avoid numerical precision problems during intersection tests.
// The empty and universe boxes represent an empty box and an unbounded box, respectively.
// 
// The addition operators allow a bounding box to be translated by a 3D offset.

//==============================================================================================


class aabb {
  public:
    interval x, y, z;

    aabb() {} // The default AABB is empty, since intervals are empty by default.

    aabb(const interval& x, const interval& y, const interval& z)
      : x(x), y(y), z(z)
    {
        pad_to_minimums();
    }

    aabb(const point3& a, const point3& b) {
        // Treat the two points a and b as extrema for the bounding box, so we don't require a
        // particular minimum/maximum coordinate order.

        x = (a[0] <= b[0]) ? interval(a[0], b[0]) : interval(b[0], a[0]);
        y = (a[1] <= b[1]) ? interval(a[1], b[1]) : interval(b[1], a[1]);
        z = (a[2] <= b[2]) ? interval(a[2], b[2]) : interval(b[2], a[2]);

        pad_to_minimums();
    }

    aabb(const aabb& box0, const aabb& box1) {
        x = interval(box0.x, box1.x);
        y = interval(box0.y, box1.y);
        z = interval(box0.z, box1.z);
    }

    const interval& axis_interval(int n) const {
        if (n == 1) return y;
        if (n == 2) return z;
        return x;
    }

    bool hit_scalar(const ray& r, interval ray_t) const {
        const point3& ray_orig = r.origin();
        const vec3&   ray_dir  = r.direction();

        for (int axis = 0; axis < 3; axis++) {
            const interval& ax = axis_interval(axis);
            const double adinv = 1.0 / ray_dir[axis];

            auto t0 = (ax.min - ray_orig[axis]) * adinv;
            auto t1 = (ax.max - ray_orig[axis]) * adinv;

            if (t0 < t1) {
                if (t0 > ray_t.min) ray_t.min = t0;
                if (t1 < ray_t.max) ray_t.max = t1;
            } else {
                if (t1 > ray_t.min) ray_t.min = t1;
                if (t0 < ray_t.max) ray_t.max = t0;
            }

            if (ray_t.max <= ray_t.min)
                return false;
        }
        return true;
    }


    bool hit_simd(const ray& r, interval ray_t) const {
#if defined(__AVX2__)

        const point3& ray_orig = r.origin();
        const vec3& ray_dir = r.direction();

        // Scalar fallback za specijalne sluèajeve.
        for (int i = 0; i < 3; i++) {
            const interval& ax = axis_interval(i);

            if (!std::isfinite(ray_orig[i]) ||
                !std::isfinite(ray_dir[i]) ||
                !std::isfinite(ax.min) ||
                !std::isfinite(ax.max) ||
                ray_dir[i] == 0.0) {
                return hit_scalar(r, ray_t);
            }
        }

        if (std::isnan(ray_t.min) || std::isnan(ray_t.max))
            return hit_scalar(r, ray_t);

        // Pakovanje koordinata X, Y i Z u AVX2 registre.
        const __m256d origin = _mm256_set_pd(
            0.0, ray_orig[2], ray_orig[1], ray_orig[0]);

        const __m256d direction = _mm256_set_pd(
            1.0, ray_dir[2], ray_dir[1], ray_dir[0]);

        const __m256d box_min = _mm256_set_pd(
            0.0, z.min, y.min, x.min);

        const __m256d box_max = _mm256_set_pd(
            0.0, z.max, y.max, x.max);

        const __m256d one = _mm256_set1_pd(1.0);

        // Paralelno raèunanje presjeka za sve tri ose.
        const __m256d inv_dir = _mm256_div_pd(one, direction);

        const __m256d t0 = _mm256_mul_pd(
            _mm256_sub_pd(box_min, origin), inv_dir);

        const __m256d t1 = _mm256_mul_pd(
            _mm256_sub_pd(box_max, origin), inv_dir);

        // Provjera da nema NaN ili beskonaènih rezultata.
        const __m256d sign_mask = _mm256_set1_pd(-0.0);
        const __m256d abs_t0 = _mm256_andnot_pd(sign_mask, t0);
        const __m256d abs_t1 = _mm256_andnot_pd(sign_mask, t1);
        const __m256d max_value =
            _mm256_set1_pd(std::numeric_limits<double>::max());

        const __m256d valid_t0 =
            _mm256_cmp_pd(abs_t0, max_value, _CMP_LE_OQ);

        const __m256d valid_t1 =
            _mm256_cmp_pd(abs_t1, max_value, _CMP_LE_OQ);

        if (_mm256_movemask_pd(valid_t0) != 0xF ||
            _mm256_movemask_pd(valid_t1) != 0xF) {
            return hit_scalar(r, ray_t);
        }

        // Bliski i daleki presjeci za svaku osu.
        __m256d near_t = _mm256_min_pd(t0, t1);
        __m256d far_t = _mm256_max_pd(t0, t1);

        // Èetvrta (neiskorištena) komponenta ne utièe na redukciju.
        near_t = _mm256_blend_pd(
            near_t, _mm256_set1_pd(-INFINITY), 0b1000);

        far_t = _mm256_blend_pd(
            far_t, _mm256_set1_pd(INFINITY), 0b1000);

        // Horizontalni maksimum: najkasniji ulazak u kutiju.
        const __m128d near_low = _mm256_castpd256_pd128(near_t);
        const __m128d near_high = _mm256_extractf128_pd(near_t, 1);

        __m128d near_pair = _mm_max_pd(near_low, near_high);
        near_pair = _mm_max_sd(
            near_pair, _mm_unpackhi_pd(near_pair, near_pair));

        const double t_enter = _mm_cvtsd_f64(near_pair);

        // Horizontalni minimum: najraniji izlazak iz kutije.
        const __m128d far_low = _mm256_castpd256_pd128(far_t);
        const __m128d far_high = _mm256_extractf128_pd(far_t, 1);

        __m128d far_pair = _mm_min_pd(far_low, far_high);
        far_pair = _mm_min_sd(
            far_pair, _mm_unpackhi_pd(far_pair, far_pair));

        const double t_exit = _mm_cvtsd_f64(far_pair);

        // Konaèno poreðenje s intervalom zrake.
        const double t_min = std::max(ray_t.min, t_enter);
        const double t_max = std::min(ray_t.max, t_exit);

        return t_max > t_min;

#else
        return hit_scalar(r, ray_t);
#endif
    }


    bool hit(const ray& r, interval ray_t) const {
        return hit_scalar(r, ray_t);
    }

    int longest_axis() const {
        // Returns the index of the longest axis of the bounding box.

        if (x.size() > y.size())
            return x.size() > z.size() ? 0 : 2;
        else
            return y.size() > z.size() ? 1 : 2;
    }

    static const aabb empty, universe;

  private:

    void pad_to_minimums() {
        // Adjust the AABB so that no side is narrower than some delta, padding if necessary.

        double delta = 0.0001;
        if (x.size() < delta) x = x.expand(delta);
        if (y.size() < delta) y = y.expand(delta);
        if (z.size() < delta) z = z.expand(delta);
    }
};

const aabb aabb::empty    = aabb(interval::empty,    interval::empty,    interval::empty);
const aabb aabb::universe = aabb(interval::universe, interval::universe, interval::universe);

aabb operator+(const aabb& bbox, const vec3& offset) {
    return aabb(bbox.x + offset.x(), bbox.y + offset.y(), bbox.z + offset.z());
}

aabb operator+(const vec3& offset, const aabb& bbox) {
    return bbox + offset;
}


#endif
