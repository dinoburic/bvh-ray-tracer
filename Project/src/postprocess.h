#ifndef POSTPROCESS_H
#define POSTPROCESS_H
//==============================================================================================
// POST-PROCESSING OF THE RENDERED IMAGE, the way games do it (used by the neon coast scene).
//
// The path tracer produces linear radiance with a huge range: the sun disk and neon tubes are
// hundreds of times brighter than a wall in the shade. Clamping that to [0, 1] (what the book
// does) burns the sky to white and flattens the colors. Here:
//
//   1. exposure:  everything is multiplied by one factor, like the shutter time of a camera;
//   2. bloom:     the parts brighter than a threshold are blurred at several sizes and added
//                 back, so neon tubes and the sun glow as they do in a camera or in the eye;
//   3. contrast:  brightness is spread around middle gray (0.18) in a log scale, which
//                 deepens shadows and lifts highlights without changing hues;
//   4. tone map:  the ACES filmic curve (fit by S. Hill) maps [0, inf) smoothly to [0, 1),
//                 keeping highlights soft and colors saturated;
//   5. grading:   saturation and "split toning": dark parts get a slightly cool tint, bright
//                 parts a warm one (the teal-orange look of films and games);
//   6. vignette:  the corners are slightly darker;
//   7. sRGB:      the exact sRGB transfer curve.
//
// The result is written through write_color() of color.h, which takes the square root (gamma 2),
// so the function returns the SQUARE of the sRGB value; the bytes are then exactly sRGB.
// It is deterministic and works on the whole image after rendering, so the image stays bit for
// bit the same for any number of threads.
//==============================================================================================

#include "rtweekend.h"

#include <vector>


struct post_settings {
    bool   enabled         = false;
    double exposure        = 1.0;
    double bloom_strength  = 0.06;
    double bloom_threshold = 1.2;     // in exposed, linear units
    double vignette        = 0.22;
    double saturation      = 1.06;
    double contrast        = 1.0;
    color  shadow_tint     = color(1, 1, 1);
    color  highlight_tint  = color(1, 1, 1);
};


namespace post_detail {

inline color aces(const color& c) {
    // Input matrix (sRGB -> ACES-like space), RRT+ODT fit, output matrix.
    double r = 0.59719 * c.x() + 0.35458 * c.y() + 0.04823 * c.z();
    double g = 0.07600 * c.x() + 0.90834 * c.y() + 0.01566 * c.z();
    double b = 0.02840 * c.x() + 0.13383 * c.y() + 0.83777 * c.z();
    auto fit = [](double v) {
        double a = v * (v + 0.0245786) - 0.000090537;
        double d = v * (0.983729 * v + 0.4329510) + 0.238081;
        return a / d;
    };
    r = fit(r); g = fit(g); b = fit(b);
    double ro =  1.60475 * r - 0.53108 * g - 0.07367 * b;
    double go = -0.10208 * r + 1.10813 * g - 0.00605 * b;
    double bo = -0.00327 * r - 0.07276 * g + 1.07602 * b;
    auto cl = [](double v) { return v < 0 ? 0.0 : (v > 1 ? 1.0 : v); };
    return color(cl(ro), cl(go), cl(bo));
}

inline double srgb(double v) {
    return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
}

// Separable blur with a small Gaussian (radius 4) of a w x h image.
inline void blur(std::vector<color>& img, int w, int h) {
    static const double k[5] = {0.2270, 0.1945, 0.1216, 0.0540, 0.0162};
    std::vector<color> tmp(img.size());
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            color s = k[0] * img[size_t(y) * w + x];
            for (int i = 1; i < 5; i++) {
                int xa = x - i < 0 ? 0 : x - i, xb = x + i >= w ? w - 1 : x + i;
                s += k[i] * (img[size_t(y) * w + xa] + img[size_t(y) * w + xb]);
            }
            tmp[size_t(y) * w + x] = s;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            color s = k[0] * tmp[size_t(y) * w + x];
            for (int i = 1; i < 5; i++) {
                int ya = y - i < 0 ? 0 : y - i, yb = y + i >= h ? h - 1 : y + i;
                s += k[i] * (tmp[size_t(ya) * w + x] + tmp[size_t(yb) * w + x]);
            }
            img[size_t(y) * w + x] = s;
        }
}

// Bilinear sample of a w x h image at continuous pixel coordinates.
inline color sample(const std::vector<color>& img, int w, int h, double x, double y) {
    x = std::fmax(0.0, std::fmin(w - 1.0, x));
    y = std::fmax(0.0, std::fmin(h - 1.0, y));
    int x0 = int(x), y0 = int(y);
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    double fx = x - x0, fy = y - y0;
    color a = img[size_t(y0) * w + x0], b = img[size_t(y0) * w + x1];
    color c = img[size_t(y1) * w + x0], d = img[size_t(y1) * w + x1];
    return (1 - fy) * ((1 - fx) * a + fx * b) + fy * ((1 - fx) * c + fx * d);
}

}  // namespace post_detail


