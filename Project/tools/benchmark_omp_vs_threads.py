# ==============================================================================================
# DISABLED: every line of this script is commented out.
#
# It compared OpenMP with the hand-written std::thread variant (raytracer/interactive
# --mode threads). The measurements showed that OpenMP is as fast or faster, so the std::thread
# variant was removed from the code and this script can no longer run. Its results are kept in
# benchmarks/results/*_omp-vs-threads*_20261212-184324.csv (interactive) and
# *_omp-vs-threads*_20261212-195524.csv (raytracer). The working version is in git history
# (commit 493522c). What happens with this script is still to be decided by the team.
# ==============================================================================================
#
# #!/usr/bin/env python3
# """
# OpenMP (Osoba 2) vs. hand-written std::thread (Osoba 3): which one is faster, or are they the same?
#
# Both variants are run with the SAME schedule (static / dynamic,c / guided,c), the same number
# of threads and the same image, and their runs are INTERLEAVED (openmp, threads, threads,
# openmp, ...), so that heating up of the laptop or a background program hits both equally.
#
#   raytracer   : render time of one image (render_s, scene + BVH building is not counted).
#                 OpenMP gets the schedule through OMP_SCHEDULE, threads through --schedule.
#                 Every image is checked against the sequential one (must be identical).
#   interactive : time to accumulate --max-spp samples per pixel with --no-window
#                 (the "Reached N spp in X s" line). OpenMP: OMP_NUM_THREADS + OMP_SCHEDULE.
#
# Verdict per (program, schedule, threads):
#   "openmp faster" / "threads faster"  the medians differ by more than --tolerance percent AND
#                                       the min..max ranges of the runs do not overlap,
#   "same (within noise)"               otherwise.
#
# Before measuring, the script checks that the laptop is on the charger and not in an energy
# saving mode (Windows: power line, Energy Saver, power mode overlay; macOS: pmset). On battery
# it stops unless --force is given. The power state is written to the CSV.
#
# Writes two CSV files to benchmarks/results/:
#   <cpu>_omp-vs-threads_<date>.csv          one row per (program, variant, schedule, threads)
#   <cpu>_omp-vs-threads-verdict_<date>.csv  one row per comparison, with the verdict
#
# Run from the Project folder after a Release build (OpenMP must be found by CMake):
#   python tools/benchmark_omp_vs_threads.py
#   python tools/benchmark_omp_vs_threads.py --quick
#   python tools/benchmark_omp_vs_threads.py --threads 1,2,4,8 --repeats 5
# """
#
# import argparse
# import csv
# import datetime
# import os
# import platform
# import re
# import statistics
# import subprocess
# import sys
# import tempfile
#
# sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# from benchmark import PROJECT, compare_images, find_executable, machine_info  # noqa: E402
#
# NOT_IMPLEMENTED = 3
#
#
# # ------------------------------------------------------------------------------------------
# # Power state
# # ------------------------------------------------------------------------------------------
#
# WINDOWS_OVERLAYS = {
#     "ded574b5-45a0-4f42-8737-46345c09c238": "best performance",
#     "00000000-0000-0000-0000-000000000000": "balanced",
#     "961cc777-2547-4f9d-8174-7d86181b8a7a": "best power efficiency",
#     "3af9b8d9-7c97-431d-ad78-34a8bfea439f": "better performance",
# }
#
#
# def power_state():
#     """Returns (on_charger: bool or None, description: str, problems: list of str)."""
#     system = platform.system()
#     problems = []
#
#     if system == "Windows":
#         import ctypes
#         import winreg
#
#         class SYSTEM_POWER_STATUS(ctypes.Structure):
#             _fields_ = [("ACLineStatus", ctypes.c_ubyte), ("BatteryFlag", ctypes.c_ubyte),
#                         ("BatteryLifePercent", ctypes.c_ubyte), ("SystemStatusFlag", ctypes.c_ubyte),
#                         ("BatteryLifeTime", ctypes.c_ulong), ("BatteryFullLifeTime", ctypes.c_ulong)]
#
#         st = SYSTEM_POWER_STATUS()
#         ctypes.windll.kernel32.GetSystemPowerStatus(ctypes.byref(st))
#         on_ac = {0: False, 1: True}.get(st.ACLineStatus)
#         saver = st.SystemStatusFlag == 1
#
#         overlay = ""
#         try:
#             key = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
#                                  r"SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes")
#             name = "ActiveOverlayAcPowerScheme" if on_ac else "ActiveOverlayDcPowerScheme"
#             guid = winreg.QueryValueEx(key, name)[0].lower()
#             overlay = WINDOWS_OVERLAYS.get(guid, guid or "balanced")
#         except OSError:
#             overlay = "unknown"
#
#         plan = ""
#         try:
#             out = subprocess.run(["powercfg", "/getactivescheme"], capture_output=True,
#                                  text=True, timeout=10).stdout
#             m = re.search(r"\(([^)]*)\)", out)
#             plan = m.group(1) if m else ""
#         except Exception:
#             pass
#
#         if on_ac is False:
#             problems.append("on battery")
#         if saver:
#             problems.append("Energy Saver is on")
#         if overlay in ("best power efficiency",):
#             problems.append("power mode is '%s'" % overlay)
#         desc = "%s, power mode: %s, plan: %s, energy saver: %s, battery %d %%" % (
#             "charger" if on_ac else "BATTERY" if on_ac is False else "unknown power",
#             overlay, plan, "ON" if saver else "off", st.BatteryLifePercent)
#         return on_ac, desc, problems
#
#     if system == "Darwin":
#         out = subprocess.run(["pmset", "-g", "batt"], capture_output=True, text=True).stdout
#         on_ac = "AC Power" in out
#         low = subprocess.run(["pmset", "-g"], capture_output=True, text=True).stdout
#         lowpower = re.search(r"lowpowermode\s+1", low) is not None
#         if not on_ac:
#             problems.append("on battery")
#         if lowpower:
#             problems.append("Low Power Mode is on")
#         return on_ac, "%s, low power mode: %s" % ("charger" if on_ac else "BATTERY",
#                                                   "ON" if lowpower else "off"), problems
#
#     # Linux
#     try:
#         for d in os.listdir("/sys/class/power_supply"):
#             p = os.path.join("/sys/class/power_supply", d, "online")
#             if os.path.exists(p):
#                 on_ac = open(p).read().strip() == "1"
#                 if not on_ac:
#                     problems.append("on battery")
#                 return on_ac, "charger" if on_ac else "BATTERY", problems
#     except OSError:
#         pass
#     return None, "unknown (desktop?)", problems
#
#
# # ------------------------------------------------------------------------------------------
# # Running the programs
# # ------------------------------------------------------------------------------------------
#
# def find_interactive(build_dir, config):
#     for sub in [config, "", "Release"]:
#         for n in ["interactive.exe", "interactive"]:
#             p = os.path.join(build_dir, sub, n)
#             if os.path.isfile(p):
#                 return p
#     return None
#
#
# def run_raytracer(exe, args, variant, schedule, threads, out_path):
#     cmd = [exe, "--scene", str(args.scene), "--width", str(args.width), "--spp", str(args.spp),
#            "--depth", str(args.depth), "--seed", str(args.seed), "--threads", str(threads),
#            "--out", out_path or "none"]
#     env = os.environ.copy()
#     if variant == "sequential":
#         cmd += ["--mode", "sequential"]
#     elif variant == "openmp":
#         cmd += ["--mode", "openmp"]
#         env["OMP_SCHEDULE"] = schedule
#     else:
#         cmd += ["--mode", "threads", "--schedule", schedule]
#     p = subprocess.run(cmd, capture_output=True, text=True, cwd=PROJECT, env=env)
#     if p.returncode == NOT_IMPLEMENTED:
#         sys.exit("raytracer: mode '%s' is not available in this build (OpenMP not found?)" % variant)
#     if p.returncode != 0:
#         raise RuntimeError("raytracer failed (%d): %s\n%s" % (p.returncode, " ".join(cmd), p.stderr))
#     m = re.search(r"RESULT .*render_s=([0-9.]+)", p.stderr)
#     if not m:
#         raise RuntimeError("no RESULT line in: " + " ".join(cmd))
#     return float(m.group(1))
#
#
# def run_interactive(exe, args, variant, schedule, threads, out_dir):
#     cmd = [exe, "--width", str(args.width), "--depth", str(args.depth),
#            "--max-spp", str(args.max_spp), "--no-window", "--out", out_dir]
#     env = os.environ.copy()
#     if variant == "openmp":
#         cmd += ["--mode", "openmp"]
#         env["OMP_NUM_THREADS"] = str(threads)
#         env["OMP_SCHEDULE"] = schedule
#     else:
#         cmd += ["--mode", "threads", "--threads", str(threads), "--schedule", schedule]
#     p = subprocess.run(cmd, capture_output=True, text=True, cwd=PROJECT, env=env)
#     m = re.search(r"Reached\s+\d+\s+spp\s+in\s+([0-9.eE+-]+)\s+s", p.stderr + p.stdout)
#     if p.returncode != 0 or not m:
#         raise RuntimeError("interactive failed (%d): %s\n%s" % (p.returncode, " ".join(cmd), p.stderr))
#     return float(m.group(1))
#
#
# # ------------------------------------------------------------------------------------------
# # Verdict
# # ------------------------------------------------------------------------------------------
#
# def verdict(omp, thr, tolerance):
#     """omp, thr: lists of times. Returns (diff_percent, text). diff > 0: threads are faster."""
#     m_omp, m_thr = statistics.median(omp), statistics.median(thr)
#     diff = 100.0 * (m_omp - m_thr) / m_omp
#     overlap = min(omp) <= max(thr) and min(thr) <= max(omp)
#     if abs(diff) <= tolerance or overlap:
#         return diff, "same (within noise)"
#     return diff, "threads faster" if diff > 0 else "openmp faster"
#
#
# def split_schedules(text):
#     out = []
#     for part in [p.strip() for p in text.split(",") if p.strip()]:
#         if part.isdigit() and out:
#             out[-1] += "," + part
#         else:
#             out.append(part)
#     return out
#
#
# # ------------------------------------------------------------------------------------------
# # Main
# # ------------------------------------------------------------------------------------------
#
# def main():
#     ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
#     ap.add_argument("--build", default=None, help="CMake build folder (default: build/Release, build)")
#     ap.add_argument("--config", default="Release")
#     ap.add_argument("--schedules", default="static,dynamic,1,guided,1")
#     ap.add_argument("--threads", default=None, help="comma separated, default: all logical cores")
#     ap.add_argument("--programs", default="raytracer,interactive")
#     ap.add_argument("--repeats", type=int, default=5)
#     ap.add_argument("--scene", type=int, default=10)
#     ap.add_argument("--width", type=int, default=400)
#     ap.add_argument("--spp", type=int, default=50, help="raytracer samples per pixel")
#     ap.add_argument("--max-spp", type=int, default=50, help="interactive: accumulate this many spp")
#     ap.add_argument("--depth", type=int, default=10)
#     ap.add_argument("--seed", type=int, default=1)
#     ap.add_argument("--tolerance", type=float, default=3.0,
#                     help="differences of the medians up to this many percent count as the same")
#     ap.add_argument("--force", action="store_true", help="measure even on battery")
#     ap.add_argument("--quick", action="store_true", help="200x200, 10 spp, 2 repeats")
#     ap.add_argument("--out", default=os.path.join(PROJECT, "benchmarks", "results"))
#     args = ap.parse_args()
#     if args.quick:
#         args.width, args.spp, args.max_spp, args.repeats = 200, 10, 10, 2
#
#     on_ac, power_desc, problems = power_state()
#     print("Power    : %s" % power_desc)
#     if problems:
#         print("WARNING  : %s. The times would not show the full speed of the computer." % ", ".join(problems))
#         if not args.force:
#             sys.exit("Stopped. Plug in the charger / switch to best performance, or use --force.")
#
#     build_dirs = [args.build] if args.build else [os.path.join(PROJECT, "build", "Release"),
#                                                    os.path.join(PROJECT, "build")]
#     rt_exe = it_exe = build_dir = None
#     for d in build_dirs:
#         rt_exe = find_executable(d, args.config)
#         if rt_exe:
#             build_dir = d
#             it_exe = find_interactive(d, args.config)
#             break
#     if not rt_exe:
#         sys.exit("raytracer not found in %s. Build it first (Release)." % ", ".join(build_dirs))
#
#     programs = [p.strip() for p in args.programs.split(",") if p.strip()]
#     if "interactive" in programs and not it_exe:
#         print("interactive not found, measuring only raytracer")
#         programs = [p for p in programs if p != "interactive"]
#
#     info = machine_info(build_dir)
#     schedules = split_schedules(args.schedules)
#     counts = [int(t) for t in args.threads.split(",")] if args.threads else [os.cpu_count() or 1]
#     print("Computer : %s, %s physical / %s logical cores, %s" % (
#         info["cpu"], info["physical_cores"], info["logical_cores"], info["compiler"]))
#     print("Settings : %dx%d, raytracer %d spp, interactive %d spp, depth %d, %d repeats, threads %s" % (
#         args.width, args.width, args.spp, args.max_spp, args.depth, args.repeats, counts))
#     print("Schedules: %s\n" % schedules)
#
#     tmp = tempfile.mkdtemp(prefix="rt-omp-vs-threads-")
#     stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
#     results = []    # one dict per (program, variant, schedule, threads)
#     verdicts = []
#
#     seq_median = None
#     seq_ref = os.path.join(tmp, "sequential.ppm")
#     if "raytracer" in programs:
#         times = [run_raytracer(rt_exe, args, "sequential", "", 1, seq_ref if r == 0 else None)
#                  for r in range(args.repeats)]
#         seq_median = statistics.median(times)
#         results.append({"program": "raytracer", "variant": "sequential", "schedule": "-",
#                         "threads": 1, "times": times, "check": "reference"})
#         print("raytracer sequential: %.3f s (median of %d)\n" % (seq_median, len(times)))
#
#     header = "%-11s %-11s %7s %10s %10s %8s  %s" % ("program", "schedule", "threads", "openmp s",
#                                                     "threads s", "diff", "verdict")
#     print(header)
#     print("-" * len(header))
#
#     for program in programs:
#         for threads in counts:
#             for sched in schedules:
#                 times = {"openmp": [], "threads": []}
#                 checks = {"openmp": "", "threads": ""}
#                 for r in range(args.repeats):
#                     order = ["openmp", "threads"] if r % 2 == 0 else ["threads", "openmp"]
#                     for variant in order:
#                         if program == "raytracer":
#                             image = os.path.join(tmp, "%s.ppm" % variant) if r == 0 else None
#                             t = run_raytracer(rt_exe, args, variant, sched, threads, image)
#                             if image:
#                                 checks[variant] = compare_images(seq_ref, image)
#                         else:
#                             t = run_interactive(it_exe, args, variant, sched, threads,
#                                                 os.path.join(tmp, "img"))
#                         times[variant].append(t)
#
#                 diff, text = verdict(times["openmp"], times["threads"], args.tolerance)
#                 m_omp = statistics.median(times["openmp"])
#                 m_thr = statistics.median(times["threads"])
#                 print("%-11s %-11s %7d %10.3f %10.3f %+7.1f%%  %s" % (
#                     program, sched, threads, m_omp, m_thr, diff, text), flush=True)
#                 for variant in ("openmp", "threads"):
#                     results.append({"program": program, "variant": variant, "schedule": sched,
#                                     "threads": threads, "times": times[variant],
#                                     "check": checks[variant] or "-"})
#                 verdicts.append({"program": program, "schedule": sched, "threads": threads,
#                                  "openmp_median_s": m_omp, "threads_median_s": m_thr,
#                                  "openmp_min_s": min(times["openmp"]), "openmp_max_s": max(times["openmp"]),
#                                  "threads_min_s": min(times["threads"]), "threads_max_s": max(times["threads"]),
#                                  "threads_faster_by_percent": diff, "verdict": text})
#
#     # Summary over all comparisons.
#     print()
#     for program in programs:
#         v = [x for x in verdicts if x["program"] == program]
#         if not v:
#             continue
#         counts_v = {k: sum(1 for x in v if x["verdict"] == k)
#                     for k in ("openmp faster", "threads faster", "same (within noise)")}
#         print("%-11s openmp faster: %d, threads faster: %d, same: %d   (of %d comparisons)" % (
#             program, counts_v["openmp faster"], counts_v["threads faster"],
#             counts_v["same (within noise)"], len(v)))
#
#     # CSV files.
#     os.makedirs(args.out, exist_ok=True)
#     slug = re.sub(r"[^A-Za-z0-9]+", "-", info["cpu"] or info["hostname"]).strip("-")
#     common = {"cpu": info["cpu"], "os": info["os"], "compiler": info["compiler"],
#               "physical_cores": info["physical_cores"], "logical_cores": info["logical_cores"],
#               "power": power_desc, "width": args.width, "depth": args.depth, "date": stamp}
#
#     path1 = os.path.join(args.out, "%s_omp-vs-threads_%s.csv" % (slug, stamp))
#     f1 = ["cpu", "os", "compiler", "physical_cores", "logical_cores", "power", "program",
#           "variant", "schedule", "threads", "width", "spp", "depth", "repeats", "median_s",
#           "min_s", "max_s", "all_s", "speedup_vs_sequential", "image_check", "date"]
#     with open(path1, "w", newline="", encoding="utf-8") as f:
#         w = csv.DictWriter(f, fieldnames=f1)
#         w.writeheader()
#         for r in results:
#             med = statistics.median(r["times"])
#             row = dict(common)
#             row.update({
#                 "program": r["program"], "variant": r["variant"], "schedule": r["schedule"],
#                 "threads": r["threads"],
#                 "spp": args.spp if r["program"] == "raytracer" else args.max_spp,
#                 "repeats": len(r["times"]), "median_s": "%.4f" % med,
#                 "min_s": "%.4f" % min(r["times"]), "max_s": "%.4f" % max(r["times"]),
#                 "all_s": " ".join("%.4f" % t for t in r["times"]),
#                 "speedup_vs_sequential": "%.3f" % (seq_median / med)
#                 if (seq_median and r["program"] == "raytracer") else "",
#                 "image_check": r["check"]})
#             w.writerow(row)
#
#     path2 = os.path.join(args.out, "%s_omp-vs-threads-verdict_%s.csv" % (slug, stamp))
#     f2 = ["cpu", "power", "program", "schedule", "threads", "repeats", "openmp_median_s",
#           "threads_median_s", "openmp_min_s", "openmp_max_s", "threads_min_s", "threads_max_s",
#           "threads_faster_by_percent", "tolerance_percent", "verdict", "date"]
#     with open(path2, "w", newline="", encoding="utf-8") as f:
#         w = csv.DictWriter(f, fieldnames=f2)
#         w.writeheader()
#         for v in verdicts:
#             row = {"cpu": info["cpu"], "power": power_desc, "repeats": args.repeats,
#                    "tolerance_percent": args.tolerance, "date": stamp}
#             row.update({k: ("%.4f" % val if isinstance(val, float) else val) for k, val in v.items()})
#             row["threads_faster_by_percent"] = "%.1f" % v["threads_faster_by_percent"]
#             w.writerow(row)
#
#     print("\nWritten: %s" % os.path.relpath(path1, PROJECT))
#     print("Written: %s" % os.path.relpath(path2, PROJECT))
#     if args.quick:
#         print("(--quick results are only a test; delete these files, do not commit them)")
#
#
# if __name__ == "__main__":
#     main()
