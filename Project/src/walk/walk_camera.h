#ifndef WALK_CAMERA_H
#define WALK_CAMERA_H
//==============================================================================================
// CAMERA OF THE WALKTHROUGH: where the viewer is, how rays leave the camera, how it moves.
//
//   view_pose       position, yaw, pitch and field of view of the viewer;
//   pinhole         the camera for one image size: rays through pixels (with optional depth
//                   of field) and the inverse, projecting a world point onto the image, which
//                   the reprojection and the display warp need;
//   fly_controller  free flight like in a game: the keys give a wanted velocity, the real
//                   velocity follows it smoothly (acceleration and braking), and every step is
//                   checked against the scene with a ray through the BVH, so the camera stops
//                   at walls, cars and palms and slides along them instead of going through;
//   pose_path       a smooth path through key poses (Catmull-Rom spline), used for the flight
//                   to a saved view and for the cinematic tour.
//
// Angles: yaw 0 looks down -z (along the boulevard), positive yaw turns towards +x (the sea);
// pitch is positive upwards.
//==============================================================================================

#include "rtweekend.h"
#include "hittable.h"

#include <algorithm>
#include <cmath>
#include <vector>


struct view_pose {
    point3 pos   = point3(0, 1.7, 0);
    double yaw   = 0;      // radians
    double pitch = 0;      // radians
    double vfov  = 50;     // vertical field of view, degrees
};

inline vec3 pose_forward(const view_pose& p) {
    return vec3(std::sin(p.yaw) * std::cos(p.pitch), std::sin(p.pitch),
                -std::cos(p.yaw) * std::cos(p.pitch));
}

inline vec3 pose_right(const view_pose& p) {
    return vec3(std::cos(p.yaw), 0, std::sin(p.yaw));
}

// The pose at `from` looking at point `at`.
inline view_pose pose_looking_at(const point3& from, const point3& at, double vfov) {
    view_pose p;
    p.pos = from;
    vec3 d = unit_vector(at - from);
    p.yaw = std::atan2(d.x(), -d.z());
    p.pitch = std::asin(std::max(-1.0, std::min(1.0, d.y())));
    p.vfov = vfov;
    return p;
}


//----------------------------------------------------------------------------------------------
// Pinhole camera (with an optional thin lens) for a width x height image.
//----------------------------------------------------------------------------------------------
struct pinhole {
    int    width = 1, height = 1;
    point3 eye;
    vec3   fwd, right, up;        // unit vectors
    double tan_half = 0.5;        // tan(vfov / 2)
    double aspect = 1;
    double aperture = 0;          // lens radius in meters, 0 = everything sharp
    double focus_dist = 10;       // distance of the sharp plane (along fwd)
    // Shift of the pixel centers, in pixels (both axes). The half-resolution image of the
    // walkthrough uses 0.25: then the center of its pixel (i, j) is exactly the center of
    // pixel (2i+1, 2j+1) of the full-resolution image.
    double shift = 0;

    void setup(const view_pose& p, int w, int h) {
        width = w; height = h;
        shift = 0;
        eye = p.pos;
        fwd = pose_forward(p);
        right = pose_right(p);
        up = cross(right, fwd);
        tan_half = std::tan(degrees_to_radians(p.vfov) / 2);
        aspect = double(w) / h;
    }

    // Direction through the continuous pixel position (px, py); pixel centers are at integers.
    // Its component along fwd is 1 (not a unit vector).
    vec3 dir(double px, double py) const {
        double sx = ((px + 0.5 + shift) / width * 2 - 1) * tan_half * aspect;
        double sy = (1 - (py + 0.5 + shift) / height * 2) * tan_half;
        return fwd + sx * right + sy * up;
    }

    ray center_ray(int i, int j) const { return ray(eye, dir(i, j)); }

    // Ray through a random point of pixel (i, j), from a random point of the lens.
    ray sample_ray(int i, int j) const {
        vec3 d = dir(i + random_double() - 0.5, j + random_double() - 0.5);
        if (aperture <= 0) return ray(eye, d);
        point3 focus = eye + focus_dist * d;
        vec3 disk = random_in_unit_disk();
        point3 o = eye + aperture * (disk.x() * right + disk.y() * up);
        return ray(o, focus - o);
    }

    // Continuous pixel position of the world point p; false if it is behind the camera.
    bool project(const point3& p, double& px, double& py, double& depth) const {
        return project_dir(p - eye, px, py, depth);
    }

