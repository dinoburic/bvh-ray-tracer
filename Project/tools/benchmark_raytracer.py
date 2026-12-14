#!/usr/bin/env python3
"""
Benchmark of the raytracer for Checkpoint 4 (sequential vs. OpenMP, + SIMD).
The interactive viewer is measured by tools/benchmark_interactive.py.

Everybody runs THIS script on their own computer, with the same settings, and commits the CSV
it writes to benchmarks/results/. tools/merge_results.py then joins the CSVs of all computers (raytracer and interactive).

What it does:
  1. Writes down the computer: CPU, cores, OS, compiler, build type.
  2. Runs raytracer for every mode (sequential, openmp) and every thread count,
     several times, and takes the median render time (scene + BVH building is not counted).
  3. Checks that every parallel image is EXACTLY the same as the sequential image of the same
     build (every row has its own random seed, so a correct parallel render must give the same
     pixels). If it is not, the RMSE of the pixel values (0-255) is shown instead.
  4. Prints speedup and efficiency and writes everything to a CSV file.

Only the Python standard library is used (Python 3.8+), so it runs on macOS, Windows and Linux.

Examples (run from the Project folder, after building in Release):
  python3 tools/benchmark_raytracer.py                # default measurement (about 10-30 min)
  python3 tools/benchmark_raytracer.py --quick        # small test that everything works (~1 min)
  python3 tools/benchmark_raytracer.py --bvh bvh4-simd   # BVH variant, see src/bvh4.h
  python3 tools/benchmark_raytracer.py --modes openmp --threads 1,2,4,8
"""

import argparse
import csv
import datetime
import glob
import math
import os
import platform
import re
import socket
import statistics
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
NOT_IMPLEMENTED = 3   # exit code of raytracer for a mode that is not available (no OpenMP)


# ------------------------------------------------------------------------------------------
# Information about the computer
# ------------------------------------------------------------------------------------------

def run_text(cmd):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=20).stdout.strip()
    except Exception:
        return ""


def machine_info(build_dir, exe=None):
    info = {
        "hostname": socket.gethostname(),
        "os": platform.system() + " " + platform.release(),
        "arch": platform.machine(),
        "cpu": "",
        "physical_cores": "",
        "logical_cores": str(os.cpu_count() or ""),
        "performance_cores": "",
        "efficiency_cores": "",
        "memory_gb": "",
    }
    system = platform.system()

    if system == "Darwin":
        sysctl = lambda key: run_text(["sysctl", "-n", key])
        info["os"] = "macOS " + platform.mac_ver()[0]
        info["cpu"] = sysctl("machdep.cpu.brand_string")
        info["physical_cores"] = sysctl("hw.physicalcpu")
        info["performance_cores"] = sysctl("hw.perflevel0.physicalcpu")
        info["efficiency_cores"] = sysctl("hw.perflevel1.physicalcpu")
        mem = sysctl("hw.memsize")
        if mem.isdigit():
            info["memory_gb"] = str(round(int(mem) / 2**30))

    elif system == "Windows":
        try:
            import winreg
            key = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                                 r"HARDWARE\DESCRIPTION\System\CentralProcessor\0")
            info["cpu"] = winreg.QueryValueEx(key, "ProcessorNameString")[0].strip()
        except Exception:
            info["cpu"] = platform.processor()
        cores = run_text(["powershell", "-NoProfile", "-Command",
                          "(Get-CimInstance Win32_Processor | Measure-Object -Property "
                          "NumberOfCores -Sum).Sum"])
        info["physical_cores"] = cores if cores.isdigit() else ""
        mem = run_text(["powershell", "-NoProfile", "-Command",
                        "(Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory"])
        if mem.isdigit():
            info["memory_gb"] = str(round(int(mem) / 2**30))

    else:  # Linux
        try:
            text = open("/proc/cpuinfo").read()
            m = re.search(r"model name\s*:\s*(.+)", text)
            info["cpu"] = m.group(1).strip() if m else platform.processor()
            pairs = set(re.findall(r"physical id\s*:\s*(\d+).*?core id\s*:\s*(\d+)", text, re.S))
            if pairs:
                info["physical_cores"] = str(len(pairs))
        except Exception:
            pass
        try:
            m = re.search(r"MemTotal:\s*(\d+)", open("/proc/meminfo").read())
            info["memory_gb"] = str(round(int(m.group(1)) / 2**20))
        except Exception:
            pass

    # Compiler and build type, from the CMake build folder. With Visual Studio (and other
    # multi-config generators) the program is in build/Release/, but CMakeCache.txt and
    # CMakeFiles/ are one folder up, in build/: look in both.
    info["compiler"], info["build_type"], info["openmp"] = "", "", ""
    cmake_dir = next((d for d in [build_dir, os.path.dirname(os.path.normpath(build_dir))]
                      if os.path.exists(os.path.join(d, "CMakeCache.txt"))), None)
    if cmake_dir:
        for f in glob.glob(os.path.join(cmake_dir, "CMakeFiles", "*", "CMakeCXXCompiler.cmake")):
            text = open(f, encoding="utf-8", errors="replace").read()
            cid = re.search(r'set\(CMAKE_CXX_COMPILER_ID "([^"]*)"\)', text)
            ver = re.search(r'set\(CMAKE_CXX_COMPILER_VERSION "([^"]*)"\)', text)
            info["compiler"] = ((cid.group(1) if cid else "") + " " + (ver.group(1) if ver else "")).strip()
        text = open(os.path.join(cmake_dir, "CMakeCache.txt"), encoding="utf-8", errors="replace").read()
        bt = re.search(r"^CMAKE_BUILD_TYPE:\w+=(.*)$", text, re.M)
        info["build_type"] = bt.group(1).strip() if bt else ""
        configs = re.search(r"^CMAKE_CONFIGURATION_TYPES:\w+=(.*)$", text, re.M)
        if not info["build_type"] and configs and exe:
            # Multi-config build: the configuration is the name of the program's folder.
            folder = os.path.basename(os.path.dirname(os.path.abspath(exe)))
            if folder in configs.group(1).split(";"):
                info["build_type"] = folder
        # "on (-openmp)" / "off". Not just the flag: a CSV cell that starts with '-' is read as a
        # formula by Excel (#NAME?).
        omp = re.search(r"^OpenMP_CXX_FLAGS:\w+=(.*)$", text, re.M)
        flags = omp.group(1).strip() if omp else ""
        info["openmp"] = "on (%s)" % flags if flags else "off"
    return info


