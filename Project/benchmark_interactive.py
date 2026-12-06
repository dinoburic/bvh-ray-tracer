#!/usr/bin/env python3
"""Benchmark interactive.exe OpenMP scaling on Windows (no external packages)."""
import argparse
import csv
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys

TIME_RE = re.compile(r"Reached\s+\d+\s+spp\s+in\s+([0-9.eE+-]+)\s+s")


def main():
    parser = argparse.ArgumentParser(description="Benchmark interactive OpenMP scaling")
    parser.add_argument("--exe", default="build/Release/interactive.exe")
    parser.add_argument("--width", type=int, default=400)
    parser.add_argument("--depth", type=int, default=10)
    parser.add_argument("--spp", type=int, default=50)
    parser.add_argument("--threads", type=int, nargs="+", default=[1, 2, 4, 8])
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--schedule", default="dynamic,1")
    parser.add_argument("--out", default="benchmark_results/interactive")
    args = parser.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.is_file():
        parser.error("Executable not found: {}. Run from Project folder after building Release.".format(exe))
    if args.width <= 0 or args.depth <= 0 or args.spp <= 0 or args.repeats <= 0 or any(t <= 0 for t in args.threads):
        parser.error("Width, depth, spp, repeats and thread counts must be positive")
    if 1 not in args.threads:
        parser.error("Include 1 in --threads to calculate speedup")

    output = Path(args.out)
    output.mkdir(parents=True, exist_ok=True)
    raw_path = output / "raw_results.csv"
    summary_path = output / "summary.csv"
    raw = []
    timings = {}

    for threads in dict.fromkeys(args.threads):
        timings[threads] = []
        for repeat in range(1, args.repeats + 1):
            env = os.environ.copy()
            env["OMP_NUM_THREADS"] = str(threads)
            env["OMP_SCHEDULE"] = args.schedule
            # Keep image output separate from the CSV result files.
            image_dir = output / "images" / "threads_{}_run_{}".format(threads, repeat)
            cmd = [str(exe), "--width", str(args.width), "--depth", str(args.depth),
                   "--max-spp", str(args.spp), "--no-window", "--out", str(image_dir)]
            print("Running {} thread(s), repeat {}/{}...".format(threads, repeat, args.repeats), flush=True)
            result = subprocess.run(cmd, env=env, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, universal_newlines=True)
            match = TIME_RE.search(result.stdout)
            if result.returncode != 0 or match is None:
                print(result.stdout, file=sys.stderr)
                raise RuntimeError("Run failed (threads={}, repeat={}, exit={})".format(
                    threads, repeat, result.returncode))
            seconds = float(match.group(1))
            timings[threads].append(seconds)
            raw.append({"threads": threads, "repeat": repeat, "render_s": seconds})
            print("  {:.4f} s".format(seconds), flush=True)

    baseline = statistics.mean(timings[1])
    summary = []
    for threads, values in timings.items():
        mean = statistics.mean(values)
        speedup = baseline / mean
        summary.append({"threads": threads, "mean_s": round(mean, 6),
                        "median_s": round(statistics.median(values), 6),
                        "min_s": round(min(values), 6), "max_s": round(max(values), 6),
                        "speedup": round(speedup, 4),
                        "efficiency_percent": round(100 * speedup / threads, 2)})

    with raw_path.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=["threads", "repeat", "render_s"])
        writer.writeheader()
        writer.writerows(raw)
    with summary_path.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=["threads", "mean_s", "median_s", "min_s", "max_s", "speedup", "efficiency_percent"])
        writer.writeheader()
        writer.writerows(summary)

    print("\nRESULTS (mean of {} runs; schedule={})".format(args.repeats, args.schedule))
    print("Threads    Mean (s)    Speedup    Efficiency")
    for item in summary:
        print("{:>7}    {:>8.4f}    {:>6.2f}x    {:>8.1f}%".format(
            item["threads"], item["mean_s"], item["speedup"], item["efficiency_percent"]))
    print("\nSaved: {}".format(raw_path))
    print("Saved: {}".format(summary_path))
    print("Note: time includes progressive accumulation and associated CPU work, not scene build.")


if __name__ == "__main__":
    main()
