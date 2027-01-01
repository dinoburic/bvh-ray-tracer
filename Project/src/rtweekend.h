#ifndef RTWEEKEND_H
#define RTWEEKEND_H
//==============================================================================================
// To the extent possible under law, the author(s) have dedicated all copyright and related and
// neighboring rights to this software to the public domain worldwide. This software is
// distributed without any warranty.
//
// You should have received a copy (see file COPYING.txt) of the CC0 Public Domain Dedication
// along with this software. If not, see <http://creativecommons.org/publicdomain/zero/1.0/>.
//==============================================================================================

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>

#include <atomic>
#include <random>


// C++ Std Usings

using std::make_shared;
using std::shared_ptr;

// The GPU version copies the scene into flat arrays (src/gpu/gpu_export.h). The classes whose
// private data it has to read declare gpu_exporter a friend; nothing else changes for the CPU.
class gpu_exporter;


// Constants

const double infinity = std::numeric_limits<double>::infinity();
const double pi = 3.1415926535897932385;


// Utility Functions

inline double degrees_to_radians(double degrees) {
    return degrees * pi / 180.0;
}

// RANDOM NUMBERS
// Every thread has its own generator, because std::rand() is not safe to call from several
// threads at once. std::mt19937 is also defined exactly by the C++ standard, so it gives the
// same numbers with every compiler (std::rand() does not: MSVC and clang/gcc differ). The scene
// is built on the main thread before rendering starts, so the scene (box heights, sphere
// positions, Perlin noise) is the same on every computer and every run.
inline std::mt19937& rtw_generator() {
    static std::atomic<unsigned> next_thread(0);
    thread_local std::mt19937 generator(5489u + 7919u * next_thread++);
    return generator;
}

// Restarts the generator of the CALLING thread from `seed`.
inline void rtw_seed(unsigned seed) {
    rtw_generator().seed(seed);
}

inline double random_double() {
    // Returns a random real in [0,1).
    return rtw_generator()() * (1.0 / 4294967296.0);
}

inline double random_double(double min, double max) {
    // Returns a random real in [min,max).
    return min + (max-min)*random_double();
}

inline int random_int(int min, int max) {
    // Returns a random integer in [min,max].
    return int(random_double(min, max+1));
}


// Common Headers

#include "color.h"
#include "interval.h"
#include "ray.h"
#include "vec3.h"


#endif