# ------------------------------------------------------------------------------------------
# Running raytracer
# ------------------------------------------------------------------------------------------

def find_executable(build_dir, config):
    names = ["raytracer.exe", "raytracer"]
    for sub in [config, "", "Release", "RelWithDebInfo"]:
        for n in names:
            p = os.path.join(build_dir, sub, n)
            if os.path.isfile(p):
                return p
    return None


def run_once(exe, args, mode, threads, out_path):
    cmd = [exe, "--scene", str(args.scene), "--width", str(args.width), "--spp", str(args.spp),
           "--depth", str(args.depth), "--seed", str(args.seed), "--mode", mode,
           "--threads", str(threads), "--out", out_path or "none"]
    if args.bvh:
        cmd += ["--bvh", args.bvh]
    env = os.environ.copy()
    env["OMP_SCHEDULE"] = args.schedule     # the OpenMP schedule (raytracer uses schedule(runtime))
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=PROJECT, env=env)
    if p.returncode == NOT_IMPLEMENTED:
        return None, "not available"
    if p.returncode != 0:
        raise RuntimeError("raytracer failed (%d): %s\n%s" % (p.returncode, " ".join(cmd), p.stderr))
    m = re.search(r"RESULT .*render_s=([0-9.]+)", p.stderr)
    if not m:
        raise RuntimeError("no RESULT line in the output of: " + " ".join(cmd))
    return float(m.group(1)), ""


def read_ppm(path):
    with open(path) as f:
        tokens = f.read().split()
    return [int(t) for t in tokens[4:]]   # skip "P3 width height 255"


def compare_images(a_path, b_path):
    """Returns 'identical' or 'RMSE x.xx' (pixel values 0-255)."""
    with open(a_path, "rb") as fa, open(b_path, "rb") as fb:
        if fa.read() == fb.read():
            return "identical"
    a, b = read_ppm(a_path), read_ppm(b_path)
    if len(a) != len(b):
        return "different size"
    rmse = math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)) / len(a))
    return "RMSE %.2f" % rmse


# ------------------------------------------------------------------------------------------
# Main
# ------------------------------------------------------------------------------------------

