#!/usr/bin/env python3
"""
Checkpoint 6: checks that the GPU renderer (raytracer --mode gpu) renders the same image as the
CPU renderer, and writes the numbers to a CSV in benchmarks/results/.

Two checks:
  1. Geometry (deterministic): raytracer --gpu-check compares the first hit of the ray through
     the center of every pixel on the CPU and on the GPU (no randomness involved).
  2. Statistics: CPU and GPU images with N = 16, 64, 256, ... samples per pixel are compared with
     a CPU reference with many samples (tools/compare_images.py explains why this way and how
     the numbers are computed):
       - the mean luminance must match the reference up to the noise: |z| below 3;
       - the error of the GPU image must be the same as the error of the CPU image with the same
         N (within 5 %), and both must fall like 1/sqrt(N) (column "expected": the ratio that
         1/sqrt(N) gives, with the noise of the reference included). A systematic error on the
         GPU would make its error stop falling while the CPU error goes on falling.

Only the Python standard library is used.

Examples (from the Project folder, after building with OpenCL):
  python3 tools/gpu_verify.py                       # 320x180, N = 16..1024, reference 4096 spp
  python3 tools/gpu_verify.py --reference ref.pfm   # reuse a reference rendered before
"""

import argparse
import csv
import datetime
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_images  # noqa: E402


