#!/usr/bin/env python3
"""
Which OpenMP schedule is the fastest for the interactive viewer? Like
tools/benchmark_interactive.py, but it also goes through the OpenMP schedules (static / dynamic
/ guided with different chunk sizes), the partner of tools/benchmark_raytracer_schedules.py.

What it does:
  1. Writes down the computer and checks the power state (stops on battery, unless --force).
  2. Runs `interactive --no-window` until --spp samples per pixel: --mode sequential ONCE (the
     reference for speedup), and --mode openmp for every schedule and every thread count
     (OMP_SCHEDULE, OMP_NUM_THREADS). It checks that OpenMP really ran with the requested
     number of threads (a build without OpenMP silently renders on one thread).
  3. Measures in ROUNDS (every round runs every combination once, starting at another one),
     so the laptop heating up hits all combinations equally.
  4. Takes the median of the rounds, prints the combinations from the fastest to the slowest
     and writes benchmarks/results/<cpu>_<variant>_interactive_schedules_<date>.csv
     (program = interactive_schedules).

The image is not compared with the sequential one: the interactive viewer does not seed its
random numbers per row, so a parallel image has other noise than the sequential one.

Default schedules (--schedules all): static (one block per thread) and static, dynamic and
guided with chunk sizes --chunks (default 1,4,8,16) = 13 schedules.

Run from the Project folder after a Release build:
  python tools/benchmark_interactive_schedules.py                       # all schedules, all cores
  python tools/benchmark_interactive_schedules.py --threads 4,8
  python tools/benchmark_interactive_schedules.py --schedules static,dynamic,1,guided,1
  python tools/benchmark_interactive_schedules.py --quick               # small test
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
from benchmark_raytracer import PROJECT, machine_info  # noqa: E402
from benchmark_interactive import find_executable  # noqa: E402
from benchmark_raytracer_schedules import check_power, parse_schedules, rounds  # noqa: E402

TIME_RE = re.compile(r"Reached\s+\d+\s+spp\s+in\s+([0-9.eE+-]+)\s+s")
THREADS_RE = re.compile(r",\s+(\d+)\s+thread\(s\)")


def run_once(exe, args, mode, schedule, threads, out_dir):
    """Returns (seconds, threads the program reports it used)."""
    cmd = [exe, "--mode", mode, "--width", str(args.width), "--depth", str(args.depth),
           "--max-spp", str(args.spp), "--no-window", "--out", out_dir]
    env = os.environ.copy()
    env["OMP_NUM_THREADS"] = str(threads)
    if schedule != "-":
        env["OMP_SCHEDULE"] = schedule
    else:
        env.pop("OMP_SCHEDULE", None)
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=PROJECT, env=env)
    text = p.stderr + p.stdout
    m = TIME_RE.search(text)
    if p.returncode != 0 or not m:
        raise RuntimeError("interactive failed (%d): %s\n%s" % (p.returncode, " ".join(cmd), text))
    t = THREADS_RE.search(text)
    return float(m.group(1)), int(t.group(1)) if t else threads


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default=None, help="CMake build folder (default: build/Release, build)")
    ap.add_argument("--config", default="Release")
    ap.add_argument("--variant", default="scalar", help="label of this build, e.g. scalar or simd")
    ap.add_argument("--schedules", default="all", help="'all' or e.g. static,dynamic,1,guided,4")
    ap.add_argument("--chunks", default="1,4,8,16", help="chunk sizes for --schedules all")
    ap.add_argument("--threads", default=None, help="comma separated, default: all logical cores")
    ap.add_argument("--repeats", type=int, default=5, help="number of rounds")
    ap.add_argument("--width", type=int, default=400)
    ap.add_argument("--spp", type=int, default=50, help="accumulate this many samples per pixel")
    ap.add_argument("--depth", type=int, default=10)
    ap.add_argument("--force", action="store_true", help="measure even on battery / energy saver")
    ap.add_argument("--quick", action="store_true", help="200x200, 10 spp, 1 round: check that it works")
    ap.add_argument("--out", default=os.path.join(PROJECT, "benchmarks", "results"))
    args = ap.parse_args()
    if args.quick:
        args.width, args.spp, args.repeats = 200, 10, 1

    power = check_power(args.force)

    build_dirs = [args.build] if args.build else [os.path.join(PROJECT, "build", "Release"),
                                                   os.path.join(PROJECT, "build")]
    exe, build_dir = None, None
    for d in build_dirs:
        exe = find_executable(d, args.config)
        if exe:
            build_dir = d
            break
    if not exe:
        sys.exit("interactive not found in %s. Build it first (Release)." % ", ".join(build_dirs))

    info = machine_info(build_dir, exe)
    chunks = [int(c) for c in args.chunks.split(",") if c.strip()]
    schedules = parse_schedules(args.schedules, chunks)
    counts = [int(t) for t in args.threads.split(",")] if args.threads else [os.cpu_count() or 1]
    configs = [("sequential", "-", 1)] + [("openmp", s, t) for t in counts for s in schedules]

    print("Computer : %s, %s physical / %s logical cores" % (info["cpu"], info["physical_cores"],
                                                              info["logical_cores"]))
    print("System   : %s, %s, %s build, OpenMP %s" % (info["os"], info["compiler"],
                                                    info["build_type"], info["openmp"]))
    print("Settings : interactive, %dx%d, %d spp, depth %d, %d rounds, threads %s" % (
        args.width, args.width, args.spp, args.depth, args.repeats, counts))
    print("Schedules: %s" % ", ".join(schedules))
    print("Runs     : %d combinations x %d rounds = %d runs" % (len(configs), args.repeats,
                                                              len(configs) * args.repeats))
    if info["build_type"] and info["build_type"] != "Release":
        print("WARNING  : this is not a Release build, the times are not comparable!")
    print()

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    tmp = tempfile.mkdtemp(prefix="rt-bench-interactive-schedules-")
    times = {c: [] for c in configs}

    for r, (mode, schedule, threads) in rounds(configs, args.repeats):
        t, used = run_once(exe, args, mode, schedule, threads, tmp)
        if mode == "openmp" and used != threads:
            sys.exit("OpenMP is not available in this build (ran on %d thread(s) instead of %d)."
                     % (used, threads))
        times[(mode, schedule, threads)].append(t)
        print("  round %d  %-10s %-11s %3d thread(s): %8.3f s" % (r + 1, mode, schedule, threads, t),
              flush=True)

    seq = statistics.median(times[configs[0]])
    rows = []
    for c in configs:
        mode, schedule, threads = c
        med = statistics.median(times[c])
        speedup = seq / med
        rows.append({"mode": mode, "schedule": schedule, "threads": threads, "times": times[c],
                     "median": med, "speedup": speedup, "efficiency": speedup / threads})

    print("\n%-10s %-11s %7s %10s %8s %10s" % ("mode", "schedule", "threads", "median s",
                                              "speedup", "efficiency"))
    for r in sorted(rows, key=lambda r: r["median"]):
        print("%-10s %-11s %7d %10.3f %8.2f %9.0f %%" % (
            r["mode"], r["schedule"], r["threads"], r["median"], r["speedup"], 100 * r["efficiency"]))
    best = min((r for r in rows if r["mode"] == "openmp"), key=lambda r: r["median"])
    print("\nFastest: %s with %d threads, %.3f s, speedup %.2f" % (
        best["schedule"], best["threads"], best["median"], best["speedup"]))

    os.makedirs(args.out, exist_ok=True)
    slug = re.sub(r"[^A-Za-z0-9]+", "-", info["cpu"] or info["hostname"]).strip("-")
    path = os.path.join(args.out, "%s_%s_interactive_schedules_%s.csv" % (slug, args.variant, stamp))
    fields = ["cpu", "arch", "os", "compiler", "build_type", "openmp", "physical_cores",
              "logical_cores", "performance_cores", "efficiency_cores", "memory_gb", "power",
              "program", "variant", "scene", "width", "spp", "depth", "seed", "schedule", "mode",
              "threads", "repeats", "median_s", "min_s", "max_s", "all_s", "speedup",
              "efficiency", "image_check", "date"]
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for r in rows:
            row = {k: info.get(k, "") for k in fields}
            row.update({
                "power": power, "program": "interactive_schedules", "variant": args.variant,
                "scene": "final", "width": args.width, "spp": args.spp, "depth": args.depth,
                "seed": "", "schedule": r["schedule"], "mode": r["mode"],
                "threads": r["threads"], "repeats": len(r["times"]),
                "median_s": "%.4f" % r["median"], "min_s": "%.4f" % min(r["times"]),
                "max_s": "%.4f" % max(r["times"]),
                "all_s": " ".join("%.4f" % t for t in r["times"]),
                "speedup": "%.3f" % r["speedup"], "efficiency": "%.3f" % r["efficiency"],
                "image_check": "reference" if r["mode"] == "sequential" else "not checked",
                "date": stamp})
            w.writerow(row)
    print("\nWritten: %s" % os.path.relpath(path, PROJECT))
    if args.quick:
        print("(--quick results are only a test; delete this file, do not commit it)")


if __name__ == "__main__":
    main()