    // The same for a direction (a point infinitely far away, e.g. the sky).
    bool project_dir(const vec3& d, double& px, double& py, double& depth) const {
        depth = dot(d, fwd);
        if (depth <= 1e-9) return false;
        double sx = dot(d, right) / depth, sy = dot(d, up) / depth;
        px = (sx / (tan_half * aspect) + 1) * 0.5 * width - 0.5 - shift;
        py = (1 - sy / tan_half) * 0.5 * height - 0.5 - shift;
        return true;
    }
};


//----------------------------------------------------------------------------------------------
// Free flight with collisions.
//----------------------------------------------------------------------------------------------
struct fly_input {
    double fwd = 0, right = 0, up = 0;   // -1 .. 1
    bool   fast = false, slow = false;
};

class fly_controller {
  public:
    view_pose pose;
    vec3      vel = vec3(0, 0, 0);
    double    speed      = 4.0;     // m/s (a run); fast x5, slow x0.25
    double    radius     = 0.25;    // the camera is a ball of this radius
    double    min_eye    = 0.35;    // lowest height above the ground under the camera
    double    smoothing  = 0.15;    // s, how fast the velocity follows the keys
    // Box the camera stays in. Above roof_y it may also go beyond x0 (down to x0_high), but
    // there it cannot sink below roof_y (no streets are modeled behind the facades).
    double    x0 = -1e9, x1 = 1e9, y1 = 1e9, z0 = -1e9, z1 = 1e9;
    double    x0_high = -1e9, roof_y = 1e9;

    // Advances the camera by dt seconds. Returns true if it moved.
    bool step(double dt, const fly_input& in, const hittable& world) {
        if (dt <= 0) return false;
        dt = std::min(dt, 0.1);
        vec3 wish = in.fwd * pose_forward(pose) + in.right * pose_right(pose) + in.up * vec3(0, 1, 0);
        if (wish.length_squared() > 1) wish = unit_vector(wish);
        double s = speed * (in.fast ? 5.0 : 1.0) * (in.slow ? 0.25 : 1.0);
        double k = 1 - std::exp(-dt / smoothing);
        vel = vel + k * (s * wish - vel);
        if (wish.length_squared() == 0 && vel.length() < 0.02) vel = vec3(0, 0, 0);
        if (vel.length_squared() == 0) return false;
        point3 before = pose.pos;
        move(dt * vel, world);
        return (pose.pos - before).length_squared() > 1e-12;
    }

    // Moves by `delta`, stopping `radius` before any surface and sliding along it.
    void move(vec3 delta, const hittable& world) {
        for (int it = 0; it < 3; it++) {
            double len = delta.length();
            if (len < 1e-7) break;
            vec3 dir = delta / len;
            hit_record rec;
            if (!world.hit(ray(pose.pos, dir), interval(1e-4, len + radius), rec)) {
                pose.pos += delta;
                break;
            }
            double allowed = std::max(0.0, rec.t - radius);
            pose.pos += allowed * dir;
            vec3 n = rec.normal;
            if (dot(n, dir) > 0) n = -n;
            vec3 rest = delta - allowed * dir;
            delta = 0.98 * (rest - dot(rest, n) * n);      // slide along the surface
            double vn = dot(vel, n);
            if (vn < 0) vel = vel - vn * n;                 // lose the speed into the surface
        }
        keep_inside(world);
    }

    // Box limits and the minimum height above the ground under the camera.
    void keep_inside(const hittable& world) {
        point3& p = pose.pos;
        double xmin = p.y() >= roof_y ? x0_high : x0;
        p = point3(std::max(xmin, std::min(x1, p.x())), std::min(y1, p.y()),
                   std::max(z0, std::min(z1, p.z())));
        if (p.x() < x0 && p.y() < roof_y) {
            p = point3(p.x(), roof_y, p.z());
            if (vel.y() < 0) vel = vec3(vel.x(), 0, vel.z());
        }
        double floor_y = 0;
        hit_record rec;
        if (world.hit(ray(p + vec3(0, 0.5, 0), vec3(0, -1, 0)), interval(1e-4, 200), rec))
            floor_y = p.y() + 0.5 - rec.t;
        if (p.y() < floor_y + min_eye) {
            p = point3(p.x(), floor_y + min_eye, p.z());
            if (vel.y() < 0) vel = vec3(vel.x(), 0, vel.z());
        }
    }

