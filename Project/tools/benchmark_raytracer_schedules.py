#!/usr/bin/env python3
"""
Which OpenMP schedule is the fastest for the raytracer? Like tools/benchmark_raytracer.py, but
instead of only the number of threads it also goes through the OpenMP schedules
(static / dynamic / guided with different chunk sizes), like the old benchmark_openmp.py did.

What it does:
  1. Writes down the computer (CPU, cores, OS, compiler, build type, OpenMP) and checks that a
     laptop is on the charger and not in an energy saving mode (stops otherwise, unless --force).
  2. Measures --mode sequential ONCE (the reference for speedup and for the image check), and
     --mode openmp for every schedule and every thread count. The schedule is set through
     OMP_SCHEDULE (raytracer uses schedule(runtime)).
  3. Measures in ROUNDS: every round runs every combination once, and every round starts at
     another combination. So the laptop heating up during the measurement hits all
     combinations equally, instead of only the ones measured last.
  4. Takes the median of the rounds, computes speedup and efficiency against sequential, and
     checks that every OpenMP image is EXACTLY the sequential image (rows have their own seed).
  5. Prints the combinations from the fastest to the slowest and writes a CSV to
     benchmarks/results/<cpu>_<variant>_schedules_<date>.csv (columns as benchmark_raytracer.py,
     plus program = raytracer_schedules; tools/merge_results.py does not mix it into the
     thread-scaling tables).

Default schedules (--schedules all): static (one block per thread) and static, dynamic and
guided with chunk sizes --chunks (default 1,4,8,16) = 13 schedules.

Run from the Project folder after a Release build:
  python tools/benchmark_raytracer_schedules.py                         # all schedules, all cores
  python tools/benchmark_raytracer_schedules.py --threads 4,8
  python tools/benchmark_raytracer_schedules.py --schedules static,dynamic,1,guided,1
  python tools/benchmark_raytracer_schedules.py --quick                 # small test (~1 min)
"""

import argparse
import csv
import datetime
import os
import platform
import re
import statistics
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from benchmark_raytracer import (NOT_IMPLEMENTED, PROJECT, compare_images,  # noqa: E402
                                 find_executable, machine_info)


# ------------------------------------------------------------------------------------------
# Shared with benchmark_interactive_schedules.py
# ------------------------------------------------------------------------------------------

WINDOWS_POWER_MODES = {
    "ded574b5-45a0-4f42-8737-46345c09c238": "best performance",
    "3af9b8d9-7c97-431d-ad78-34a8bfea439f": "better performance",
    "00000000-0000-0000-0000-000000000000": "balanced",
    "961cc777-2547-4f9d-8174-7d86181b8a7a": "best power efficiency",
}


def power_state():
    """Returns (description, problems). problems is a list of reasons why the computer may not
    run at full speed (on battery, energy saver, power efficiency mode)."""
    system = platform.system()
    problems = []
    if system == "Windows":
        import ctypes
        import winreg

        class SYSTEM_POWER_STATUS(ctypes.Structure):
            _fields_ = [("ACLineStatus", ctypes.c_ubyte), ("BatteryFlag", ctypes.c_ubyte),
                        ("BatteryLifePercent", ctypes.c_ubyte), ("SystemStatusFlag", ctypes.c_ubyte),
                        ("BatteryLifeTime", ctypes.c_ulong), ("BatteryFullLifeTime", ctypes.c_ulong)]

        st = SYSTEM_POWER_STATUS()
        ctypes.windll.kernel32.GetSystemPowerStatus(ctypes.byref(st))
        on_ac = {0: False, 1: True}.get(st.ACLineStatus)
        saver = st.SystemStatusFlag == 1
        mode = "unknown"
        try:
            key = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                                 r"SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes")
            name = "ActiveOverlayAcPowerScheme" if on_ac else "ActiveOverlayDcPowerScheme"
            guid = winreg.QueryValueEx(key, name)[0].lower()
            mode = WINDOWS_POWER_MODES.get(guid, guid or "balanced")
        except OSError:
            pass
        if on_ac is False:
            problems.append("on battery")
        if saver:
            problems.append("Energy Saver is on")
        if mode == "best power efficiency":
            problems.append("power mode is 'best power efficiency'")
        return ("%s, power mode: %s, energy saver: %s" % (
            "charger" if on_ac else "BATTERY" if on_ac is False else "unknown power",
            mode, "ON" if saver else "off"), problems)
    if system == "Darwin":
        batt = subprocess.run(["pmset", "-g", "batt"], capture_output=True, text=True).stdout
        settings = subprocess.run(["pmset", "-g"], capture_output=True, text=True).stdout
        on_ac = "AC Power" in batt
        low = re.search(r"lowpowermode\s+1", settings) is not None
        if not on_ac:
            problems.append("on battery")
        if low:
            problems.append("Low Power Mode is on")
        return ("%s, low power mode: %s" % ("charger" if on_ac else "BATTERY", "ON" if low else "off"),
                problems)
    try:
        for d in os.listdir("/sys/class/power_supply"):
            p = os.path.join("/sys/class/power_supply", d, "online")
            if os.path.exists(p):
                on_ac = open(p).read().strip() == "1"
                if not on_ac:
                    problems.append("on battery")
                return ("charger" if on_ac else "BATTERY"), problems
    except OSError:
        pass
    return "unknown (desktop?)", problems


