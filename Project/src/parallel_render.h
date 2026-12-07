#ifndef PARALLEL_RENDER_H
#define PARALLEL_RENDER_H
//==============================================================================================
// RENDERING THE WHOLE IMAGE: SEQUENTIAL, OPENMP OR std::thread  (Checkpoint 4)
//
// This is the ONE place where the image is split between threads. Every variant does the same
// work: for every row j it calls cam.render_row(j, world, &image[j * width], seed). Rows are
// independent and render_row() is thread-safe, so a variant only decides WHICH thread renders
// WHICH row. Because every row seeds its own random numbers, every correct variant produces
// exactly the same image as the sequential one; tools/benchmark.py checks this.
//
//   render_sequential  - one thread, row after row (the baseline)              [done]
//   render_openmp      - OpenMP                                                [Osoba 2]
//   render_threads     - std::thread, static / dynamic / guided, rows or tiles  [Osoba 3]
//
// SIMD (Osoba 4) does not belong here: it speeds up the work inside render_row() (aabb::hit,
// vec3, ...) and is switched on at compile time, so it combines with every variant above.
//
// A variant that is not implemented yet returns false; raytracer then exits with code 3 and
// the benchmark script skips it.
//==============================================================================================

#include "rtweekend.h"

#include "camera.h"
#include "hittable.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

enum class render_mode { sequential, openmp, threads };

inline bool parse_render_mode(const std::string& name, render_mode& mode) {
    if      (name == "sequential") mode = render_mode::sequential;
    else if (name == "openmp")     mode = render_mode::openmp;
    else if (name == "threads")    mode = render_mode::threads;
    else return false;
    return true;
}

inline const char* render_mode_name(render_mode mode) {
    switch (mode) {
        case render_mode::openmp:  return "openmp";
        case render_mode::threads: return "threads";
        default:                   return "sequential";
    }
}


// Baseline: one thread renders all rows from top to bottom.
inline bool render_sequential(const camera& cam, const hittable& world,
                              std::vector<color>& image, unsigned seed) {
    const int width = cam.width(), height = cam.height();
    for (int j = 0; j < height; j++)
        cam.render_row(j, world, &image[size_t(j) * width], seed);
    return true;
}


// TODO Osoba 2 (OpenMP): split the rows between `threads` OpenMP threads, e.g.
//     #pragma omp parallel for num_threads(threads) schedule(dynamic, 1)
//     for (int j = 0; j < height; j++) cam.render_row(j, world, &image[size_t(j) * width], seed);
// and compare schedule(static), schedule(dynamic, chunk), schedule(guided).
// Guard the code with #ifdef _OPENMP so the project still builds without OpenMP (return false).

inline bool render_openmp(const camera& cam, const hittable& world,
                          std::vector<color>& image, int threads, unsigned seed) {

#ifdef _OPENMP

    const int width = cam.width();
    const int height = cam.height();

    const int thread_count =
        (threads > 0) ? threads : omp_get_max_threads();

    #pragma omp parallel for num_threads(thread_count) schedule(runtime)
    for (int j = 0; j < height; j++) {
        cam.render_row(j, world, &image[size_t(j) * width], seed);
    }

    return true;

#else

    return false;

#endif
}



//==============================================================================================
// std::thread  (Osoba 3)
//
// The image is cut into WORK UNITS: either rows (default) or square tiles of `tile` x `tile`
// pixels, numbered left to right, top to bottom. `threads` std::thread workers then take the
// units in one of three ways (the same three as OpenMP's schedule clause, but written by hand):
//
//   static   Every thread knows its units before the work starts, no thread talks to another.
//            chunk 0 (default): thread k gets ONE contiguous block, units [k*n/T, (k+1)*n/T).
//            chunk c: blocks of c units are dealt round-robin: thread k gets blocks
//            k, k+T, k+2T, ... (like schedule(static, c)).
//   dynamic  A shared std::atomic<int> counter: a thread that is done takes the next `chunk`
//            units with fetch_add (default chunk 1). Like schedule(dynamic, c) / animation.cc.
//   guided   Like dynamic, but the size of a take is ceil(remaining / T), never smaller than
//            `chunk` (default 1): big pieces at the start (few atomic operations), small ones at
//            the end (good balance). The size depends on the counter itself, so it is taken
//            with a compare_exchange loop. Like schedule(guided, c).
//
// Why it matters for THIS scene: the cost of a row is very uneven (sky rows cost almost
// nothing, rows through the fog and the glass sphere a lot), so a static block split leaves
// some threads idle while one still works on the expensive middle of the image.
//
// Rows give exactly the sequential image (render_row seeds per row). Tiles seed per tile, so a
// tiled render is the same for every thread count and schedule, but differs from the row image
// in its noise (see camera::render_tile).
//==============================================================================================

