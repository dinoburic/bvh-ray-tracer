#ifndef NC_CORE_H
#define NC_CORE_H
//==============================================================================================
// NEON COAST: the context every part of the scene is added to, and neon tubes / neon text.
//
// ctx holds
//   objects     everything that goes into the BVH (millions of rays per second test it);
//   unbounded   a few huge surfaces (sea, beach, far ground) that would make every BVH box
//               enormous, so they are tested separately;
//   lighting    the sky and the list of sampled neon tubes (path_tracer.h);
//   rng         a private random generator with a fixed seed: the scene (palm shapes, lit
//               windows, ...) is the same on every run and every computer.
//
// Neon text: a small stroke font (letters made of straight lines and arcs on a 4 x 6 grid).
// Every straight piece of a stroke becomes one capsule (a glass tube with round ends, so the
// pieces join seamlessly) with a neon_light material, and is registered as a tube light.
//==============================================================================================

#include "rtweekend.h"
#include "capsule.h"
#include "hittable_list.h"
#include "material.h"
#include "mesh.h"
#include "path_tracer.h"
#include "quad.h"

#include <initializer_list>
#include <random>
#include <string>
#include <vector>


namespace nc {

const double FACADE_X   = -12.0;    // street facades of the hotels (they face +x)
const double SIDEWALK_Y = 0.15;     // height of the sidewalks

struct ctx {
    hittable_list objects;
    hittable_list unbounded;
    shared_ptr<scene_lighting> lighting;
    std::mt19937 rng;
    size_t triangles = 0, quads = 0, capsules = 0, spheres = 0;

    ctx() : lighting(make_shared<scene_lighting>()), rng(20261226u) {}

    double rnd(double a = 0, double b = 1) {
        return a + (b - a) * (rng() * (1.0 / 4294967296.0));
    }
    int rnd_int(int a, int b) { return a + int(rnd() * (b - a + 1)) % (b - a + 1); }

    void add(const shared_ptr<hittable>& h) { objects.add(h); }

    void add_quad(const point3& Q, const vec3& u, const vec3& v, shared_ptr<material> m) {
        objects.add(make_shared<quad>(Q, u, v, m));
        quads++;
    }

    // Axis aligned box (6 quads, added one by one so the BVH can separate them).
    void add_box(const point3& a, const point3& b, shared_ptr<material> m) {
        auto sides = box(a, b, m);
        for (size_t i = 0; i < sides->objects.size(); i++) objects.add(sides->objects[i]);
        quads += 6;
    }

    void add_mesh(mesh_builder& mb, bool smooth = true) {
        triangles += mb.triangle_count();
        mb.emit(objects, smooth);
    }

    // Glowing tube from a to b: capsule + sampled light.
    void neon(const point3& a, const point3& b, double radius, const color& radiance) {
        objects.add(make_shared<capsule>(a, b, radius, make_shared<neon_light>(radiance)));
        lighting->tubes.add(a, b, radius, radiance);
        capsules++;
    }

    void neon_polyline(const std::vector<point3>& pts, double radius, const color& radiance,
                       bool closed = false) {
        for (size_t i = 0; i + 1 < pts.size(); i++) neon(pts[i], pts[i + 1], radius, radiance);
        if (closed && pts.size() > 2) neon(pts.back(), pts.front(), radius, radiance);
    }