def parse_schedules(text, chunks):
    """'all' -> static + {static,dynamic,guided} x chunks. Otherwise a comma separated list in
    which a number belongs to the schedule before it: 'static,dynamic,1,guided,4'."""
    if text.strip() == "all":
        return ["static"] + ["%s,%d" % (k, c) for k in ("static", "dynamic", "guided") for c in chunks]
    out = []
    for part in [p.strip() for p in text.split(",") if p.strip()]:
        if part.isdigit() and out:
            out[-1] += "," + part
        elif part in ("static", "dynamic", "guided"):
            out.append(part)
        else:
            raise SystemExit("unknown schedule: " + part)
    return out


def rounds(configs, repeats):
    """Yields (round, config). Every round runs every config once; round r starts at config r,
    so no config is always measured first (cold laptop) or last (hot laptop)."""
    n = len(configs)
    for r in range(repeats):
        for i in range(n):
            yield r, configs[(r + i) % n]


def check_power(force):
    desc, problems = power_state()
    print("Power    : %s" % desc)
    if problems:
        print("WARNING  : %s - the times would not show the full speed of the computer." % ", ".join(problems))
        if not force:
            sys.exit("Stopped. Plug in the charger / switch to best performance, or use --force.")
    return desc


# ------------------------------------------------------------------------------------------
# Raytracer
# ------------------------------------------------------------------------------------------