// Steps 3-7 for one pixel (x, y) of a width x height image whose exposed (and bloomed) linear
// color is c. Returns the final sRGB value in [0, 1]. Also used by `interactive`, which shows
// the accumulated image with the same look (without bloom, it needs the whole image).
inline color grade_pixel(color c, int x, int y, int width, int height, const post_settings& ps) {
    using namespace post_detail;
    if (ps.contrast != 1.0) {
        double l0 = 0.2126 * c.x() + 0.7152 * c.y() + 0.0722 * c.z();
        if (l0 > 1e-6) c = c * std::pow(l0 / 0.18, ps.contrast - 1.0);
    }
    c = aces(c);
    double lum = 0.2126 * c.x() + 0.7152 * c.y() + 0.0722 * c.z();
    c = color(lum, lum, lum) + ps.saturation * (c - color(lum, lum, lum));
    double w = lum <= 0.04 ? 0.0 : lum >= 0.6 ? 1.0 : (lum - 0.04) / 0.56;
    w = w * w * (3 - 2 * w);
    c = c * ((1 - w) * ps.shadow_tint + w * ps.highlight_tint);
    double dx = (x + 0.5) / width - 0.5, dy = (y + 0.5) / height - 0.5;
    double r2 = (dx * dx + dy * dy) * 2.0;           // 1 at the corners
    double v = 1 - ps.vignette * r2 * r2;
    c = v * c;
    return color(srgb(std::fmax(0.0, std::fmin(1.0, c.x()))),
                 srgb(std::fmax(0.0, std::fmin(1.0, c.y()))),
                 srgb(std::fmax(0.0, std::fmin(1.0, c.z()))));
}


inline void postprocess(std::vector<color>& image, int width, int height, const post_settings& ps) {
    using namespace post_detail;
    if (!ps.enabled) return;
    const size_t n = size_t(width) * height;

    for (size_t i = 0; i < n; i++) image[i] = ps.exposure * image[i];

    // --- bloom: bright parts, blurred at 5 sizes (each level half the size of the previous).
    if (ps.bloom_strength > 0) {
        std::vector<color> bloom(n, color(0, 0, 0));
        std::vector<color> level(n);
        for (size_t i = 0; i < n; i++) {
            color c = image[i];
            double lum = 0.2126 * c.x() + 0.7152 * c.y() + 0.0722 * c.z();
            // Soft threshold: only the part above the threshold glows.
            double k = lum > 0 ? std::fmax(0.0, lum - ps.bloom_threshold) / lum : 0;
            // Very bright pixels (the sun) are limited so the glow does not cover everything.
            color b = k * c;
            double bl = 0.2126 * b.x() + 0.7152 * b.y() + 0.0722 * b.z();
            if (bl > 40) b = b * (40 / bl);
            level[i] = b;
        }
        int lw = width, lh = height;
        std::vector<color> cur = level;
        static const double weights[5] = {0.30, 0.25, 0.20, 0.15, 0.10};
        for (int lv = 0; lv < 5; lv++) {
            // Downsample by 2 (box filter).
            int nw = lw / 2 > 0 ? lw / 2 : 1, nh = lh / 2 > 0 ? lh / 2 : 1;
            std::vector<color> down(size_t(nw) * nh);
            for (int y = 0; y < nh; y++)
                for (int x = 0; x < nw; x++) {
                    int x0 = 2 * x, y0 = 2 * y;
                    int x1 = x0 + 1 < lw ? x0 + 1 : x0, y1 = y0 + 1 < lh ? y0 + 1 : y0;
                    down[size_t(y) * nw + x] = 0.25 * (cur[size_t(y0) * lw + x0] + cur[size_t(y0) * lw + x1]
                                                     + cur[size_t(y1) * lw + x0] + cur[size_t(y1) * lw + x1]);
                }
            blur(down, nw, nh);
            // Add this level, upsampled to the full image.
            double sx = double(nw) / width, sy = double(nh) / height;
            for (int y = 0; y < height; y++)
                for (int x = 0; x < width; x++)
                    bloom[size_t(y) * width + x] += weights[lv] *
                        sample(down, nw, nh, (x + 0.5) * sx - 0.5, (y + 0.5) * sy - 0.5);
            cur.swap(down);
            lw = nw; lh = nh;
        }
        for (size_t i = 0; i < n; i++) image[i] += ps.bloom_strength * bloom[i];
    }

    // --- contrast, tone map, grading, vignette, sRGB.
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            color g = grade_pixel(image[size_t(y) * width + x], x, y, width, height, ps);
            // write_color takes the square root, so the square is stored.
            image[size_t(y) * width + x] = color(g.x() * g.x(), g.y() * g.y(), g.z() * g.z());
        }
    }
}


#endif