def run(cmd):
    """Runs raytracer, returns its standard error (the log) and the RESULT fields."""
    p = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, universal_newlines=True)
    if p.returncode != 0:
        sys.exit("FAILED (%d): %s\n%s" % (p.returncode, " ".join(cmd), p.stderr))
    fields = {}
    m = re.search(r"^RESULT (.*)$", p.stderr, re.M)
    if m:
        for item in m.group(1).split():
            key, _, value = item.partition("=")
            fields[key] = value
    return p.stderr, fields


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--raytracer", default="build/raytracer", help="path to raytracer (default build/raytracer)")
    ap.add_argument("--scene", type=int, default=11)
    ap.add_argument("--width", type=int, default=320)
    ap.add_argument("--spp", default="16,64,256,1024", help="sample counts N to compare")
    ap.add_argument("--ref-spp", type=int, default=4096,
                    help="samples of the CPU reference (with --reference: how many it has, for the CSV)")
    ap.add_argument("--reference", help="use this reference PFM instead of rendering one")
    ap.add_argument("--trim", type=float, default=0.01,
                    help="fraction of the worst pixels left out of the error (default 0.01)")
    ap.add_argument("--out-dir", default="benchmarks/results")
    ap.add_argument("--keep", help="keep the images in this folder (default: a temporary folder)")
    args = ap.parse_args()

    exe = args.raytracer
    if not os.path.exists(exe):
        sys.exit("raytracer not found: %s (build it first, or give --raytracer)" % exe)
    work = args.keep or tempfile.mkdtemp(prefix="gpu_verify_")
    os.makedirs(work, exist_ok=True)
    base = [exe, "--scene", str(args.scene), "--width", str(args.width), "--out", "none"]

    # 1. Geometry check.
    log, _ = run(base + ["--mode", "gpu", "--gpu-check", os.path.join(work, "geometry_diff.ppm")])
    print("== 1. Geometry check (center ray of every pixel) ==")
    for line in log.splitlines():
        if line.startswith("  ") or line.startswith("Geometry") or line.startswith("GPU:"):
            print(line)
    agreement = re.search(r"agreement\s+([0-9.]+) %", log)

    # 2. Reference and the images.
    ref = args.reference
    if not ref:
        ref = os.path.join(work, "ref_cpu_%d.pfm" % args.ref_spp)
        print("\n== Reference: CPU, %d spp (this takes a while) ==" % args.ref_spp)
        run(base + ["--spp", str(args.ref_spp), "--mode", "openmp", "--threads", "0", "--seed", "1000",
                    "--save-linear", ref])

    rows = []
    errors = {}            # (renderer, N) -> error
    worst_z = 0.0
    device = ""
    sample_counts = [int(x) for x in args.spp.split(",")]
    print("\n== 2. Statistics against the reference %s ==" % ref)
    print("%-5s %6s %9s %10s %8s %7s %6s %9s %6s %9s" % (
        "", "N", "time s", "mean", "diff", "se", "z", "error", "ratio", "expected"))
    for renderer in ("cpu", "gpu"):
        prev_n = None
        for n in sample_counts:
            img = os.path.join(work, "%s_%d.pfm" % (renderer, n))
            mode = ["--mode", "openmp", "--threads", "0"] if renderer == "cpu" else ["--mode", "gpu"]
            _, fields = run(base + ["--spp", str(n), "--seed", "1", "--save-linear", img] + mode)
            device = fields.get("device", device)
            _, res = compare_images.compare(ref, [img], args.trim)
            r = res[0]
            errors[(renderer, n)] = r["error"]
            worst_z = max(worst_z, abs(r["z"]))
            ratio = errors[(renderer, prev_n)] / r["error"] if prev_n else None
            expected = compare_images.expected_ratio(prev_n, n, args.ref_spp) if prev_n else None
            prev_n = n
            print("%-5s %6d %9.2f %10.4f %7.2f%% %6.2f%% %6.2f %9.5f %6s %9s" % (
                renderer, n, float(fields.get("render_s", "nan")), r["mean"], r["diff_pct"], r["se_pct"],
                r["z"], r["error"], "%.2f" % ratio if ratio else "", "%.2f" % expected if expected else ""))
            rows.append([renderer, args.width, n, fields.get("render_s", ""), "%.5f" % r["mean"],
                         "%.3f" % r["diff_pct"], "%.3f" % r["se_pct"], "%.3f" % r["z"], "%.6f" % r["error"],
                         "%.3f" % ratio if ratio else "", "%.3f" % expected if expected else ""])
    print("(error = RMSE of L/(1+L) without the worst %g %% of the pixels; ratio = error of the previous N /"
          " error of this N;\n expected = that ratio for 1/sqrt(N) with the noise of the %d spp reference)"
          % (100 * args.trim, args.ref_spp))

    # The verdict.
    gpu_vs_cpu = [errors[("gpu", n)] / errors[("cpu", n)] for n in sample_counts]
    mean_ok = worst_z < 3.0
    error_ok = all(0.95 <= x <= 1.05 for x in gpu_vs_cpu)
    print("\n== Result ==")
    print("mean luminance: largest |z| = %.2f -> %s" % (
        worst_z, "OK (below 3: the differences are noise)" if mean_ok else "CHECK: a systematic difference?"))
    print("GPU error / CPU error for N = %s: %s -> %s" % (
        ", ".join(str(n) for n in sample_counts), ", ".join("%.3f" % x for x in gpu_vs_cpu),
        "OK (within 5 %)" if error_ok else "CHECK: the GPU image is not as close to the reference"))

    # 3. CSV.
    os.makedirs(args.out_dir, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    name = re.sub(r"[^A-Za-z0-9]+", "-", device or "gpu").strip("-")
    path = os.path.join(args.out_dir, "%s_gpu-verify_%s.csv" % (name, stamp))
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["# scene %d, reference %s (%s spp CPU), error = RMSE of L/(1+L) without the worst %g %%"
                    " of the pixels, geometry agreement %s %%" % (
                        args.scene, os.path.basename(ref), args.ref_spp, 100 * args.trim,
                        agreement.group(1) if agreement else "?")])
        w.writerow(["renderer", "width", "spp", "render_s", "mean", "diff_pct", "se_pct", "z", "error",
                    "error_ratio", "expected_ratio"])
        w.writerows(rows)
    print("\nCSV: %s" % path)
    if not args.keep:
        print("(images in %s)" % work)


if __name__ == "__main__":
    main()
