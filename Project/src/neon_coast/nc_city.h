#ifndef NC_CITY_H
#define NC_CITY_H
//==============================================================================================
// NEON COAST: the boulevard and its buildings.
//
//   ground          wet asphalt (puddles, markings, crosswalks), curbs and sidewalks, polished
//                   stone in front of hotel entrances, park lawn, sea wall, beach, the sea
//   deco_hotel      pastel hotels in two styles of our own:
//                     classic   grid of windows with "eyebrow" sun shades, pilasters, stepped
//                               parapet with vertical neon, rooftop neon sign, glass balconies
//                     streamline rounded street corner, horizontal ribbon windows and ledges
//                               that wrap around the corner, neon lines following the curve,
//                               a round tower with neon rings on the corner
//                   both with lit shop windows, striped awnings and vertical blade signs
//   mirror_tower    skyscraper with a mirror glass facade (box) and a round glass tower:
//                   they reflect the sunset, the sun and the neon of the street
//   skyline         far towers with lit windows, fading into the haze
//
// The street runs along -z; the hotels stand on the left (facades at x = -12, facing +x),
// the beach and the sea on the right (x > 0).
//==============================================================================================

#include "nc_core.h"
#include "nc_materials.h"
#include "nc_props.h"

#include <string>


namespace nc {


// --- a path along the street side of a building (x, z with outward normals) ------------------
struct path_pt { double x, z, nx, nz; };

// Vertical band along a path between heights y0 and y1, pushed out by `off`.
inline void band(mesh_builder& mb, const std::vector<path_pt>& path, double y0, double y1,
                 double off, int mat) {
    int base = int(mb.pos.size());
    for (size_t i = 0; i < path.size(); i++) {
        const path_pt& p = path[i];
        double x = p.x + off * p.nx, z = p.z + off * p.nz;
        double u = double(i) / (path.size() - 1);
        mb.add_vertex(point3(x, y0, z), vec3(u, 0, 0));
        mb.add_vertex(point3(x, y1, z), vec3(u, 1, 0));
    }
    for (size_t i = 0; i + 1 < path.size(); i++) {
        int a = base + 2 * int(i);
        mb.add_quad(a, a + 2, a + 3, a + 1, mat);
    }
}

// Horizontal slab (ledge) along a path: from the wall out to `depth`, between y0 and y1.
inline void slab(mesh_builder& mb, const std::vector<path_pt>& path, double y0, double y1,
                 double depth, int mat) {
    band(mb, path, y0, y1, depth, mat);
    // Top and bottom faces.
    for (int face = 0; face < 2; face++) {
        double y = face == 0 ? y1 : y0;
        int base = int(mb.pos.size());
        for (size_t i = 0; i < path.size(); i++) {
            const path_pt& p = path[i];
            mb.add_vertex(point3(p.x, y, p.z));
            mb.add_vertex(point3(p.x + depth * p.nx, y, p.z + depth * p.nz));
        }
        for (size_t i = 0; i + 1 < path.size(); i++) {
            int a = base + 2 * int(i);
            mb.add_quad(a, a + 2, a + 3, a + 1, mat);
        }
    }
}

inline std::vector<point3> path_points(const std::vector<path_pt>& path, double y, double off) {
    std::vector<point3> v;
    for (size_t i = 0; i < path.size(); i++)
        v.push_back(point3(path[i].x + off * path[i].nx, y, path[i].z + off * path[i].nz));
    return v;
}


// =============================================================================================
// GROUND
// =============================================================================================
inline void ground(ctx& c, const street_layout& L, double z_start, double z_end) {
    // Wet asphalt: GGX micro-facets (highlights fade out softly), a damp coat with mirror-like
    // puddles, and a slightly uneven surface.
    auto asphalt = make_shared<glossy>(make_shared<asphalt_color>(L), 0.09, 1.0, 1.5);
    asphalt->coat_tex = make_shared<asphalt_coat>();
    asphalt->roughness_tex = make_shared<asphalt_roughness>();
    asphalt->bump = make_shared<asphalt_bump>();
    asphalt->ggx = true;
    auto walk = make_shared<glossy>(make_shared<sidewalk_color>(), 0.22, 0.35, 1.5);
    auto curb = make_shared<lambertian>(color(0.55, 0.53, 0.50));
    auto lawn = make_shared<lambertian>(make_shared<stucco>(color(0.10, 0.20, 0.06)));
    auto wall = make_shared<lambertian>(make_shared<stucco>(color(0.95, 0.60, 0.52)));
    auto cap  = make_shared<lambertian>(color(0.90, 0.88, 0.84));
    auto city_floor = make_shared<lambertian>(color(0.08, 0.075, 0.07));

    double zlen = z_end - z_start;     // negative
    hittable_list& U = c.unbounded;
    auto q = [&](const point3& Q, const vec3& u, const vec3& v, shared_ptr<material> m) {
        U.add(make_shared<quad>(Q, u, v, m)); c.quads++;
    };

    // Main road (curb to curb) and the cross streets to the left.
    q(point3(-L.road_half - 0.25, 0, z_start), vec3(2 * L.road_half + 0.5, 0, 0), vec3(0, 0, zlen), asphalt);
    for (size_t i = 0; i < L.cross_z.size(); i++) {
        double cz = L.cross_z[i];
        q(point3(-400, 0, cz + L.cross_half), vec3(400 - L.road_half - 0.25, 0, 0), vec3(0, 0, -2 * L.cross_half), asphalt);
    }

    // Left sidewalk, block by block (open at the cross streets).
    std::vector<double> cuts;
    cuts.push_back(z_start);
    for (size_t i = 0; i < L.cross_z.size(); i++) {
        cuts.push_back(L.cross_z[i] + L.cross_half);
        cuts.push_back(L.cross_z[i] - L.cross_half);
    }
    cuts.push_back(z_end);
    for (size_t k = 0; k + 1 < cuts.size(); k += 2) {
        double za = cuts[k], zb = cuts[k + 1];
        q(point3(-L.road_half - 0.25, SIDEWALK_Y, za), vec3(FACADE_X + L.road_half + 0.25, 0, 0), vec3(0, 0, zb - za), walk);
        // curb face
        q(point3(-L.road_half - 0.25, 0, za), vec3(0, SIDEWALK_Y, 0), vec3(0, 0, zb - za), curb);
        // the block behind the buildings (under them, also seen through alleys)
        q(point3(-400, SIDEWALK_Y - 0.01, za), vec3(400 + FACADE_X, 0, 0), vec3(0, 0, zb - za), city_floor);
        // ends of the sidewalk at the cross streets
        q(point3(-L.road_half - 0.25, 0, za), vec3(FACADE_X + L.road_half + 0.25, 0, 0), vec3(0, SIDEWALK_Y, 0), curb);
        q(point3(-L.road_half - 0.25, 0, zb), vec3(FACADE_X + L.road_half + 0.25, 0, 0), vec3(0, SIDEWALK_Y, 0), curb);
    }

    // Right sidewalk (promenade), curb, lawn of the beach park, sea wall.
    q(point3(L.road_half + 0.25, SIDEWALK_Y, z_start), vec3(12.5 - L.road_half - 0.25, 0, 0), vec3(0, 0, zlen), walk);
    q(point3(L.road_half + 0.25, 0, z_start), vec3(0, SIDEWALK_Y, 0), vec3(0, 0, zlen), curb);
    q(point3(12.5, SIDEWALK_Y - 0.03, z_start), vec3(13.5, 0, 0), vec3(0, 0, zlen), lawn);
    q(point3(26.0, 0, z_start), vec3(0, 0.55, 0), vec3(0, 0, zlen), wall);
    q(point3(26.4, 0.0, z_start), vec3(0, 0.55, 0), vec3(0, 0, zlen), wall);
    q(point3(25.95, 0.55, z_start), vec3(0.5, 0, 0), vec3(0, 0, zlen), cap);

    // Beach: slopes gently into the sea.
    auto sand = make_shared<glossy>(make_shared<sand_color>(L.shore_x), 0.06, 1.0, 1.33);
    sand->coat_tex = make_shared<sand_coat>(L.shore_x);
    double slope = (0.4) / (L.shore_x - 26.4);           // y = 0.05 at the wall, -0.35 at the shore
    q(point3(26.4, 0.05, z_start + 600), vec3(200, -200 * slope, 0), vec3(0, 0, zlen - 600), sand);

    // The sea.
    auto sea = make_shared<glossy>(make_shared<sea_color>(L.shore_x), 0.004, 1.0, 1.33);
    sea->bump = make_shared<sea_waves>();
    q(point3(L.shore_x - 25, -0.35, 4000), vec3(12000, 0, 0), vec3(0, 0, -14000), sea);

    // Far ground on the city side (beyond the buildings, to the horizon) and beyond the end
    // of the boulevard.
    q(point3(-9000, -0.02, 4000), vec3(8600, 0, 0), vec3(0, 0, -14000), city_floor);
    q(point3(-400, -0.02, z_end), vec3(400 + L.shore_x - 25, 0, 0), vec3(0, 0, -10000 - z_end), city_floor);
}

// Polished stone in front of a hotel entrance.
inline void entrance_stone(ctx& c, double z_center, double width) {
    auto stone = make_shared<glossy>(make_shared<terrazzo_color>(), 0.005, 1.0, 1.6);
    c.add_quad(point3(FACADE_X, SIDEWALK_Y + 0.004, z_center + width / 2), vec3(3.2, 0, 0),
               vec3(0, 0, -width), stone);
}


// =============================================================================================
// HOTELS
// =============================================================================================
struct hotel_spec {
    double z_near = 0, z_far = -20;     // z_near > z_far
    int    floors = 4;
    double depth = 18;
    color  wall = color(0.9, 0.6, 0.65), trim = color(0.92, 0.9, 0.86);
    color  neon_a = color(14, 1.2, 5.5), neon_b = color(1.0, 9.0, 13.0);
    std::string name = "HOTEL";
    std::string blade_text;             // vertical sign ("" = none)
    int    style = 0;                   // 0 classic, 1 streamline
    bool   rounded = false;             // streamline: rounded near corner
    bool   roof_sign = true;
    bool   balconies = false;
    bool   awning = true;
    color  awning_color = color(0.1, 0.5, 0.6);
};

inline void shop_windows(ctx& c, double z_a, double z_b) {
    // z_a > z_b. Shop windows (with rooms behind the glass, see interior_window) in chrome frames.
    auto chrome = make_shared<metal>(color(0.85, 0.86, 0.88), 0.08);
    double len = z_a - z_b;
    int n = std::max(1, int(len / 3.2));
    double w = len / n;
    for (int k = 0; k < n; k++) {
        double za = z_a - k * w;
        point3 Q(FACADE_X + 0.03, 0.45, za - 0.1);
        vec3 U(0, 0, -(w - 0.2)), V(0, 3.0, 0);
        c.add_quad(Q, U, V, make_shared<interior_window>(Q, U, V, 0, c.rnd_int(0, 1000000), 0.85));
        c.rod(point3(FACADE_X + 0.06, 0.4, za), point3(FACADE_X + 0.06, 3.5, za), 0.05, chrome);
    }
    c.rod(point3(FACADE_X + 0.06, 3.5, z_a), point3(FACADE_X + 0.06, 3.5, z_b), 0.05, chrome);
    c.rod(point3(FACADE_X + 0.06, 0.4, z_a), point3(FACADE_X + 0.06, 0.4, z_b), 0.05, chrome);
}

inline void awning(ctx& c, double z_a, double z_b, const color& col) {
    auto m = make_shared<lambertian>(make_shared<stripes>(col, color(0.92, 0.90, 0.86), (z_a - z_b) / 0.55));
    c.add_quad(point3(FACADE_X, 4.05, z_a), vec3(0, 0, z_b - z_a), vec3(1.9, -0.55, 0), m);
    // valance
    c.add_quad(point3(FACADE_X + 1.9, 3.5, z_a), vec3(0, 0, z_b - z_a), vec3(0, -0.3, 0), m);
}

// Vertical blade sign facing +z (towards the viewer looking down the street).
inline void blade_sign(ctx& c, double z, double y_top, const std::string& text, const color& a,
                       const color& b) {
    double lh = 0.95;                                    // letter height
    double board_w = 1.75;
    double board_h = text.size() * lh * 1.3 + 0.7;
    auto board = make_shared<glossy>(color(0.015, 0.015, 0.02), 0.05, 1.0);
    point3 lo(FACADE_X + 0.05, y_top - board_h, z - 0.14), hi(FACADE_X + 0.05 + board_w, y_top, z + 0.14);
    c.add_box(lo, hi, board);
    auto steel = make_shared<metal>(color(0.6, 0.6, 0.62), 0.2);
    c.rod(point3(FACADE_X, y_top - 0.4, z), point3(FACADE_X + 0.1, y_top - 0.4, z), 0.06, steel);
    double lx = FACADE_X + 0.05 + (board_w - lh * 4 / 6) / 2;
    neon_text(c, text, point3(lx, y_top - 0.35, z + 0.2), vec3(1, 0, 0), vec3(0, 1, 0), lh, a, 0.04, true);
    std::vector<point3> border;
    double zz = z + 0.2;
    border.push_back(point3(lo.x() + 0.08, lo.y() + 0.08, zz));
    border.push_back(point3(hi.x() - 0.08, lo.y() + 0.08, zz));
    border.push_back(point3(hi.x() - 0.08, hi.y() - 0.08, zz));
    border.push_back(point3(lo.x() + 0.08, hi.y() - 0.08, zz));
    c.neon_polyline(border, 0.03, b, true);
    // Star on top.
    neon_text(c, "*", point3(lx - 0.1, y_top + 0.15, z), vec3(1, 0, 0), vec3(0, 1, 0), 0.8, b, 0.035);
}

// Rooftop sign facing +z, standing on a steel frame.
inline void roof_sign(ctx& c, double z, double y_roof, double x_center, double max_w,
                      const std::string& text, const color& col) {
    double h = std::min(2.6, max_w / (text.size() * 0.9 + 0.1));
    double w = text_width(text, h);
    point3 o(x_center - w / 2, y_roof + 0.9, z);
    auto steel = make_shared<metal>(color(0.35, 0.35, 0.37), 0.35);
    for (int k = 0; k <= 4; k++) {
        double x = o.x() + w * k / 4.0;
        c.rod(point3(x, y_roof, z - 0.4), point3(x, y_roof + h + 1.0, z - 0.4), 0.05, steel);
    }
    c.rod(point3(o.x() - 0.2, y_roof + 0.6, z - 0.4), point3(o.x() + w + 0.2, y_roof + 0.6, z - 0.4), 0.05, steel);
    c.rod(point3(o.x() - 0.2, y_roof + h + 1.0, z - 0.4), point3(o.x() + w + 0.2, y_roof + h + 1.0, z - 0.4), 0.05, steel);
    neon_text(c, text, o, vec3(1, 0, 0), vec3(0, 1, 0), h, col, std::max(0.05, 0.022 * h));
}

inline void deco_hotel(ctx& c, const hotel_spec& h) {
    const double X0 = FACADE_X, D = h.depth;
    const double y_shop = 4.2, fh = 3.2;
    const double H = y_shop + h.floors * fh + 1.0;
    const double width = h.z_near - h.z_far;

    auto wallm = make_shared<lambertian>(make_shared<stucco>(h.wall));
    auto trimm = make_shared<lambertian>(make_shared<stucco>(h.trim));
    auto dark_glass = make_shared<glossy>(color(0.008, 0.012, 0.02), 0.0, 1.0, 1.52);
    auto chrome = make_shared<metal>(color(0.9, 0.9, 0.92), 0.02);

    double R = h.rounded ? std::min(6.0, width * 0.3) : 0.0;

    // ---- street side path ----------------------------------------------------------------
    std::vector<path_pt> path;
    if (h.rounded) {
        path_pt a = {X0 - D + 1.5, h.z_near, 0, 1};
        path.push_back(a);
        const int AS = 18;
        for (int k = 0; k <= AS; k++) {
            double ang = pi / 2 * (1 - double(k) / AS);         // 90 deg (+z) .. 0 deg (+x)
            path_pt p = {X0 - R + R * std::cos(ang), h.z_near - R + R * std::sin(ang), std::cos(ang), std::sin(ang)};
            path.push_back(p);
        }
    } else {
        path_pt a = {X0, h.z_near, 1, 0};
        path.push_back(a);
    }
    path_pt e = {X0, h.z_far, 1, 0};
    path.push_back(e);

    // ---- body --------------------------------------------------------------------------------
    mesh_builder body;
    int mwall = body.add_material(wallm), mtrim = body.add_material(trimm);
    int mglass = body.add_material(dark_glass);
    {
        // Closed footprint: the path + the back of the building.
        std::vector<path_pt> loop = path;
        path_pt b1 = {X0 - D, h.z_far, 0, -1}, b2 = {X0 - D, h.z_near, -1, 0};
        loop.push_back(b1);
        loop.push_back(b2);
        loop.push_back(path[0]);
        band(body, loop, 0, H, 0, mwall);
        // Roof (fan from the middle; the footprint is convex).
        double cx = 0, cz = 0;
        for (size_t i = 0; i + 1 < loop.size(); i++) { cx += loop[i].x; cz += loop[i].z; }
        cx /= (loop.size() - 1); cz /= (loop.size() - 1);
        int ci = body.add_vertex(point3(cx, H, cz));
        int first = int(body.pos.size());
        for (size_t i = 0; i < loop.size(); i++) body.add_vertex(point3(loop[i].x, H, loop[i].z));
        for (size_t i = 0; i + 1 < loop.size(); i++) body.add_tri(ci, first + int(i), first + int(i) + 1, mtrim);
    }

    // Parapet cap.
    slab(body, path, H - 0.25, H, 0.35, mtrim);

    if (h.style == 1) {
        // ---- streamline: ribbon windows and ledges wrapping the corner -----------------------
        for (int f = 0; f < h.floors; f++) {
            double y = y_shop + f * fh;
            int mg = mglass;
            if (c.rnd() < 0.35) {
                color em = color(1.8, 1.25, 0.7) * c.rnd(0.4, 1.0);
                mg = body.add_material(make_shared<glossy_emissive>(color(0.01, 0.01, 0.012), 0.0, em));
            }
            band(body, path, y + 0.85, y + 2.35, 0.03, mg);
            slab(body, path, y + 2.5, y + 2.68, 0.55, mtrim);
            // Mullions.
            std::vector<point3> lo = path_points(path, y + 0.85, 0.06), hi = path_points(path, y + 2.35, 0.06);
            double acc = 0;
            for (size_t i = 0; i + 1 < lo.size(); i++) {
                double seg = (lo[i + 1] - lo[i]).length();
                int n = int((acc + seg) / 1.6) - int(acc / 1.6);
                for (int k = 1; k <= n; k++) {
                    double t = (1.6 * (int(acc / 1.6) + k) - acc) / seg;
                    point3 a = lo[i] + t * (lo[i + 1] - lo[i]), b = hi[i] + t * (hi[i + 1] - hi[i]);
                    c.rod(a, b, 0.035, trimm);
                }
                acc += seg;
            }
        }
        slab(body, path, y_shop - 0.25, y_shop - 0.05, 0.9, mtrim);   // canopy over the shops
        // Neon following the building line.
        c.neon_polyline(path_points(path, H - 0.55, 0.40), 0.055, h.neon_a);
        c.neon_polyline(path_points(path, y_shop - 0.42, 0.95), 0.05, h.neon_b);
        // Round tower with neon rings on the corner.
        if (h.rounded) {
            point3 tc(X0 - R, H, h.z_near - R);
            double tr = R * 0.75;
            mesh_builder tw;
            int mt = tw.add_material(wallm), mt2 = tw.add_material(trimm);
            std::vector<point3> cs; std::vector<double> rs;
            cs.push_back(tc); rs.push_back(tr);
            cs.push_back(tc + vec3(0, 3.2, 0)); rs.push_back(tr);
            tw.add_tube(cs, rs, 40, mt);
            cs.clear(); rs.clear();
            cs.push_back(tc + vec3(0, 3.2, 0)); rs.push_back(tr * 0.7);
            cs.push_back(tc + vec3(0, 5.2, 0)); rs.push_back(tr * 0.7);
            tw.add_tube(cs, rs, 40, mt2);
            tw.add_disk(tc + vec3(0, 3.2, 0), vec3(0, 1, 0), tr, 40, mt2);
            tw.add_disk(tc + vec3(0, 5.2, 0), vec3(0, 1, 0), tr * 0.7, 40, mt2);
            c.add_mesh(tw, true);
            for (int k = 0; k < 3; k++) {
                double y = H + 0.8 + k * 0.9;
                std::vector<point3> ring;
                for (int j = 0; j <= 32; j++) {
                    double a = 2 * pi * j / 32;
                    ring.push_back(tc + vec3((tr + 0.08) * std::cos(a), y - H, (tr + 0.08) * std::sin(a)));
                }
                c.neon_polyline(ring, 0.045, k == 1 ? h.neon_b : h.neon_a);
            }
            c.rod(tc + vec3(0, 5.2, 0), tc + vec3(0, 11.0, 0), 0.08, chrome);
            point3 tip = tc + vec3(0, 11.0, 0);
            c.neon(tip, tip + vec3(0, 0.001, 0), 0.22, h.neon_b);
        }
    } else {
        // ---- classic: window grid, eyebrows, pilasters, stepped parapet -------------------
        int cols = std::max(2, int((width - 2.0) / 3.0));
        double pitch = (width - 2.0) / cols;
        for (int f = 0; f < h.floors; f++) {
            double y = y_shop + f * fh;
            for (int k = 0; k < cols; k++) {
                double zc = h.z_near - 1.0 - pitch * (k + 0.5);
                double ww = std::min(1.6, pitch - 0.9);
                point3 Q(X0 + 0.02, y + 0.75, zc + ww / 2);
                vec3 U(0, 0, -ww), V(0, 1.75, 0);
                c.add_quad(Q, U, V, make_shared<interior_window>(Q, U, V, 1, c.rnd_int(0, 1000000), 0.35));
                // Eyebrow sun shade above the window.
                c.add_box(point3(X0, y + 2.62, zc - ww / 2 - 0.3), point3(X0 + 0.55, y + 2.74, zc + ww / 2 + 0.3), trimm);
                // Glass balcony on some floors.
                if (h.balconies && f > 0 && (k % 2 == 0)) {
                    auto railing = make_shared<thin_glass>(color(0.85, 0.95, 0.95));
                    double bz0 = zc + ww / 2 + 0.35, bz1 = zc - ww / 2 - 0.35;
                    c.add_box(point3(X0, y - 0.05, bz1), point3(X0 + 1.3, y + 0.12, bz0), trimm);
                    c.add_quad(point3(X0 + 1.28, y + 0.12, bz0), vec3(0, 0, bz1 - bz0), vec3(0, 0.95, 0), railing);
                    c.add_quad(point3(X0, y + 0.12, bz0), vec3(1.28, 0, 0), vec3(0, 0.95, 0), railing);
                    c.add_quad(point3(X0, y + 0.12, bz1), vec3(1.28, 0, 0), vec3(0, 0.95, 0), railing);
                    c.rod(point3(X0 + 1.28, y + 1.1, bz0), point3(X0 + 1.28, y + 1.1, bz1), 0.035, chrome);
                }
            }
        }
        // Pilasters at the ends and around the center.
        double zmid = 0.5 * (h.z_near + h.z_far);
        double pz[4] = {h.z_near - 0.5, h.z_far + 0.5, zmid + 1.6, zmid - 1.6};
        for (int k = 0; k < 4; k++) {
            double top_y = (k >= 2) ? H + 2.6 : H;
            c.add_box(point3(X0, y_shop, pz[k] - 0.3), point3(X0 + 0.35, top_y, pz[k] + 0.3), trimm);
        }
        // Raised center of the parapet with vertical neon.
        c.add_box(point3(X0 - 3.0, H - 0.2, zmid - 1.6), point3(X0 + 0.2, H + 2.5, zmid + 1.6), wallm);
        c.add_box(point3(X0 - 3.1, H + 2.5, zmid - 1.9), point3(X0 + 0.3, H + 2.8, zmid + 1.9), trimm);
        c.neon(point3(X0 + 0.42, y_shop + 0.3, zmid + 1.6), point3(X0 + 0.42, H + 2.3, zmid + 1.6), 0.05, h.neon_b);
        c.neon(point3(X0 + 0.42, y_shop + 0.3, zmid - 1.6), point3(X0 + 0.42, H + 2.3, zmid - 1.6), 0.05, h.neon_b);
        c.neon(point3(X0 + 0.42, H - 0.5, h.z_near - 0.8), point3(X0 + 0.42, H - 0.5, h.z_far + 0.8), 0.05, h.neon_a);
        // Name of the hotel on the facade, above the shops.
        double th = 1.1;
        double tw = text_width(h.name, th);
        if (tw < width - 4) {
            // On the facade (x plane), reading towards -z for someone on the street.
            neon_text(c, h.name, point3(X0 + 0.12, y_shop - 1.45, zmid + tw / 2), vec3(0, 0, -1),
                      vec3(0, 1, 0), th, h.neon_a, 0.045);
        }
        // Thin ledge over the shops.
        c.add_box(point3(X0, y_shop - 0.35, h.z_far), point3(X0 + 0.7, y_shop - 0.15, h.z_near), trimm);
    }
    c.add_mesh(body, true);

    // ---- ground floor ------------------------------------------------------------------------
    double shop_start = h.rounded ? h.z_near - R - 0.5 : h.z_near - 0.8;
    shop_windows(c, shop_start, h.z_far + 0.8);
    if (h.awning && h.style == 0) awning(c, shop_start - 1.0, h.z_far + 2.0, h.awning_color);
    if (h.style == 0 || c.rnd() < 0.5) entrance_stone(c, 0.5 * (h.z_near + h.z_far), 5.0);

    if (!h.blade_text.empty()) {
        double zb = h.z_near - (h.rounded ? R + 2.0 : 1.6);
        blade_sign(c, zb, std::min(H + 1.5, H - 0.5 + 2.0), h.blade_text, h.neon_a, h.neon_b);
    }
    if (h.roof_sign && h.style == 0)
        roof_sign(c, h.z_near - 2.5, H, X0 - D / 2, D - 3, h.name, h.neon_b);
}


// =============================================================================================
// MIRROR TOWERS
// =============================================================================================
inline void mirror_tower_box(ctx& c, double x0, double x1, double z0, double z1, double height,
                             const color& tint, const color& crown) {
    // x0 < x1, z0 < z1
    double pw = 1.7, ph = 3.6;
    auto facade_x = make_shared<curtain_wall>(tint, (z1 - z0) / pw, height / ph);
    auto facade_z = make_shared<curtain_wall>(tint, (x1 - x0) / pw, height / ph);
    c.add_quad(point3(x1, 0, z1), vec3(0, 0, z0 - z1), vec3(0, height, 0), facade_x);   // +x face
    c.add_quad(point3(x0, 0, z0), vec3(0, 0, z1 - z0), vec3(0, height, 0), facade_x);   // -x face
    c.add_quad(point3(x0, 0, z1), vec3(x1 - x0, 0, 0), vec3(0, height, 0), facade_z);   // +z face
    c.add_quad(point3(x1, 0, z0), vec3(x0 - x1, 0, 0), vec3(0, height, 0), facade_z);   // -z face
    auto roof = make_shared<lambertian>(color(0.05, 0.05, 0.06));
    c.add_quad(point3(x0, height, z0), vec3(x1 - x0, 0, 0), vec3(0, 0, z1 - z0), roof);
    // Crown: neon line around the top.
    std::vector<point3> ring;
    ring.push_back(point3(x0 - 0.2, height - 1.0, z1 + 0.2));
    ring.push_back(point3(x1 + 0.2, height - 1.0, z1 + 0.2));
    ring.push_back(point3(x1 + 0.2, height - 1.0, z0 - 0.2));
    ring.push_back(point3(x0 - 0.2, height - 1.0, z0 - 0.2));
    c.neon_polyline(ring, 0.18, crown, true);
    // Antenna with a red light.
    point3 a((x0 + x1) / 2, height, (z0 + z1) / 2);
    auto steel = make_shared<metal>(color(0.5, 0.5, 0.52), 0.3);
    c.rod(a, a + vec3(0, 22, 0), 0.25, steel);
    c.neon(a + vec3(0, 22, 0), a + vec3(0, 22.01, 0), 0.6, color(16, 0.5, 0.3));
}

inline void mirror_tower_round(ctx& c, const point3& center, double radius, double height,
                               const color& tint, const color& crown) {
    double circ = 2 * pi * radius;
    auto facade = make_shared<curtain_wall>(tint, circ / 1.7, height / 3.6);
    mesh_builder mb;
    int mf = mb.add_material(facade);
    const int SIDES = 120;
    mb.add_grid(2, SIDES, true,
        [&](int i, int j) {
            double a = 2 * pi * j / SIDES;
            return center + vec3(radius * std::cos(a), i == 0 ? 0 : height, radius * std::sin(a));
        },
        [&](int, int) { return mf; });
    c.add_mesh(mb, true);
    mesh_builder cap;
    int mc = cap.add_material(make_shared<lambertian>(color(0.05, 0.05, 0.06)));
    cap.add_disk(center + vec3(0, height, 0), vec3(0, 1, 0), radius, SIDES, mc);
    c.add_mesh(cap, false);
    for (int k = 0; k < 2; k++) {
        std::vector<point3> ring;
        double y = height - 1.2 - k * 4.0;
        for (int j = 0; j <= 64; j++) {
            double a = 2 * pi * j / 64;
            ring.push_back(center + vec3((radius + 0.3) * std::cos(a), y, (radius + 0.3) * std::sin(a)));
        }
        c.neon_polyline(ring, 0.2, crown);
    }
}


// =============================================================================================
// SKYLINE far away at the end of the boulevard
// =============================================================================================
inline void skyline(ctx& c, double z_from, double z_to, double x_from, double x_to, int count) {
    for (int k = 0; k < count; k++) {
        double w = c.rnd(25, 55), d = c.rnd(25, 55), hgt = c.rnd(50, 230);
        double x = c.rnd(x_from, x_to), z = c.rnd(z_to, z_from);
        color wall = color(0.06, 0.06, 0.075) * c.rnd(0.7, 1.3);
        auto m1 = make_shared<skyline_facade>(wall, d / 3.0, hgt / 3.6, c.rnd(0.15, 0.4), k * 2 + 1);
        auto m2 = make_shared<skyline_facade>(wall, w / 3.0, hgt / 3.6, c.rnd(0.15, 0.4), k * 2 + 2);
        c.add_quad(point3(x + w, 0, z + d), vec3(0, 0, -d), vec3(0, hgt, 0), m1);
        c.add_quad(point3(x, 0, z), vec3(0, 0, d), vec3(0, hgt, 0), m1);
        c.add_quad(point3(x, 0, z + d), vec3(w, 0, 0), vec3(0, hgt, 0), m2);
        c.add_quad(point3(x, hgt, z), vec3(w, 0, 0), vec3(0, 0, d), make_shared<lambertian>(wall));
        if (c.rnd() < 0.5)
            c.neon(point3(x + w / 2, hgt, z + d / 2), point3(x + w / 2, hgt + 0.01, z + d / 2), 0.9, color(16, 0.6, 0.3));
    }
}


// =============================================================================================
// CITY BLOCKS behind the hotels: plain mid-rise buildings with lit windows on a grid of
// streets, so the city goes on when it is seen from above or through the cross streets.
// The cells next to the cross streets and around the mirror towers stay empty.
// =============================================================================================
inline void city_blocks(ctx& c, const street_layout& L, double x_from, double x_to,
                        double z_from, double z_to) {
    const double cell = 34;
    // Footprints of the mirror towers (with a margin): x0, x1, z0, z1.
    const double keep_free[3][4] = {{-86, -44, -156, -112}, {-156, -112, -66, -14}, {-99, -45, -327, -273}};
    const color tones[6] = {color(0.62, 0.45, 0.42), color(0.45, 0.52, 0.50), color(0.60, 0.53, 0.42),
                            color(0.48, 0.45, 0.56), color(0.58, 0.56, 0.52), color(0.40, 0.42, 0.46)};
    int seed = 500;
    for (double x1 = x_from; x1 > x_to; x1 -= cell) {
        for (double z1 = z_from; z1 > z_to; z1 -= cell) {
            double w = c.rnd(16, 27), d = c.rnd(16, 27);
            double x = x1 - c.rnd(3, cell - w - 3) - w, z = z1 - c.rnd(3, cell - d - 3) - d;
            bool inner = x1 > -110;   // the first rows behind the hotels are lower
            double hgt = inner ? c.rnd(12, 38) : c.rnd(18, 85);
            color wall = tones[c.rnd_int(0, 5)] * c.rnd(0.75, 1.15);
            double lit = c.rnd(0.10, 0.32);
            bool skip = false;
            for (size_t i = 0; i < L.cross_z.size(); i++)
                if (z < L.cross_z[i] + L.cross_half + 4 && z + d > L.cross_z[i] - L.cross_half - 4) skip = true;
            for (int t = 0; t < 3; t++)
                if (x < keep_free[t][1] && x + w > keep_free[t][0] && z < keep_free[t][3] && z + d > keep_free[t][2])
                    skip = true;
            if (skip) continue;
            auto m1 = make_shared<skyline_facade>(wall, d / 3.0, hgt / 3.4, lit, seed++);
            auto m2 = make_shared<skyline_facade>(wall, w / 3.0, hgt / 3.4, lit, seed++);
            c.add_quad(point3(x + w, 0, z + d), vec3(0, 0, -d), vec3(0, hgt, 0), m1);
            c.add_quad(point3(x, 0, z), vec3(0, 0, d), vec3(0, hgt, 0), m1);
            c.add_quad(point3(x, 0, z + d), vec3(w, 0, 0), vec3(0, hgt, 0), m2);
            c.add_quad(point3(x + w, 0, z), vec3(-w, 0, 0), vec3(0, hgt, 0), m2);
            c.add_quad(point3(x, hgt, z), vec3(w, 0, 0), vec3(0, 0, d), make_shared<lambertian>(wall * 0.6));
        }
    }
}

}  // namespace nc


#endif
