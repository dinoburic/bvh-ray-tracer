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


// Constants

const double infinity = std::numeric_limits<double>::infinity();
const double pi = 3.1415926535897932385;


// Utility Functions

inline double degrees_to_radians(double degrees) {
    return degrees * pi / 180.0;
}

#ifdef RTW_MULTITHREADED
// std::rand() is not safe to call from several threads at once, so the multi-threaded
// build (the animation) gives every thread its own generator. Seeds are handed out in the
// order threads first ask for a number, so the main thread (which builds the scene) always
// gets the same seed and the scene looks the same on every run.
inline void rtw_use_threaded_rng(unsigned = 0) {}

inline double random_double() {
    // Returns a random real in [0,1).
    static std::atomic<unsigned> next_seed(0);
    thread_local std::mt19937 generator(5489u + 7919u * next_seed++);
    return generator() * (1.0 / 4294967296.0);
}
#else
// 0 = std::rand() (the original one-thread raytracer). 1 = one generator per thread.
// The scene is built before this is turned on, so the geometry stays on the rand sequence.
// Function-local statics, not inline variables: the project is built as C++11.
inline std::atomic<int>& rtw_threaded_rng() {
    static std::atomic<int> flag(0);
    return flag;
}
inline unsigned& rtw_rng_salt() {
    static unsigned salt = 0;
    return salt;
}

inline void rtw_use_threaded_rng(unsigned salt = 0) {
    rtw_rng_salt() = salt;
    rtw_threaded_rng().store(1, std::memory_order_release);
}

inline double random_double() {
    // Returns a random real in [0,1).
    if (rtw_threaded_rng().load(std::memory_order_acquire) == 0)
        return std::rand() / (RAND_MAX + 1.0);

    static std::atomic<unsigned> next_seed(0);
    thread_local std::mt19937 generator(
        5489u + 7919u * next_seed.fetch_add(1, std::memory_order_relaxed) + 9973u * rtw_rng_salt());
    return generator() * (1.0 / 4294967296.0);
}
#endif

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