def default_thread_counts():
    n = os.cpu_count() or 1
    counts, t = [], 1
    while t < n:
        counts.append(t)
        t *= 2
    counts.append(n)
    return counts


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
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--scene", type=int, default=10)
    ap.add_argument("--width", type=int, default=400)
    ap.add_argument("--spp", type=int, default=100)
    ap.add_argument("--depth", type=int, default=20)
    ap.add_argument("--seed", type=int, default=1)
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
        sys.exit("raytracer not found in %s. Build it first (Release)." % ", ".join(build_dirs))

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
    print("Settings : scene %d, %dx%d, %d spp, depth %d, %d repeats, threads %s, schedule %s" % (
        args.scene, args.width, args.width, args.spp, args.depth, args.repeats, counts, args.schedule))
    if info["build_type"] and info["build_type"] != "Release":
        print("WARNING  : this is not a Release build, the times are not comparable!")
    print("Tip      : laptop on the charger, high-performance power mode, other programs closed.\n")

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    tmp = tempfile.mkdtemp(prefix="rt-bench-")
    reference = os.path.join(tmp, "sequential.ppm")
    rows = []

    for mode in modes:
        for threads in ([1] if mode == "sequential" else counts):
            times, note, check = [], "", ""
            for r in range(args.repeats):
                image = None
                if r == 0:
                    image = reference if mode == "sequential" else os.path.join(tmp, "%s_%d.ppm" % (mode, threads))
                seconds, note = run_once(exe, args, mode, threads, image)
                if seconds is None:
                    break
                times.append(seconds)
                if r == 0 and mode != "sequential" and os.path.exists(reference):
                    check = compare_images(reference, image)
                print("  %-10s %3d thread(s)  run %d: %8.3f s" % (mode, threads, r + 1, seconds), flush=True)
            if not times:
                print("  %-10s %3d thread(s)  %s, skipped" % (mode, threads, note))
                if mode != "sequential":
                    break   # the other thread counts would be skipped too
                continue
            rows.append({"mode": mode, "threads": threads, "times": times,
                         "median": statistics.median(times), "check": check or "reference"})

    seq = next((r["median"] for r in rows if r["mode"] == "sequential"), None)
    print("\n%-10s %7s %10s %8s %10s  %s" % ("mode", "threads", "median s", "speedup", "efficiency", "image"))
    for r in rows:
        speedup = seq / r["median"] if seq else float("nan")
        r["speedup"], r["efficiency"] = speedup, speedup / r["threads"]
        print("%-10s %7d %10.3f %8.2f %9.0f %%  %s" % (
            r["mode"], r["threads"], r["median"], speedup, 100 * r["efficiency"], r["check"]))

    os.makedirs(args.out, exist_ok=True)
    slug = re.sub(r"[^A-Za-z0-9]+", "-", info["cpu"] or info["hostname"]).strip("-")
    path = os.path.join(args.out, "%s_%s_%s.csv" % (slug, args.variant, stamp))
    fields = ["cpu", "arch", "os", "compiler", "build_type", "openmp", "physical_cores",
              "logical_cores", "performance_cores", "efficiency_cores", "memory_gb", "variant",
              "scene", "width", "spp", "depth", "seed", "schedule", "mode", "threads", "repeats",
              "median_s", "min_s", "max_s", "all_s", "speedup", "efficiency", "image_check", "date"]
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for r in rows:
            row = {k: info.get(k, "") for k in fields}
            row.update({
                "variant": args.variant, "scene": args.scene, "width": args.width,
                "spp": args.spp, "depth": args.depth, "seed": args.seed,
                "schedule": args.schedule if r["mode"] == "openmp" else "-", "mode": r["mode"],
                "threads": r["threads"], "repeats": len(r["times"]),
                "median_s": "%.4f" % r["median"], "min_s": "%.4f" % min(r["times"]),
                "max_s": "%.4f" % max(r["times"]),
                "all_s": " ".join("%.4f" % t for t in r["times"]),
                "speedup": "%.3f" % r["speedup"], "efficiency": "%.3f" % r["efficiency"],
                "image_check": r["check"], "date": stamp})
            w.writerow(row)
    print("\nWritten: %s" % os.path.relpath(path, PROJECT))
    if args.quick:
        print("(--quick results are only a test; delete this file, do not commit it)")


if __name__ == "__main__":
    main()
