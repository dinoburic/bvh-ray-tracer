#ifndef LIGHTS_H
#define LIGHTS_H
//==============================================================================================
// TUBE LIGHTS: the list of neon tubes and lamps that the path tracer samples directly.
//
// A scene with thousands of small, bright neon tubes is hopeless for a plain path tracer: a
// diffuse bounce only rarely hits a thin tube, so walls and the street next to a sign are
// covered with bright dots. With light sampling, every diffuse hit also picks one tube and
// sends a shadow ray to it ("next event estimation").
//
// Picking the tube: there can be thousands, and most are far away or behind the surface.
// We use resampled importance sampling (RIS, the idea behind ReSTIR): draw M candidates from a
// cheap distribution, estimate the contribution of each without a shadow ray, keep one
// candidate with probability proportional to that estimate, and trace a single shadow ray to
// it. The weights make the result unbiased, and nearby bright tubes are chosen far more often
// than distant ones.
//
// Long tubes are cut into pieces of at most `max_piece` metres (only in this list, the capsule
// that is drawn stays whole). A 3 m tube 10 cm above the street is very bright right below it
// and much darker 1 m away; estimating it from one random point would be very noisy, while the
// pieces let the sampling prefer the closest part.
//
// Light grid: the candidates are drawn from a table of the grid cell the shading point is in
// (cells a few metres wide, two layers in height). For every cell the `per_cell` most important
// tubes are found, importance = power / (d^2 + r0^2) with d = the shortest distance from the
// cell box to the tube (an upper bound for any point of the cell, like in light trees), and
// stored with their probabilities. Tubes inside or next to the cell (the lights of a car, a
// lamp right above the sidewalk) are thus drawn very often wherever the point is in the cell. To stay unbiased
// (every tube must keep a nonzero probability) a candidate comes from the cell table with
// probability `cell_share` and from the global power table otherwise; its probability is the
// mix of both. This is a simple form of the light grids of game engines and of ReGIR. Points
// outside the grid use only the power table. All tables are flat arrays, easy to copy to a GPU.
//
// A tube is treated as a thin line light: seen from distance d, a piece ds of a tube of radius
// r covers a solid angle of about 2 r sin(phi) ds / d^2, where phi is the angle between the
// tube and the direction to it, plus the round ends (cap_area / d^2).
//==============================================================================================

#include "rtweekend.h"

#include <algorithm>
#include <vector>


struct tube_light {
    point3 a, b;          // ends of the axis
    double radius;
    color  radiance;      // emitted radiance (the same as the material of the capsule)
    double cap_area;      // projected area of the round ends that belong to this piece
};


class tube_light_list {
    friend class ::gpu_exporter;   // copies the data into flat arrays for the GPU (gpu/gpu_export.h)
  public:
    std::vector<tube_light> lights;
    double max_piece  = 0.6;      // longest piece a tube is cut into (m)
    int    per_cell   = 192;      // tubes stored in the table of one grid cell
    double cell_share = 0.85;     // probability of drawing a candidate from the cell table

    void add(const point3& a, const point3& b, double radius, const color& radiance) {
        double len = (b - a).length();
        int n = std::max(1, int(std::ceil(len / max_piece)));
        for (int i = 0; i < n; i++) {
            point3 p0 = a + (b - a) * (double(i) / n), p1 = a + (b - a) * (double(i + 1) / n);
            double caps = (i == 0 ? 0.5 : 0.0) + (i == n - 1 ? 0.5 : 0.0);
            tube_light l = {p0, p1, radius, radiance, caps * pi * radius * radius};
            lights.push_back(l);
        }
        cdf.clear();
    }

    bool empty() const { return lights.empty(); }
    size_t size() const { return lights.size(); }

    static double power(const tube_light& l) {
        return luminance(l.radiance) * (2 * l.radius * (l.b - l.a).length() + l.cap_area);
    }

    // Builds the table for choosing a light in proportion to its power. Called once after the
    // scene is built (before rendering, so the list is read-only while threads render).
    void finalize() {
        cdf.resize(lights.size());
        pglob.resize(lights.size());
        double sum = 0;
        for (size_t i = 0; i < lights.size(); i++) {
            sum += power(lights[i]);
            cdf[i] = sum;
        }
        total = sum;
        for (size_t i = 0; i < lights.size(); i++)
            pglob[i] = (cdf[i] - (i == 0 ? 0.0 : cdf[i - 1])) / total;
    }

