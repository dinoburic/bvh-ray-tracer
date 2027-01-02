#!/usr/bin/env python3
"""
Checkpoint 6: the interactive viewer with its samples from the GPU (interactive --mode gpu,
OpenCL) on the neon coast (scene 11), compared with the CPU (--mode openmp, all threads).
Writes benchmarks/results/<GPU>_interactive-gpu_<date>.csv.

For every image width (--widths, default 640 = the default window, and 1470 = the width of the
MacBook Air screen, as with --fullscreen) it runs `interactive --scene 11 --no-window`:
  pass   accumulate --spp samples per pixel (one sample per pass), with
           openmp     all CPU threads
           gpu        the GPU, the whole image in one kernel start (the default without a window)
           gpu-bands  the GPU in bands of rows of --band-ms ms (what a window at 30 Hz uses)
         and read the time to reach --spp (the "Reached N spp in X s" line), the time of the
         first complete image (1 spp) and, for the GPU, the time of one pass on the GPU and on
         the host (the "GPU: ... per pass" line)
  move   one camera move (--move-test 10: orbit by 10 degrees and reproject the accumulated
         image): the "reprojection took X ms" line, with the G-buffer (the first hit of every
         pixel) on the CPU (openmp) and on the GPU (gpu)

Every run is a new process; building the scene is not counted. Every setting runs --repeats
times, in turns (all settings once, then all again), and the CSV gets the median.
--cooldown S pauses S seconds before every run: a laptop without a fan (MacBook Air) slows
down under long load, and the GPU and the CPU share that limit.

Only the Python standard library is used.

Examples (from the Project folder):
  python3 tools/benchmark_interactive_gpu.py --quick --out-dir /tmp/x   # check that it works
  python3 tools/benchmark_interactive_gpu.py --cooldown 20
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
import time

NUMBER = r"([0-9.eE+-]+)"
REACHED = re.compile(r"Reached\s+(\d+)\s+spp\s+in\s+" + NUMBER + r"\s+s")
FIRST = re.compile(r"^\s+1 spp after\s+" + NUMBER + r"\s+s", re.M)
PER_PASS = re.compile(r"GPU: (\d+) passes, per pass " + NUMBER + r" ms on the GPU and " + NUMBER + r" ms on the host")
REPROJECT = re.compile(r"reprojection took\s+" + NUMBER + r"\s+ms")
SIZE = re.compile(r"^(\d+)x(\d+), depth", re.M)
THREADS = re.compile(r"(\d+) thread\(s\)")
DEVICE = re.compile(r"^GPU: (.+?), \d+ compute units", re.M)


def run_once(cmd, pause):
    """Runs the program once and returns the numbers of its log."""
    if pause > 0:
        time.sleep(pause)                      # let the chip cool down (see --cooldown)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
    log = p.stdout
    if p.returncode != 0:
        sys.exit("FAILED (%d): %s\n%s" % (p.returncode, " ".join(cmd), log[-2000:]))
    out = {}
    m = SIZE.search(log)
    if m:
        out["width"], out["height"] = int(m.group(1)), int(m.group(2))
    m = REACHED.search(log)
    if m:
        out["spp"], out["total_s"] = int(m.group(1)), float(m.group(2))
    m = FIRST.search(log)
    if m:
        out["first_s"] = float(m.group(1))
    m = PER_PASS.search(log)
    if m:
        out["gpu_pass_ms"], out["host_pass_ms"] = float(m.group(2)), float(m.group(3))
    m = REPROJECT.search(log)
    if m:
        out["reprojection_ms"] = float(m.group(1))
    m = THREADS.search(log)
    if m:
        out["threads"] = int(m.group(1))
    m = DEVICE.search(log)
    if m:
        out["device"] = m.group(1)
    return out


NUMBERS = ["total_s", "first_s", "gpu_pass_ms", "host_pass_ms", "reprojection_ms"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interactive", default="build-omp/interactive")
    ap.add_argument("--widths", default="640,1470", help="image widths, comma separated")
    ap.add_argument("--spp", default="10,3", help="samples per pixel of the pass part, one per width")
    ap.add_argument("--band-ms", type=float, default=1000.0 / 30, help="band of rows of gpu-bands (ms)")
    ap.add_argument("--parts", default="pass,move")
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--cooldown", type=float, default=0.0,
                    help="seconds of pause before every run (for laptops without a fan), default 0")
    ap.add_argument("--quick", action="store_true", help="160 wide, 2 spp, 1 repeat: check that it works")
    ap.add_argument("--out-dir", default="benchmarks/results")
    args = ap.parse_args()

    exe = args.interactive
    if not os.path.exists(exe):
        sys.exit("interactive not found: %s (build it first, or give --interactive)" % exe)
    widths = [int(w) for w in args.widths.split(",")]
    spps = [int(n) for n in args.spp.split(",")]
    if args.quick:
        widths, spps, args.repeats, args.cooldown = [160], [2], 1, 0.0
    parts = args.parts.split(",")
    band = "%g" % args.band_ms
    images = tempfile.mkdtemp(prefix="rt-bench-interactive-gpu-")   # the PNGs the runs save

    # All settings: (part, label, width, spp, command).
    settings = []
    for n, width in enumerate(widths):
        spp = spps[min(n, len(spps) - 1)]
        base = [exe, "--scene", "11", "--no-window", "--width", str(width), "--out", images]
        if "pass" in parts:
            pass_args = ["--max-spp", str(spp)]
            settings.append(("pass", "openmp", width, spp, base + pass_args + ["--mode", "openmp"]))
            settings.append(("pass", "gpu", width, spp, base + pass_args + ["--mode", "gpu"]))
            settings.append(("pass", "gpu-bands", width, spp,
                             base + pass_args + ["--mode", "gpu", "--gpu-band-ms", band]))
        if "move" in parts:
            move_args = ["--max-spp", "1", "--move-test", "10"]
            settings.append(("move", "openmp", width, 1, base + move_args + ["--mode", "openmp"]))
            settings.append(("move", "gpu", width, 1, base + move_args + ["--mode", "gpu"]))

    results = [[] for _ in settings]
    for r in range(args.repeats):
        for i, (part, label, width, spp, cmd) in enumerate(settings):
            out = run_once(cmd, args.cooldown)
            results[i].append(out)
            shown = ", ".join("%s %s" % (k, out[k]) for k in NUMBERS if k in out)
            print("  run %d  %-4s %-9s %4d wide: %s" % (r + 1, part, label, width, shown), flush=True)

    device = next((o["device"] for runs in results for o in runs if "device" in o), "gpu")
    rows = []
    for (part, label, width, spp, cmd), runs in zip(settings, results):
        last = runs[-1]
        row = {"part": part, "label": label, "mode": "openmp" if label == "openmp" else "gpu",
               "band_ms": band if label == "gpu-bands" else ("-" if label == "openmp" else "0"),
               "width": last.get("width", width), "height": last.get("height", ""),
               "spp": spp, "threads": last.get("threads", ""), "repeats": len(runs)}
        for key in NUMBERS:
            values = [o[key] for o in runs if key in o]
            row[key] = "%.4f" % statistics.median(values) if values else ""
        main_key = "reprojection_ms" if part == "move" else "total_s"
        row["all"] = " ".join("%.4f" % o[main_key] for o in runs if main_key in o)
        row["device"] = device
        row["cooldown_s"] = args.cooldown
        rows.append(row)

    print("\n%-4s %-9s %11s %9s %9s %11s %11s %12s" % ("part", "label", "size", "spp", "total s",
                                                       "1st spp s", "gpu ms/pass", "reproject ms"))
    for row in rows:
        print("%-4s %-9s %11s %9s %9s %11s %11s %12s" % (
            row["part"], row["label"], "%sx%s" % (row["width"], row["height"]), row["spp"],
            row["total_s"], row["first_s"], row["gpu_pass_ms"], row["reprojection_ms"]))

    os.makedirs(args.out_dir, exist_ok=True)
    name = re.sub(r"[^A-Za-z0-9]+", "-", device).strip("-")
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    path = os.path.join(args.out_dir, "%s_interactive-gpu_%s.csv" % (name, stamp))
    fields = ["part", "label", "mode", "band_ms", "width", "height", "spp", "threads", "repeats"] + \
             NUMBERS + ["all", "device", "cooldown_s"]
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)
    print("CSV: %s" % path)


if __name__ == "__main__":
    main()
