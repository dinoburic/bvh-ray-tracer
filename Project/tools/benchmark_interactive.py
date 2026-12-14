#!/usr/bin/env python3
"""
Benchmark of the interactive viewer for Checkpoint 4 (sequential vs. OpenMP), the partner of
tools/benchmark_raytracer.py.

Everybody runs THIS script on their own computer, with the same settings, and commits the CSV
it writes to benchmarks/results/. tools/merge_results.py then joins the CSVs of all computers
(raytracer and interactive).

What it does:
  1. Writes down the computer: CPU, cores, OS, compiler, build type (same as benchmark_raytracer).
  2. Runs `interactive --no-window` for every mode (sequential, openmp) and every thread count,
     several times, and takes the median of the time it needs to accumulate --spp samples per
     pixel (the "Reached N spp in X s" line; building the scene and the BVH is not counted).
     OpenMP gets the thread count through OMP_NUM_THREADS and the schedule through
     OMP_SCHEDULE (--schedule, default dynamic,1).
  3. Checks that OpenMP really ran with the requested number of threads (a build without
     OpenMP silently renders on one thread); if not, the mode is skipped.
  4. Prints speedup (against --mode sequential) and efficiency and writes everything to a CSV.

The image is not compared with the sequential one: the interactive viewer does not seed its
random numbers per row, so a parallel image has other noise than the sequential one.

Only the Python standard library is used (Python 3.8+), so it runs on macOS, Windows and Linux.

Examples (run from the Project folder, after building in Release):
  python3 tools/benchmark_interactive.py                      # default measurement
  python3 tools/benchmark_interactive.py --quick              # small test that everything works
  python3 tools/benchmark_interactive.py --threads 1,2,4,8 --schedule guided,1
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
from benchmark_raytracer import PROJECT, default_thread_counts, machine_info  # noqa: E402

TIME_RE = re.compile(r"Reached\s+\d+\s+spp\s+in\s+([0-9.eE+-]+)\s+s")
THREADS_RE = re.compile(r",\s+(\d+)\s+thread\(s\)")


def find_executable(build_dir, config):
    for sub in [config, "", "Release", "RelWithDebInfo"]:
        for name in ["interactive.exe", "interactive"]:
            p = os.path.join(build_dir, sub, name)
            if os.path.isfile(p):
                return p
    return None


def run_once(exe, args, mode, threads, out_dir):
    """Returns (seconds, threads the program reports it used)."""
    cmd = [exe, "--mode", mode, "--width", str(args.width), "--depth", str(args.depth),
           "--max-spp", str(args.spp), "--no-window", "--out", out_dir]
    if args.bvh:
        cmd += ["--bvh", args.bvh]
    env = os.environ.copy()
    env["OMP_NUM_THREADS"] = str(threads)
    env["OMP_SCHEDULE"] = args.schedule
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
    ap.add_argument("--config", default="Release", help="configuration subfolder for Visual Studio builds")
    ap.add_argument("--variant", default=None,
                    help="label in the CSV name, default: the --bvh value, or scalar")
    ap.add_argument("--bvh", default=None, choices=["binary", "bvh4", "bvh4-simd"],
                    help="BVH of the program (--bvh), default: the program's (binary)")
    ap.add_argument("--modes", default="sequential,openmp")
    ap.add_argument("--threads", default=None, help="comma separated, default 1,2,4,... and all cores")
    ap.add_argument("--schedule", default="dynamic,1", help="OMP_SCHEDULE for --mode openmp")
    ap.add_argument("--repeats", type=int, default=5)
    ap.add_argument("--width", type=int, default=400)
    ap.add_argument("--spp", type=int, default=50, help="accumulate this many samples per pixel")
    ap.add_argument("--depth", type=int, default=10)
    ap.add_argument("--quick", action="store_true", help="200x200, 10 spp, 1 repeat: check that it works")
    ap.add_argument("--out", default=os.path.join(PROJECT, "benchmarks", "results"))
    args = ap.parse_args()
    if args.variant is None:
        args.variant = args.bvh or "scalar"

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
        sys.exit("interactive not found in %s. Build it first (Release)." % ", ".join(build_dirs))

    info = machine_info(build_dir, exe)
    modes = [m.strip() for m in args.modes.split(",") if m.strip()]
    counts = [int(t) for t in args.threads.split(",")] if args.threads else default_thread_counts()

    print("Computer : %s (%s)" % (info["cpu"], info["arch"]))
    print("Cores    : %s physical, %s logical%s" % (
        info["physical_cores"], info["logical_cores"],
        ", %s performance + %s efficiency" % (info["performance_cores"], info["efficiency_cores"])
        if info["performance_cores"] else ""))
    print("System   : %s, %s, %s build" % (info["os"], info["compiler"], info["build_type"]))
    print("Program  : %s  (variant: %s)" % (exe, args.variant))
    print("Settings : interactive, %dx%d, %d spp, depth %d, %d repeats, threads %s, schedule %s" % (
        args.width, args.width, args.spp, args.depth, args.repeats, counts, args.schedule))
    if info["build_type"] and info["build_type"] != "Release":
        print("WARNING  : this is not a Release build, the times are not comparable!")
    print("Tip      : laptop on the charger, high-performance power mode, other programs closed.\n")

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    tmp = tempfile.mkdtemp(prefix="rt-bench-interactive-")
    rows = []

    for mode in modes:
        for threads in ([1] if mode == "sequential" else counts):
            times, note = [], ""
            for r in range(args.repeats):
                seconds, used = run_once(exe, args, mode, threads, tmp)
                if mode == "openmp" and used != threads:
                    note = "OpenMP not available (ran on %d thread(s))" % used
                    break
                times.append(seconds)
                print("  %-10s %3d thread(s)  run %d: %8.3f s" % (mode, threads, r + 1, seconds), flush=True)
            if not times:
                print("  %-10s %3d thread(s)  %s, skipped" % (mode, threads, note))
                if mode != "sequential":
                    break   # the other thread counts would be skipped too
                continue
            rows.append({"mode": mode, "threads": threads, "times": times,
                         "median": statistics.median(times)})

    seq = next((r["median"] for r in rows if r["mode"] == "sequential"), None)
    print("\n%-10s %7s %10s %8s %10s" % ("mode", "threads", "median s", "speedup", "efficiency"))
    for r in rows:
        speedup = seq / r["median"] if seq else float("nan")
        r["speedup"], r["efficiency"] = speedup, speedup / r["threads"]
        print("%-10s %7d %10.3f %8.2f %9.0f %%" % (
            r["mode"], r["threads"], r["median"], speedup, 100 * r["efficiency"]))

    os.makedirs(args.out, exist_ok=True)
    slug = re.sub(r"[^A-Za-z0-9]+", "-", info["cpu"] or info["hostname"]).strip("-")
    path = os.path.join(args.out, "%s_%s_interactive_%s.csv" % (slug, args.variant, stamp))
    # The same columns as benchmark_raytracer.py, plus program and schedule, so that
    # tools/merge_results.py can read both.
    fields = ["cpu", "arch", "os", "compiler", "build_type", "openmp", "physical_cores",
              "logical_cores", "performance_cores", "efficiency_cores", "memory_gb", "program",
              "variant", "scene", "width", "spp", "depth", "seed", "schedule", "mode", "threads",
              "repeats", "median_s", "min_s", "max_s", "all_s", "speedup", "efficiency",
              "image_check", "date"]
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for r in rows:
            row = {k: info.get(k, "") for k in fields}
            row.update({
                "program": "interactive", "variant": args.variant, "scene": "final",
                "width": args.width, "spp": args.spp, "depth": args.depth, "seed": "",
                "schedule": args.schedule if r["mode"] == "openmp" else "-",
                "mode": r["mode"], "threads": r["threads"], "repeats": len(r["times"]),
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