def run_once(exe, args, mode, schedule, threads, out_path):
    cmd = [exe, "--scene", str(args.scene), "--width", str(args.width), "--spp", str(args.spp),
           "--depth", str(args.depth), "--seed", str(args.seed), "--mode", mode,
           "--threads", str(threads), "--out", out_path or "none"]
    env = os.environ.copy()
    if schedule != "-":
        env["OMP_SCHEDULE"] = schedule
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=PROJECT, env=env)
    if p.returncode == NOT_IMPLEMENTED:
        sys.exit("raytracer: mode '%s' is not available in this build (built without OpenMP?)" % mode)
    if p.returncode != 0:
        raise RuntimeError("raytracer failed (%d): %s\n%s" % (p.returncode, " ".join(cmd), p.stderr))
    m = re.search(r"RESULT .*render_s=([0-9.]+)", p.stderr)
    if not m:
        raise RuntimeError("no RESULT line in the output of: " + " ".join(cmd))
    return float(m.group(1))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default=None, help="CMake build folder (default: build/Release, build)")
    ap.add_argument("--config", default="Release")
    ap.add_argument("--variant", default="scalar", help="label of this build, e.g. scalar or simd")
    ap.add_argument("--schedules", default="all", help="'all' or e.g. static,dynamic,1,guided,4")
    ap.add_argument("--chunks", default="1,4,8,16", help="chunk sizes for --schedules all")
    ap.add_argument("--threads", default=None, help="comma separated, default: all logical cores")
    ap.add_argument("--repeats", type=int, default=5, help="number of rounds")
    ap.add_argument("--scene", type=int, default=10)
    ap.add_argument("--width", type=int, default=400)
    ap.add_argument("--spp", type=int, default=50)
    ap.add_argument("--depth", type=int, default=10)
    ap.add_argument("--seed", type=int, default=1)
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
        sys.exit("raytracer not found in %s. Build it first (Release)." % ", ".join(build_dirs))

    info = machine_info(build_dir, exe)
    chunks = [int(c) for c in args.chunks.split(",") if c.strip()]
    schedules = parse_schedules(args.schedules, chunks)
    counts = [int(t) for t in args.threads.split(",")] if args.threads else [os.cpu_count() or 1]
    configs = [("sequential", "-", 1)] + [("openmp", s, t) for t in counts for s in schedules]

    print("Computer : %s, %s physical / %s logical cores" % (info["cpu"], info["physical_cores"],
                                                              info["logical_cores"]))
    print("System   : %s, %s, %s build, OpenMP %s" % (info["os"], info["compiler"],
                                                    info["build_type"], info["openmp"]))
    print("Settings : raytracer scene %d, %dx%d, %d spp, depth %d, %d rounds, threads %s" % (
        args.scene, args.width, args.width, args.spp, args.depth, args.repeats, counts))
    print("Schedules: %s" % ", ".join(schedules))
    print("Runs     : %d combinations x %d rounds = %d runs" % (len(configs), args.repeats,
                                                              len(configs) * args.repeats))
    if info["build_type"] and info["build_type"] != "Release":
        print("WARNING  : this is not a Release build, the times are not comparable!")
    print()

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    tmp = tempfile.mkdtemp(prefix="rt-bench-schedules-")
    reference = os.path.join(tmp, "sequential.ppm")
    times = {c: [] for c in configs}
    checks = {}

    for r, (mode, schedule, threads) in rounds(configs, args.repeats):
        first = r == 0
        image = None
        if first:
            image = reference if mode == "sequential" else os.path.join(tmp, "image.ppm")
        t = run_once(exe, args, mode, schedule, threads, image)
        times[(mode, schedule, threads)].append(t)
        if first and mode != "sequential":
            checks[(mode, schedule, threads)] = compare_images(reference, image)
        print("  round %d  %-10s %-11s %3d thread(s): %8.3f s" % (r + 1, mode, schedule, threads, t),
              flush=True)

    seq = statistics.median(times[configs[0]])
    rows = []
    for c in configs:
        mode, schedule, threads = c
        med = statistics.median(times[c])
        speedup = seq / med
        rows.append({"mode": mode, "schedule": schedule, "threads": threads, "times": times[c],
                     "median": med, "speedup": speedup, "efficiency": speedup / threads,
                     "check": checks.get(c, "reference")})

    print("\n%-10s %-11s %7s %10s %8s %10s  %s" % ("mode", "schedule", "threads", "median s",
                                                  "speedup", "efficiency", "image"))
    for r in sorted(rows, key=lambda r: r["median"]):
        print("%-10s %-11s %7d %10.3f %8.2f %9.0f %%  %s" % (
            r["mode"], r["schedule"], r["threads"], r["median"], r["speedup"],
            100 * r["efficiency"], r["check"]))
    best = min((r for r in rows if r["mode"] == "openmp"), key=lambda r: r["median"])
    print("\nFastest: %s with %d threads, %.3f s, speedup %.2f" % (
        best["schedule"], best["threads"], best["median"], best["speedup"]))

    os.makedirs(args.out, exist_ok=True)
    slug = re.sub(r"[^A-Za-z0-9]+", "-", info["cpu"] or info["hostname"]).strip("-")
    path = os.path.join(args.out, "%s_%s_schedules_%s.csv" % (slug, args.variant, stamp))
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
                "power": power, "program": "raytracer_schedules", "variant": args.variant,
                "scene": args.scene, "width": args.width, "spp": args.spp, "depth": args.depth,
                "seed": args.seed, "schedule": r["schedule"], "mode": r["mode"],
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