    void look(double d_yaw, double d_pitch) {
        pose.yaw += d_yaw;
        double lim = degrees_to_radians(89);
        pose.pitch = std::max(-lim, std::min(lim, pose.pitch + d_pitch));
    }
};


//----------------------------------------------------------------------------------------------
// Smooth paths through poses.
//----------------------------------------------------------------------------------------------

// Yaw b moved by whole turns so that it is the closest to a (no spin the long way round).
inline double nearest_angle(double a, double b) {
    while (b - a > pi) b -= 2 * pi;
    while (b - a < -pi) b += 2 * pi;
    return b;
}

inline double catmull(double p0, double p1, double p2, double p3, double t) {
    double t2 = t * t, t3 = t2 * t;
    return 0.5 * (2 * p1 + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 +
                  (-p0 + 3 * p1 - 3 * p2 + p3) * t3);
}

// Monotone cubic Hermite (Fritsch-Carlson): between two keys the value never goes beyond
// them, so a path that comes down steeply does not dip into the ground after the key.
inline double monotone_tangent(double a, double b, double c) {
    double d0 = b - a, d1 = c - b;
    if (d0 * d1 <= 0) return 0;
    double m = 0.5 * (d0 + d1);
    double lim = 3 * std::min(std::fabs(d0), std::fabs(d1));
    return m > 0 ? std::min(m, lim) : std::max(m, -lim);
}

inline double monotone(double p0, double p1, double p2, double p3, double t) {
    double m1 = monotone_tangent(p0, p1, p2), m2 = monotone_tangent(p1, p2, p3);
    double t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * p1 + (t3 - 2 * t2 + t) * m1 + (-2 * t3 + 3 * t2) * p2 + (t3 - t2) * m2;
}

// Ease in and out: 0 -> 0, 1 -> 1, zero speed at both ends.
inline double ease(double t) {
    t = std::max(0.0, std::min(1.0, t));
    return t * t * (3 - 2 * t);
}

// Smooth path through key poses, `seg` seconds between two keys: the position follows a
// monotone cubic (no overshoot), the angles and the field of view a Catmull-Rom spline. The
// yaws are first unwrapped so that the camera always turns the short way.
class pose_path {
  public:
    std::vector<view_pose> keys;
    double seg = 6.0;

    void prepare() {
        for (size_t i = 1; i < keys.size(); i++)
            keys[i].yaw = nearest_angle(keys[i - 1].yaw, keys[i].yaw);
    }

    double duration() const { return keys.size() < 2 ? 0 : seg * double(keys.size() - 1); }

    view_pose at(double time) const {
        if (keys.empty()) return view_pose();
        if (keys.size() == 1 || time <= 0) return keys.front();
        double u = time / seg;
        size_t n = keys.size();
        size_t i = std::min(size_t(u), n - 2);
        double t = std::min(1.0, u - double(i));
        const view_pose& k0 = keys[i > 0 ? i - 1 : 0];
        const view_pose& k1 = keys[i];
        const view_pose& k2 = keys[i + 1];
        const view_pose& k3 = keys[std::min(i + 2, n - 1)];
        view_pose p;
        p.pos = point3(monotone(k0.pos.x(), k1.pos.x(), k2.pos.x(), k3.pos.x(), t),
                       monotone(k0.pos.y(), k1.pos.y(), k2.pos.y(), k3.pos.y(), t),
                       monotone(k0.pos.z(), k1.pos.z(), k2.pos.z(), k3.pos.z(), t));
        p.yaw   = catmull(k0.yaw, k1.yaw, k2.yaw, k3.yaw, t);
        p.pitch = catmull(k0.pitch, k1.pitch, k2.pitch, k3.pitch, t);
        p.vfov  = catmull(k0.vfov, k1.vfov, k2.vfov, k3.vfov, t);
        return p;
    }
};

// Flight from pose a to pose b in `dur` seconds, rising a little in between so it does not
// cut through things on the way.
inline view_pose fly_between(const view_pose& a, const view_pose& b, double t) {
    double s = ease(t);
    view_pose p;
    double dist = (b.pos - a.pos).length();
    double lift = std::min(12.0, 0.18 * dist) * std::sin(pi * s);
    p.pos = a.pos + s * (b.pos - a.pos) + vec3(0, lift, 0);
    double by = nearest_angle(a.yaw, b.yaw);
    p.yaw = a.yaw + s * (by - a.yaw);
    p.pitch = a.pitch + s * (b.pitch - a.pitch);
    p.vfov = a.vfov + s * (b.vfov - a.vfov);
    return p;
}


#endif
