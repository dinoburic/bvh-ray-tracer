#!/usr/bin/env python3
"""
Benchmark of the std::thread variant (Osoba 3): static vs. dynamic vs. guided split of the
work, and rows vs. tiles, for `raytracer --mode threads`.

For every (schedule, rows/tiles, thread count) it runs raytracer several times, takes the
median render time (scene + BVH building is not counted) and computes the speedup against
the sequential render. With --stats raytracer also reports when each thread ran out of work;
`first_done` is the earliest of those times in % of the render time (100 % = perfect balance,
small = some threads sat idle while others were still rendering).

Image check:
  rows  : must be EXACTLY the sequential image (every row has its own random seed).
  tiles : must be EXACTLY the image of the same tiling rendered with 1 thread (every tile has
          its own seed; it differs from the row image only in its noise).

Only the Python standard library is used. Run from the Project folder after a Release build:
  python tools/benchmark_threads.py                  # default comparison (a few minutes)
  python tools/benchmark_threads.py --quick          # small test that everything works
  python tools/benchmark_threads.py --threads 2,4,8 --schedules static,dynamic,1,guided,1
"""

import argparse
import csv
import datetime
import os
import re
import statistics
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from benchmark import PROJECT, compare_images, find_executable, machine_info  # noqa: E402


def split_schedules(text):
    """'static,static,4,dynamic,1' -> ['static', 'static,4', 'dynamic,1'] (a number belongs
    to the schedule before it)."""
    out = []
    for part in [p.strip() for p in text.split(",") if p.strip()]:
        if part.isdigit() and out:
            out[-1] += "," + part
        else:
            out.append(part)
    return out