    // Light grid over x in [x0, x1], z in [z0, z1] (cells of `cell` metres), two layers split
    // at height y_split. Call after finalize().
    void build_grid(double x0_, double x1_, double z0_, double z1_, double cell_, double y_split_) {
        gx0 = x0_; gz0 = z0_; gcell = cell_; gy_split = y_split_;
        gnx = std::max(1, int(std::ceil((x1_ - x0_) / cell_)));
        gnz = std::max(1, int(std::ceil((z1_ - z0_) / cell_)));
        const size_t n = lights.size();
        K = std::min(size_t(per_cell), n);
        const size_t cells = size_t(gnx) * gnz * 2;
        gidx.assign(cells * K, 0);
        gcdf.assign(cells * K, 0.0f);
        const double r0sq = 0.5 * 0.5;
        std::vector<double> imp(n);
        std::vector<int> order(n);
        for (int layer = 0; layer < 2; layer++) {
            double y0 = layer == 0 ? -1.0 : y_split_, y1 = layer == 0 ? y_split_ : 1000.0;
            for (int iz = 0; iz < gnz; iz++) {
                for (int ix = 0; ix < gnx; ix++) {
                    point3 lo(gx0 + ix * cell_, y0, gz0 + iz * cell_);
                    point3 hi(lo.x() + cell_, y1, lo.z() + cell_);
                    for (size_t k = 0; k < n; k++) {
                        const tube_light& l = lights[k];
                        point3 mid = 0.5 * (l.a + l.b);
                        double d = std::fmax(0.0, std::sqrt(dist2_to_box(mid, lo, hi)) - 0.5 * (l.b - l.a).length());
                        imp[k] = power(l) / (d * d + r0sq);
                        order[k] = int(k);
                    }
                    // The K most important tubes, then sorted by index (for the look-up in
                    // pick_at) with their cumulative probabilities.
                    std::nth_element(order.begin(), order.begin() + (K - 1), order.end(),
                                     [&](int a, int b) { return imp[size_t(a)] > imp[size_t(b)]; });
                    std::sort(order.begin(), order.begin() + K);
                    size_t base = cell_index(ix, iz, layer) * K;
                    double sum = 0;
                    for (size_t j = 0; j < K; j++) sum += imp[size_t(order[j])];
                    double acc = 0;
                    for (size_t j = 0; j < K; j++) {
                        acc += imp[size_t(order[j])];
                        gidx[base + j] = order[j];
                        gcdf[base + j] = float(acc / sum);
                    }
                    gcdf[base + K - 1] = 1.0f;
                }
            }
        }
    }

    // Chooses a light for shading point p (see above). Returns its index and the probability it
    // had (the same whichever table it actually came from).
    int pick_at(const point3& p, double xi, double& prob) const {
        if (gcdf.empty()) return pick(xi, prob);
        int ix = int(std::floor((p.x() - gx0) / gcell)), iz = int(std::floor((p.z() - gz0) / gcell));
        if (ix < 0 || iz < 0 || ix >= gnx || iz >= gnz) return pick(xi, prob);
        int layer = p.y() < gy_split ? 0 : 1;
        const size_t base = cell_index(ix, iz, layer) * K;
        const float* c = &gcdf[base];
        const int* idx = &gidx[base];
        int k;
        double p_cell;
        if (xi < cell_share) {
            float u = float(xi / cell_share);
            size_t j = size_t(std::upper_bound(c, c + K, u) - c);
            if (j >= K) j = K - 1;
            k = idx[j];
            p_cell = double(c[j]) - (j == 0 ? 0.0 : double(c[j - 1]));
        } else {
            double pg;
            k = pick((xi - cell_share) / (1 - cell_share), pg);
            const int* it = std::lower_bound(idx, idx + K, k);
            if (it != idx + K && *it == k) {
                size_t j = size_t(it - idx);
                p_cell = double(c[j]) - (j == 0 ? 0.0 : double(c[j - 1]));
            } else {
                p_cell = 0;
            }
        }
        prob = cell_share * p_cell + (1 - cell_share) * pglob[size_t(k)];
        if (prob <= 0) prob = 1e-12;
        return k;
    }

    // Chooses a light with probability power / total; returns its index and that probability.
    int pick(double xi, double& prob) const {
        double target = xi * total;
        size_t i = size_t(std::upper_bound(cdf.begin(), cdf.end(), target) - cdf.begin());
        if (i >= cdf.size()) i = cdf.size() - 1;
        prob = pglob[i];
        return int(i);
    }

    static double luminance(const color& c) {
        return 0.2126 * c.x() + 0.7152 * c.y() + 0.0722 * c.z();
    }

  private:
    std::vector<double> cdf, pglob;
    double total = 0;

    std::vector<int>   gidx;                 // per cell: the K tubes of its table (sorted)
    std::vector<float> gcdf;                 // per cell: their cumulative probabilities
    size_t K = 0;
    double gx0 = 0, gz0 = 0, gcell = 1, gy_split = 8;
    int    gnx = 0, gnz = 0;

    size_t cell_index(int ix, int iz, int layer) const {
        return (size_t(layer) * gnz + iz) * gnx + ix;
    }

    static double dist2_to_box(const point3& p, const point3& lo, const point3& hi) {
        double d2 = 0;
        for (int i = 0; i < 3; i++) {
            double v = p[i] < lo[i] ? lo[i] - p[i] : (p[i] > hi[i] ? p[i] - hi[i] : 0.0);
            d2 += v * v;
        }
        return d2;
    }
};


#endif
