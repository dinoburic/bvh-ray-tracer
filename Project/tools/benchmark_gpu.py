#!/usr/bin/env python3
"""
Checkpoint 6: time measurements of the naive GPU renderer (raytracer --mode gpu, OpenCL) on the
neon coast (scene 11), compared with the CPU renderer. Writes everything to
benchmarks/results/<GPU>_gpu_<date>.csv.

Parts (each can be left out, see the options):
  modes    sequential, openmp (all threads) and gpu at a reduced size (640x360, 64 spp),
           all with the binary BVH (the GPU copies exactly this tree)
  groups   work-group sizes of the GPU kernel (640x360, 8 spp)
  batch    samples per pixel in one kernel start (640x360, 16 spp)
  full     scene 11 in full size (1280x720, 256 spp): gpu, and openmp with --full-cpu
           (about 10-15 minutes on 10 CPU threads)

For every run the median of --repeats runs is taken (the full size runs once). The GPU rows
also have the times of the GPU phases: export of the scene to flat arrays, setup (device,
kernel compile, layout check), upload, kernel starts, readback, post-processing.
--save-images FOLDER keeps the full size images (to compare the CPU and the GPU image).

Laptops without a fan (MacBook Air) slow down when all cores work for a long time, and the
GPU and the CPU share that limit. --cooldown S pauses S seconds before every run, so that
every run starts with an equally cool chip; short runs then measure the full speed, and the
full size runs (minutes) show the speed under long load.

Only the Python standard library is used.

Examples (from the Project folder):
  python3 tools/benchmark_gpu.py --quick                 # check that everything works (~1 min)
  python3 tools/benchmark_gpu.py                         # modes, groups, batch, full (gpu)
  python3 tools/benchmark_gpu.py --parts full --full-cpu # only the full size, CPU and GPU
"""

import argparse
import csv
import datetime
import os
import re
import statistics
import subprocess
import sys
import time

# build_s = building the scene and its BVH on the CPU (before the render, not part of render_s)
FIELDS = ["build_s", "render_s", "export_s", "setup_s", "upload_s", "kernel_s", "launches_s", "readback_s",
          "post_s"]


def run_once(cmd, pause):
    if pause > 0:
        time.sleep(pause)                 # let the chip cool down (see --cooldown)
    p = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, universal_newlines=True)
    if p.returncode != 0:
        sys.exit("FAILED (%d): %s\n%s" % (p.returncode, " ".join(cmd), p.stderr[-2000:]))
    m = re.search(r"^RESULT (.*)$", p.stderr, re.M)
    fields = dict(item.partition("=")[::2] for item in m.group(1).split())
    return fields


def run(cmd, repeats, pause=0.0):
    """Median of `repeats` runs for every time field; the other fields from the last run."""
    runs = [run_once(cmd, pause) for _ in range(repeats)]
    out = dict(runs[-1])
    for key in FIELDS:
        values = [float(r[key]) for r in runs if key in r]
        if values:
            out[key] = "%.4f" % statistics.median(values)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--raytracer", default="build/raytracer")
    ap.add_argument("--parts", default="modes,groups,batch,full")
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--full-cpu", action="store_true", help="also render the full size on the CPU (openmp)")
    ap.add_argument("--quick", action="store_true", help="tiny sizes, to check that everything works")
    ap.add_argument("--save-images", help="folder for the full size images (PPM and linear PFM)")
    ap.add_argument("--cooldown", type=float, default=0.0,
                    help="seconds of pause before every run (for laptops without a fan), default 0")
    ap.add_argument("--modes-spp", type=int, default=64, help="samples per pixel of the modes part (default 64)")
    ap.add_argument("--out-dir", default="benchmarks/results")
    args = ap.parse_args()

    exe = args.raytracer
    if not os.path.exists(exe):
        sys.exit("raytracer not found: %s (build it first, or give --raytracer)" % exe)
    parts = args.parts.split(",")
    small = ["--width", "160", "--spp", "2"] if args.quick else ["--width", "640", "--spp", str(args.modes_spp)]
    medium = ["--width", "160", "--spp", "2"] if args.quick else ["--width", "640", "--spp", "8"]
    batch_size = ["--width", "160", "--spp", "4"] if args.quick else ["--width", "640", "--spp", "16"]
    full = ["--width", "320", "--spp", "4"] if args.quick else []          # [] = the scene's own size
    base = [exe, "--scene", "11", "--out", "none", "--bvh", "binary"]
    rows = []

    def record(part, label, fields):
        rows.append([part, label] + [fields.get(k, "") for k in
                    ["mode", "threads", "width", "height", "spp", "depth", "group", "batch"] + FIELDS +
                    ["device"]] + [args.cooldown])
        extra = (" (kernels %s s)" % fields["kernel_s"]) if "kernel_s" in fields else ""
        print("  %-8s %-14s %s s%s" % (part, label, fields["render_s"], extra), flush=True)

    if "modes" in parts:
        print("== modes: %s ==" % " ".join(small))
        record("modes", "sequential", run(base + small + ["--mode", "sequential"], 1, args.cooldown))
        record("modes", "openmp", run(base + small + ["--mode", "openmp", "--threads", "0"],
                                      args.repeats, args.cooldown))
        record("modes", "gpu", run(base + small + ["--mode", "gpu"], args.repeats, args.cooldown))

    if "groups" in parts:
        print("== work-group sizes: %s ==" % " ".join(medium))
        for g in ["4x4", "8x4", "8x8", "16x8", "16x16", "32x8", "64x1", "256x1"]:
            record("groups", g, run(base + medium + ["--mode", "gpu", "--gpu-group", g],
                                    args.repeats, args.cooldown))

    if "batch" in parts:
        print("== samples per kernel start: %s ==" % " ".join(batch_size))
        for b in ["1", "2", "4", "8", "16"]:
            record("batch", "batch " + b, run(base + batch_size + ["--mode", "gpu", "--gpu-batch", b],
                                              args.repeats, args.cooldown))

    if "full" in parts:
        print("== full size (scene 11) ==")

        def images(name):                 # the image files are written after the time is measured
            if not args.save_images:
                return []
            os.makedirs(args.save_images, exist_ok=True)
            stem = os.path.join(args.save_images, "scene11_" + name)
            return ["--out", stem + ".ppm", "--save-linear", stem + ".pfm"]

        record("full", "gpu", run(base + full + ["--mode", "gpu"] + images("gpu"), 1, args.cooldown))
        if args.full_cpu:
            record("full", "openmp", run(base + full + ["--mode", "openmp", "--threads", "0"] + images("cpu"), 1,
                                         args.cooldown))

    os.makedirs(args.out_dir, exist_ok=True)
    device = next((r[-2] for r in rows if r[-2]), "gpu")
    name = re.sub(r"[^A-Za-z0-9]+", "-", device).strip("-")
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    path = os.path.join(args.out_dir, "%s_gpu_%s.csv" % (name, stamp))
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["part", "label", "mode", "threads", "width", "height", "spp", "depth", "group", "batch"] +
                   FIELDS + ["device", "cooldown_s"])
        w.writerows(rows)
    print("CSV: %s" % path)


if __name__ == "__main__":
    main()
