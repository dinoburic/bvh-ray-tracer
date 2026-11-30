#ifndef PARALLEL_H
#define PARALLEL_H
//==============================================================================================
// Manual std::thread scheduling for the raytracer and the interactive viewer.
//
// The animation (animation.cc) already hands out whole rows with an atomic counter while the
// main thread keeps the GLFW window alive. This header is that idea, extended so the same
// image can be split in four ways:
//
//   static-rows     each thread is given a fixed band of rows before it starts
//   dynamic-rows    threads take the next row from an atomic counter (as in animation.cc)
//   static-tiles    the image is cut into tiles, and each thread gets a fixed group of them
//   dynamic-tiles   threads take the next tile from an atomic counter
//
// Static means the split never changes: a thread that finishes its band early just waits.
// Dynamic means a free thread always picks up whatever is left, which matters when some rows
// (or tiles) are much more expensive than others, as they are in a path tracer.
// Rows are simple and keep a thread on neighbouring pixels. Tiles are smaller, so a single
// expensive object does not pin a whole row, and the cost can vary across a row as well as
// down the image.
//==============================================================================================

#include <algorithm>
#include <atomic>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>


struct image_tile {
    int x0, y0, x1, y1;   // half-open pixel rectangle [x0, x1) x [y0, y1)
};

enum class work_schedule {
    static_rows,
    dynamic_rows,
    static_tiles,
    dynamic_tiles
};

// C++11: a function-local static, not an inline variable.
inline const work_schedule* all_work_schedules() {
    static const work_schedule items[4] = {
        work_schedule::static_rows,
        work_schedule::dynamic_rows,
        work_schedule::static_tiles,
        work_schedule::dynamic_tiles
    };
    return items;
}

inline bool schedule_uses_tiles(work_schedule s) {
    return s == work_schedule::static_tiles || s == work_schedule::dynamic_tiles;
}

inline bool schedule_is_static(work_schedule s) {
    return s == work_schedule::static_rows || s == work_schedule::static_tiles;
}

inline const char* schedule_name(work_schedule s) {
    switch (s) {
        case work_schedule::static_rows:   return "static-rows";
        case work_schedule::dynamic_rows:  return "dynamic-rows";
        case work_schedule::static_tiles:  return "static-tiles";
        case work_schedule::dynamic_tiles: return "dynamic-tiles";
    }
    return "unknown";
}

// `compare` selects all four schedules. The returned schedule is the one used afterwards
// when a program still has to show one image (dynamic rows).
inline bool parse_work_schedule(const std::string& name, work_schedule& out, bool& compare) {
    compare = false;
    if (name == "compare")       { compare = true; out = work_schedule::dynamic_rows; return true; }
    if (name == "static-rows")   { out = work_schedule::static_rows;   return true; }
    if (name == "dynamic-rows")  { out = work_schedule::dynamic_rows;  return true; }
    if (name == "static-tiles")  { out = work_schedule::static_tiles;  return true; }
    if (name == "dynamic-tiles") { out = work_schedule::dynamic_tiles; return true; }
    return false;
}

inline int resolve_thread_count(int requested) {
    if (requested > 0)
        return requested;
    unsigned hc = std::thread::hardware_concurrency();
    return hc == 0 ? 1 : static_cast<int>(hc);
}


// Options read by camera::render. With `legacy` the raytracer keeps the original
// one-thread loop and std::rand(), so an invocation without flags still matches the reports.
struct render_options {
    int           threads  = 1;
    int           tile     = 32;
    work_schedule schedule = work_schedule::dynamic_rows;
    bool          legacy   = true;
    bool          compare  = false;
};

inline render_options& g_render_options() {
    static render_options opt;
    return opt;
}


// One partition of the image. configure() builds the tiles (or rows) and, for a static
// schedule, the index range each thread will walk. start() launches the workers; the caller
// services the window or just join()s. Pixels inside a tile are the caller's job.
class parallel_job {
  public:
    bool        report_progress = false;
    const char* label           = "";

    int thread_count() const { return threads; }
    int region_count() const { return static_cast<int>(regions.size()); }
    int regions_done() const { return done.load(std::memory_order_acquire); }

    void configure(int width, int height, int requested_threads, int tile,
                   work_schedule schedule, std::atomic<bool>* cancel_flag) {
        join();
        cancel = cancel_flag;
        threads = resolve_thread_count(requested_threads);
        is_static = schedule_is_static(schedule);

        regions.clear();
        if (schedule_uses_tiles(schedule)) {
            int ts = tile > 0 ? tile : 32;
            for (int y = 0; y < height; y += ts)
                for (int x = 0; x < width; x += ts)
                    regions.push_back(image_tile{
                        x, y,
                        std::min(x + ts, width),
                        std::min(y + ts, height)});
        } else {
            for (int y = 0; y < height; y++)
                regions.push_back(image_tile{0, y, width, y + 1});
        }

        int n = region_count();
        begin.assign(threads, 0);
        end.assign(threads, 0);
        for (int t = 0; t < threads; t++) {
            begin[t] = static_cast<int>(static_cast<long long>(t) * n / threads);
            end[t]   = static_cast<int>(static_cast<long long>(t + 1) * n / threads);
        }
        next.store(0, std::memory_order_relaxed);
        done.store(0, std::memory_order_relaxed);
    }

    template <class Fn>
    void start(Fn fn) {
        join();
        workers.reserve(threads);
        for (int t = 0; t < threads; t++) {
            workers.emplace_back([this, t, fn]() {
                auto run_one = [&](int k) {
                    fn(regions[k]);
                    int finished = done.fetch_add(1, std::memory_order_release) + 1;
                    if (report_progress && (finished % 16 == 0 || finished == region_count())) {
                        std::lock_guard<std::mutex> lock(print_mutex);
                        std::clog << "\r" << label << "  remaining: "
                                  << (region_count() - finished) << "   " << std::flush;
                    }
                };

                if (is_static) {
                    for (int k = begin[t]; k < end[t]; k++) {
                        if (is_cancelled()) return;
                        run_one(k);
                    }
                } else {
                    for (;;) {
                        if (is_cancelled()) return;
                        int k = next.fetch_add(1, std::memory_order_relaxed);
                        if (k >= region_count()) return;
                        run_one(k);
                    }
                }
            });
        }
    }

    void join() {
        for (auto& w : workers)
            if (w.joinable()) w.join();
        workers.clear();
    }

  private:
    int threads = 1;
    bool is_static = false;
    std::vector<image_tile> regions;
    std::vector<int> begin, end;          // static schedule: regions [begin[t], end[t])
    std::atomic<int> next{0};             // dynamic schedule: next region index
    std::atomic<int> done{0};
    std::atomic<bool>* cancel = nullptr;
    std::vector<std::thread> workers;
    std::mutex print_mutex;

    bool is_cancelled() const {
        return cancel != nullptr && cancel->load(std::memory_order_relaxed);
    }
};


#endif