enum class schedule_kind { static_split, dynamic, guided };

struct thread_schedule {
    schedule_kind kind  = schedule_kind::dynamic;
    int           chunk = 0;    // 0 = default of the kind (static: one block per thread, else 1)
    int           tile  = 0;    // 0 = rows are the work units, > 0 = tiles of tile x tile pixels
};

// Parses "static", "dynamic", "guided", optionally followed by ",chunk" (e.g. "guided,4").
inline bool parse_thread_schedule(const std::string& text, thread_schedule& s) {
    std::string kind = text, chunk;
    size_t comma = text.find(',');
    if (comma != std::string::npos) {
        kind  = text.substr(0, comma);
        chunk = text.substr(comma + 1);
    }
    if      (kind == "static")  s.kind = schedule_kind::static_split;
    else if (kind == "dynamic") s.kind = schedule_kind::dynamic;
    else if (kind == "guided")  s.kind = schedule_kind::guided;
    else return false;

    s.chunk = 0;
    if (!chunk.empty()) {
        s.chunk = std::atoi(chunk.c_str());
        if (s.chunk <= 0) return false;
    }
    return true;
}

// "static", "dynamic,1", "guided,4", ... plus "/tiles32" for tiles; used in the output.
inline std::string thread_schedule_name(const thread_schedule& s) {
    std::string name = s.kind == schedule_kind::static_split ? "static"
                     : s.kind == schedule_kind::dynamic      ? "dynamic" : "guided";
    if (s.chunk > 0 || s.kind != schedule_kind::static_split)
        name += "," + std::to_string(s.chunk > 0 ? s.chunk : 1);
    name += s.tile > 0 ? "/tiles" + std::to_string(s.tile) : "/rows";
    return name;
}


// Tiles of size x size pixels covering a width x height image (the last row/column of tiles
// may be smaller). Tile t is column t % columns, row t / columns.
struct tile_grid {
    int width, height, size, columns, rows;

    tile_grid(int w, int h, int s)
      : width(w), height(h), size(s), columns((w + s - 1) / s), rows((h + s - 1) / s) {}

    int count() const { return columns * rows; }

    void bounds(int t, int& x0, int& y0, int& x1, int& y1) const {
        x0 = (t % columns) * size;
        y0 = (t / columns) * size;
        x1 = std::min(x0 + size, width);
        y1 = std::min(y0 + size, height);
    }
};


// Hands out the units 0 .. n-1 to `threads` threads according to a thread_schedule.
// Every thread calls take() with its own cursor until it returns false.
class work_queue {
  public:
    struct cursor {
        int thread;      // 0 .. threads-1
        int round = 0;   // static: how many blocks this thread has taken
    };

    void reset(int units, int thread_count, const thread_schedule& s) {
        n       = units;
        threads = std::max(1, thread_count);
        kind    = s.kind;
        chunk   = s.chunk;
        next.store(0);
    }

    // Gives the next range [begin, end) of units for the thread of cursor c.
    bool take(cursor& c, int& begin, int& end) {
        switch (kind) {
            case schedule_kind::static_split:
                if (chunk <= 0) {                       // one contiguous block per thread
                    if (c.round++ > 0) return false;
                    begin = int((long long)n * c.thread / threads);
                    end   = int((long long)n * (c.thread + 1) / threads);
                } else {                                // blocks of `chunk`, round-robin
                    begin = (c.round++ * threads + c.thread) * chunk;
                    end   = std::min(begin + chunk, n);
                }
                return begin < end;

            case schedule_kind::dynamic: {
                int size = std::max(1, chunk);
                begin = next.fetch_add(size);
                if (begin >= n) return false;
                end = std::min(begin + size, n);
                return true;
            }

            case schedule_kind::guided: {
                int min_size = std::max(1, chunk);
                begin = next.load();
                int size;
                do {
                    if (begin >= n) return false;
                    size = std::max(min_size, (n - begin + threads - 1) / threads);
                } while (!next.compare_exchange_weak(begin, begin + size));
                end = std::min(begin + size, n);
                return true;
            }
        }
        return false;
    }

  private:
    int              n = 0, threads = 1, chunk = 0;
    schedule_kind    kind = schedule_kind::dynamic;
    std::atomic<int> next{0};
};


