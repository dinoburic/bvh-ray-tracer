#ifndef PROC_NOISE_H
#define PROC_NOISE_H
//==============================================================================================
// PROCEDURAL NOISE FOR TEXTURES AND THE SKY of the neon coast scene.
//
// Value noise: random values at the corners of a grid, smoothly interpolated in between.
// fbm ("fractal Brownian motion") adds several layers of it, each twice as fine and half as
// strong, which gives natural looking variation (clouds, stains on asphalt, sand, stucco).
//
// The random values come from an integer hash of the grid coordinates, not from a random
// generator: the result depends only on the position, so it is the same in every thread, on
// every computer, and is trivial to port to a GPU shader. (The Perlin class of the book draws
// its tables from the random generator when it is created.)
//==============================================================================================

#include <cmath>


namespace pnoise {

inline double hash2(int x, int y) {
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (h & 0xffffff) / double(0xffffff);
}

inline double hash3(int x, int y, int z) {
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u + unsigned(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (h & 0xffffff) / double(0xffffff);
}

inline double smooth(double t) { return t * t * (3 - 2 * t); }

inline double smoothstep(double a, double b, double x) {
    double t = (x - a) / (b - a);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return t * t * (3 - 2 * t);
}

// 2D value noise in [0, 1].
inline double noise2(double x, double y) {
    int xi = int(std::floor(x)), yi = int(std::floor(y));
    double fx = smooth(x - xi), fy = smooth(y - yi);
    double a = hash2(xi, yi),     b = hash2(xi + 1, yi);
    double c = hash2(xi, yi + 1), d = hash2(xi + 1, yi + 1);
    double ab = a + (b - a) * fx, cd = c + (d - c) * fx;
    return ab + (cd - ab) * fy;
}

// 3D value noise in [0, 1].
inline double noise3(double x, double y, double z) {
    int xi = int(std::floor(x)), yi = int(std::floor(y)), zi = int(std::floor(z));
    double fx = smooth(x - xi), fy = smooth(y - yi), fz = smooth(z - zi);
    double v[2];
    for (int k = 0; k < 2; k++) {
        double a = hash3(xi, yi, zi + k),     b = hash3(xi + 1, yi, zi + k);
        double c = hash3(xi, yi + 1, zi + k), d = hash3(xi + 1, yi + 1, zi + k);
        double ab = a + (b - a) * fx, cd = c + (d - c) * fx;
        v[k] = ab + (cd - ab) * fy;
    }
    return v[0] + (v[1] - v[0]) * fz;
}

// Sum of `octaves` layers of 2D noise, result in [0, 1].
inline double fbm2(double x, double y, int octaves) {
    double sum = 0, amp = 0.5, norm = 0;
    for (int i = 0; i < octaves; i++) {
        sum += amp * noise2(x, y);
        norm += amp;
        x = x * 2.03 + 17.1; y = y * 2.03 - 9.3;
        amp *= 0.5;
    }
    return sum / norm;
}

inline double fbm3(double x, double y, double z, int octaves) {
    double sum = 0, amp = 0.5, norm = 0;
    for (int i = 0; i < octaves; i++) {
        sum += amp * noise3(x, y, z);
        norm += amp;
        x = x * 2.03 + 17.1; y = y * 2.03 - 9.3; z = z * 2.03 + 5.7;
        amp *= 0.5;
    }
    return sum / norm;
}

}  // namespace pnoise


#endif