    // Solid (non-glowing) rod, e.g. a pole or a frame.
    void rod(const point3& a, const point3& b, double radius, shared_ptr<material> m) {
        objects.add(make_shared<capsule>(a, b, radius, m));
        capsules++;
    }
};


// ---------------------------------------------------------------------------------------------
// Stroke font. Coordinates of a letter: x in [0, 4], y in [0, 6].
// ---------------------------------------------------------------------------------------------
typedef std::vector<vec3> stroke;          // only x, y used

inline stroke line2(double x0, double y0, double x1, double y1) {
    stroke s; s.push_back(vec3(x0, y0, 0)); s.push_back(vec3(x1, y1, 0)); return s;
}

// Elliptical arc from angle a0 to a1 (degrees, counter-clockwise if a1 > a0).
inline stroke arc2(double cx, double cy, double rx, double ry, double a0, double a1, int n = 10) {
    stroke s;
    for (int i = 0; i <= n; i++) {
        double a = degrees_to_radians(a0 + (a1 - a0) * i / n);
        s.push_back(vec3(cx + rx * std::cos(a), cy + ry * std::sin(a), 0));
    }
    return s;
}

inline stroke join(stroke a, const stroke& b) {
    for (size_t i = 0; i < b.size(); i++) a.push_back(b[i]);
    return a;
}

inline stroke poly2(std::initializer_list<double> xy) {
    stroke s;
    for (auto it = xy.begin(); it != xy.end(); ) {
        double x = *it++; double y = *it++;
        s.push_back(vec3(x, y, 0));
    }
    return s;
}

inline std::vector<stroke> glyph(char ch) {
    std::vector<stroke> g;
    switch (ch) {
    case 'A': g.push_back(poly2({0,0, 2,6, 4,0})); g.push_back(line2(0.7,2.1, 3.3,2.1)); break;
    case 'B': g.push_back(join(join(poly2({0,3, 0,6, 2.4,6}), arc2(2.4,4.5,1.5,1.5,90,-90,8)),
                               join(poly2({0,3, 2.6,3}), join(arc2(2.6,1.5,1.4,1.5,90,-90,8), poly2({2.6,0, 0,0, 0,3})))));
              break;
    case 'C': g.push_back(arc2(2.2,3,2.0,3.0,50,310,16)); break;
    case 'D': g.push_back(join(poly2({1.4,0, 0,0, 0,6, 1.4,6}), arc2(1.4,3,2.6,3.0,90,-90,14))); break;
    case 'E': g.push_back(poly2({4,6, 0,6, 0,0, 4,0})); g.push_back(line2(0,3, 3,3)); break;
    case 'F': g.push_back(poly2({4,6, 0,6, 0,0})); g.push_back(line2(0,3, 3,3)); break;
    case 'G': g.push_back(join(arc2(2.1,3,2.0,3.0,45,360,16), poly2({4.1,3, 2.3,3}))); break;
    case 'H': g.push_back(line2(0,0, 0,6)); g.push_back(line2(4,0, 4,6)); g.push_back(line2(0,3, 4,3)); break;
    case 'I': g.push_back(line2(2,0, 2,6)); g.push_back(line2(1,6, 3,6)); g.push_back(line2(1,0, 3,0)); break;
    case 'J': g.push_back(join(poly2({4,6, 4,1.8}), arc2(2,1.8,2,1.8,0,-180,10))); break;
    case 'K': g.push_back(line2(0,0, 0,6)); g.push_back(line2(4,6, 0,2.4)); g.push_back(line2(1.4,3.6, 4,0)); break;
    case 'L': g.push_back(poly2({0,6, 0,0, 4,0})); break;
    case 'M': g.push_back(poly2({0,0, 0,6, 2,2.4, 4,6, 4,0})); break;
    case 'N': g.push_back(poly2({0,0, 0,6, 4,0, 4,6})); break;
    case 'O': g.push_back(arc2(2,3,2,3,0,360,20)); break;
    case 'P': g.push_back(join(poly2({0,0, 0,6, 2.5,6}), join(arc2(2.5,4.5,1.5,1.5,90,-90,8), poly2({2.5,3, 0,3})))); break;
    case 'Q': g.push_back(arc2(2,3,2,3,0,360,20)); g.push_back(line2(2.5,1.3, 4.2,-0.4)); break;
    case 'R': g.push_back(join(poly2({0,0, 0,6, 2.5,6}), join(arc2(2.5,4.5,1.5,1.5,90,-90,8), poly2({2.5,3, 0,3})))); g.push_back(line2(2,3, 4,0)); break;
    case 'S': g.push_back(join(arc2(2,4.5,1.9,1.5,15,270,10), arc2(2,1.5,1.9,1.5,90,-165,10))); break;
    case 'T': g.push_back(line2(0,6, 4,6)); g.push_back(line2(2,6, 2,0)); break;
    case 'U': g.push_back(join(poly2({0,6, 0,2}), join(arc2(2,2,2,2,180,360,10), poly2({4,2, 4,6})))); break;
    case 'V': g.push_back(poly2({0,6, 2,0, 4,6})); break;
    case 'W': g.push_back(poly2({0,6, 1,0, 2,4, 3,0, 4,6})); break;
    case 'X': g.push_back(line2(0,0, 4,6)); g.push_back(line2(0,6, 4,0)); break;
    case 'Y': g.push_back(poly2({0,6, 2,3, 4,6})); g.push_back(line2(2,3, 2,0)); break;
    case 'Z': g.push_back(poly2({0,6, 4,6, 0,0, 4,0})); break;
    case '*': // a small star
        for (int k = 0; k < 3; k++) {
            double a = degrees_to_radians(90 + 60 * k);
            g.push_back(line2(2 - 1.6 * std::cos(a), 3 - 1.6 * std::sin(a), 2 + 1.6 * std::cos(a), 3 + 1.6 * std::sin(a)));
        }
        break;
    default: break;
    }
    return g;
}

// Writes `text` in neon tubes. origin = bottom-left of the first letter, right/up = unit
// directions of the text plane, height = letter height (m). vertical = letters stacked from
// top to bottom (blade signs), origin is then the top-left corner.
// Returns the width (or height, if vertical) of the text.
inline double neon_text(ctx& c, const std::string& text, const point3& origin, const vec3& right,
                        const vec3& up, double height, const color& radiance, double radius,
                        bool vertical = false) {
    const double s = height / 6.0;
    double cursor = 0;
    for (size_t i = 0; i < text.size(); i++) {
        char ch = text[i];
        point3 base;
        if (vertical) base = origin - up * (cursor + height);
        else          base = origin + right * cursor;
        std::vector<stroke> g = glyph(ch);
        for (size_t k = 0; k < g.size(); k++) {
            std::vector<point3> pts;
            for (size_t j = 0; j < g[k].size(); j++)
                pts.push_back(base + right * (g[k][j].x() * s) + up * (g[k][j].y() * s));
            c.neon_polyline(pts, radius, radiance);
        }
        cursor += vertical ? height * 1.3 : (ch == ' ' ? 3.0 * s : 5.4 * s);
    }
    return vertical ? cursor : cursor - 1.4 * s;
}

// Width of a horizontal text without building it.
inline double text_width(const std::string& text, double height) {
    double s = height / 6.0, w = 0;
    for (size_t i = 0; i < text.size(); i++) w += text[i] == ' ' ? 3.0 * s : 5.4 * s;
    return w - 1.4 * s;
}

}  // namespace nc


#endif