// What one worker did in the last run: used to show the load (im)balance of a schedule.
struct thread_stats {
    int    units   = 0;     // rows or tiles rendered
    int    takes   = 0;     // how many times it took work from the queue (atomic ops for dynamic)
    double seconds = 0;     // from the start of the worker until it found no more work
};


// Starts `threads` std::thread workers that call work(unit) for the units 0 .. n-1, split by a
// thread_schedule. start() returns at once, so the caller (e.g. the main thread that services
// the GLFW window) can keep doing other things; finished() tells when all workers are done,
// join() waits for them, cancel() makes them stop after their current unit and waits.
class thread_runner {
  public:
    thread_runner() = default;
    thread_runner(const thread_runner&) = delete;
    thread_runner& operator=(const thread_runner&) = delete;
    ~thread_runner() { cancel(); }

    // Called by the LAST worker when it runs out of work, e.g. to wake up the main thread
    // (glfwPostEmptyEvent). Set it before start().
    std::function<void()> on_finished;

    void start(int thread_count, int units, const thread_schedule& s,
               std::function<void(int)> work) {
        join();
        count_ = std::max(1, thread_count);
        work_  = std::move(work);
        queue_.reset(units, count_, s);
        cancel_.store(false);
        finished_.store(0);
        stats_.assign(count_, thread_stats());
        for (int k = 0; k < count_; k++)
            workers_.emplace_back(&thread_runner::worker, this, k);
    }

    // running(): started and not joined yet.  finished(): every worker has run out of work.
    bool running()  const { return !workers_.empty(); }
    bool finished() const { return finished_.load() == count_; }

    void join() {
        for (auto& w : workers_) w.join();
        workers_.clear();
    }

    void cancel() {
        cancel_.store(true);
        join();
    }

    // Valid after join().
    const std::vector<thread_stats>& stats() const { return stats_; }

  private:
    void worker(int k) {
        auto t0 = std::chrono::steady_clock::now();
        thread_stats& st = stats_[k];          // only this thread writes stats_[k]
        work_queue::cursor c;
        c.thread = k;
        int begin, end;
        while (!cancel_.load(std::memory_order_relaxed) && queue_.take(c, begin, end)) {
            st.takes++;
            for (int u = begin; u < end && !cancel_.load(std::memory_order_relaxed); u++) {
                work_(u);
                st.units++;
            }
        }
        st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (++finished_ == count_ && on_finished) on_finished();
    }

    int                       count_ = 0;
    std::vector<std::thread>  workers_;
    std::function<void(int)>  work_;
    work_queue                queue_;
    std::atomic<bool>         cancel_{false};
    std::atomic<int>          finished_{0};
    std::vector<thread_stats> stats_;
};


// Per-thread statistics of the last render_threads() call (for --stats in raytracer).
inline std::vector<thread_stats>& last_thread_stats() {
    static std::vector<thread_stats> stats;
    return stats;
}


inline bool render_threads(const camera& cam, const hittable& world,
                           std::vector<color>& image, int threads, unsigned seed,
                           const thread_schedule& sched = thread_schedule()) {
    const int width = cam.width(), height = cam.height();
    color* pixels = image.data();
    thread_runner runner;

    if (sched.tile <= 0) {
        runner.start(threads, height, sched, [&](int j) {
            cam.render_row(j, world, pixels + size_t(j) * width, seed);
        });
    } else {
        tile_grid grid(width, height, sched.tile);
        runner.start(threads, grid.count(), sched, [&, grid](int t) {
            int x0, y0, x1, y1;
            grid.bounds(t, x0, y0, x1, y1);
            cam.render_tile(x0, y0, x1, y1, world, pixels, seed, t);
        });
    }

    runner.join();
    last_thread_stats() = runner.stats();
    return true;
}


// Renders the whole image (linear colors, row 0 = top) with the chosen variant.
// `threads` is ignored by the sequential variant, `sched` is used only by the threads variant.
// Returns false if the variant is not available.
inline bool render_image(const camera& cam, const hittable& world, std::vector<color>& image,
                         render_mode mode, int threads, unsigned seed,
                         const thread_schedule& sched = thread_schedule()) {
    image.assign(size_t(cam.width()) * cam.height(), color(0,0,0));
    switch (mode) {
        case render_mode::openmp:  return render_openmp(cam, world, image, threads, seed);
        case render_mode::threads: return render_threads(cam, world, image, threads, seed, sched);
        default:                   return render_sequential(cam, world, image, seed);
    }
}


#endif