def run(exe, args, extra, out_path):
    cmd = [exe, "--scene", str(args.scene), "--width", str(args.width), "--spp", str(args.spp),
           "--depth", str(args.depth), "--seed", str(args.seed), "--out", out_path or "none"] + extra
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=PROJECT)
    if p.returncode != 0:
        raise RuntimeError("raytracer failed (%d): %s\n%s" % (p.returncode, " ".join(cmd), p.stderr))
    m = re.search(r"RESULT .*render_s=([0-9.]+)", p.stderr)
    if not m:
        raise RuntimeError("no RESULT line in the output of: " + " ".join(cmd))
    finished = [float(x) for x in re.findall(r"finished after\s+([0-9.]+) s", p.stderr)]
    return float(m.group(1)), finished


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default=None, help="CMake build folder (default: build/Release, build)")
    ap.add_argument("--config", default="Release")
    ap.add_argument("--schedules", default="static,static,4,dynamic,1,dynamic,16,guided,1,guided,4")
    ap.add_argument("--splits", default="rows,16,32", help="rows and/or tile sizes, e.g. rows,16,32")
    ap.add_argument("--threads", default=None, help="comma separated, default: all logical cores")
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--scene", type=int, default=10)
    ap.add_argument("--width", type=int, default=400)
    ap.add_argument("--spp", type=int, default=50)
    ap.add_argument("--depth", type=int, default=10)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--quick", action="store_true", help="200x200, 10 spp, 1 repeat")
    ap.add_argument("--out", default=os.path.join(PROJECT, "benchmarks", "results"))
    args = ap.parse_args()
    if args.quick:
        args.width, args.spp, args.repeats = 200, 10, 1

    build_dirs = [args.build] if args.build else [os.path.join(PROJECT, "build", "Release"),
                                                   os.path.join(PROJECT, "build")]
    exe, build_dir = None, None
    for d in build_dirs:
        exe = find_executable(d, args.config)
        if exe:
            build_dir = d
            break
    if not exe:
        sys.exit("raytracer not found in %s. Build it first (Release)." % ", ".join(build_dirs))

    info = machine_info(build_dir)
    schedules = split_schedules(args.schedules)
    splits = [s.strip() for s in args.splits.split(",") if s.strip()]
    counts = [int(t) for t in args.threads.split(",")] if args.threads else [os.cpu_count() or 1]

    print("Computer : %s, %s physical / %s logical cores" % (info["cpu"], info["physical_cores"],
                                                              info["logical_cores"]))
    print("Settings : scene %d, %dx%d, %d spp, depth %d, %d repeats, threads %s" % (
        args.scene, args.width, args.width, args.spp, args.depth, args.repeats, counts))
    print("Schedules: %s   splits: %s\n" % (schedules, splits))

    tmp = tempfile.mkdtemp(prefix="rt-threads-")
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")

    # Sequential reference (time + image).
    seq_ref = os.path.join(tmp, "sequential.ppm")
    seq_times = []
    for r in range(args.repeats):
        t, _ = run(exe, args, ["--mode", "sequential"], seq_ref if r == 0 else None)
        seq_times.append(t)
    seq = statistics.median(seq_times)
    print("sequential: %.3f s (median of %d)\n" % (seq, len(seq_times)))

    # Reference image of every tiling: 1 thread, the image does not depend on the schedule.
    tile_refs = {}
    for split in splits:
        if split != "rows":
            tile_refs[split] = os.path.join(tmp, "tiles%s_ref.ppm" % split)
            run(exe, args, ["--mode", "threads", "--threads", "1", "--tiles", split], tile_refs[split])

    rows = []
    print("%-10s %-8s %7s %9s %8s %7s %11s  %s" % ("schedule", "split", "threads", "median s",
                                                  "speedup", "effic.", "first_done", "image"))
    for threads in counts:
        for split in splits:
            for sched in schedules:
                extra = ["--mode", "threads", "--threads", str(threads), "--schedule", sched, "--stats"]
                if split != "rows":
                    extra += ["--tiles", split]
                times, balance, check = [], [], ""
                for r in range(args.repeats):
                    image = os.path.join(tmp, "img.ppm") if r == 0 else None
                    t, finished = run(exe, args, extra, image)
                    times.append(t)
                    if finished:
                        balance.append(100.0 * min(finished) / max(t, 1e-9))
                    if r == 0:
                        check = compare_images(seq_ref if split == "rows" else tile_refs[split], image)
                med = statistics.median(times)
                speedup = seq / med
                first_done = statistics.median(balance) if balance else float("nan")
                split_name = "rows" if split == "rows" else "tiles" + split
                print("%-10s %-8s %7d %9.3f %8.2f %6.0f %% %10.0f %%  %s" % (
                    sched, split_name, threads, med, speedup, 100 * speedup / threads, first_done, check),
                    flush=True)
                rows.append({"schedule": sched, "split": split_name, "threads": threads,
                             "times": times, "median": med, "speedup": speedup,
                             "efficiency": speedup / threads, "first_done": first_done,
                             "check": check})

    best = min(rows, key=lambda r: r["median"]) if rows else None
    if best:
        print("\nFastest: %s / %s with %d threads, %.3f s, speedup %.2f" % (
            best["schedule"], best["split"], best["threads"], best["median"], best["speedup"]))

    os.makedirs(args.out, exist_ok=True)
    slug = re.sub(r"[^A-Za-z0-9]+", "-", info["cpu"] or info["hostname"]).strip("-")
    path = os.path.join(args.out, "%s_threads-schedules_%s.csv" % (slug, stamp))
    fields = ["cpu", "os", "compiler", "physical_cores", "logical_cores", "scene", "width", "spp",
              "depth", "seed", "schedule", "split", "threads", "repeats", "sequential_s",
              "median_s", "min_s", "max_s", "all_s", "speedup", "efficiency",
              "first_done_percent", "image_check", "date"]
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for r in rows:
            w.writerow({
                "cpu": info["cpu"], "os": info["os"], "compiler": info["compiler"],
                "physical_cores": info["physical_cores"], "logical_cores": info["logical_cores"],
                "scene": args.scene, "width": args.width, "spp": args.spp, "depth": args.depth,
                "seed": args.seed, "schedule": r["schedule"], "split": r["split"],
                "threads": r["threads"], "repeats": len(r["times"]), "sequential_s": "%.4f" % seq,
                "median_s": "%.4f" % r["median"], "min_s": "%.4f" % min(r["times"]),
                "max_s": "%.4f" % max(r["times"]), "all_s": " ".join("%.4f" % t for t in r["times"]),
                "speedup": "%.3f" % r["speedup"], "efficiency": "%.3f" % r["efficiency"],
                "first_done_percent": "%.1f" % r["first_done"], "image_check": r["check"],
                "date": stamp})
    print("\nWritten: %s" % os.path.relpath(path, PROJECT))
    if args.quick:
        print("(--quick results are only a test; delete this file, do not commit it)")


if __name__ == "__main__":
    main()
