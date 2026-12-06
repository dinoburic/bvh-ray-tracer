#!/usr/bin/env python3
"""Benchmark OpenMP scheduling for the BVH ray tracer (Windows/Linux/macOS)."""
import argparse
import csv
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys

RESULT_RE = re.compile(r'\bRESULT\s+([^\r\n]+)')

def parse_result(output):
    match = RESULT_RE.search(output)
    if not match:
        raise ValueError('No RESULT line found:\n' + output[-1500:])
    fields = dict(re.findall(r'([A-Za-z_]+)=([^\s]+)', match.group(1)))
    return float(fields['render_s']), fields

def run(exe, scene, width, spp, depth, mode, threads, schedule, chunk):
    env = os.environ.copy()
    if schedule is not None:
        env['OMP_SCHEDULE'] = f'{schedule},{chunk}'
    command = [str(exe), '--scene', str(scene), '--width', str(width),
               '--spp', str(spp), '--depth', str(depth), '--mode', mode,
               '--threads', str(threads), '--out', 'none']
    result = subprocess.run(command, env=env, capture_output=True, text=True)
    output = result.stdout + '\n' + result.stderr
    if result.returncode != 0:
        raise RuntimeError(f'Command failed ({result.returncode}): {command}\n{output[-1500:]}')
    return parse_result(output)[0]

def save_csv(path, rows, fieldnames):
    with path.open('w', newline='', encoding='utf-8') as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(rows)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--exe', default=None, help='Path to raytracer executable')
    p.add_argument('--scene', type=int, default=10)
    p.add_argument('--width', type=int, default=400)
    p.add_argument('--spp', type=int, default=50)
    p.add_argument('--depth', type=int, default=10)
    p.add_argument('--threads', type=int, default=4)
    p.add_argument('--repeats', type=int, default=5)
    p.add_argument('--chunks', type=int, nargs='+', default=[1, 4, 8, 16])
    p.add_argument('--output-dir', default='benchmark_results/openmp')
    args = p.parse_args()
    if args.repeats < 1 or args.threads < 1 or any(c < 1 for c in args.chunks):
        p.error('repeats, threads, and chunk sizes must be positive')
    candidates = ([Path(args.exe)] if args.exe else
                  [Path('build/Release/raytracer.exe'), Path('build/raytracer.exe'),
                   Path('build/raytracer'), Path('build/Release/raytracer')])
    exe = next((x.resolve() for x in candidates if x.is_file()), None)
    if exe is None:
        p.error('raytracer executable not found; pass --exe PATH')
    out = Path(args.output_dir)
    out.mkdir(parents=True, exist_ok=True)
    configs = [('sequential', '-', 0)] + [(s, s, c) for s in ('static', 'dynamic', 'guided') for c in args.chunks]
    raw = []
    summary = []
    baseline = None
    print(f'Executable: {exe}', flush=True)
    print(f'Scene {args.scene}, width {args.width}, spp {args.spp}, depth {args.depth}, threads {args.threads}', flush=True)
    for index, (label, schedule, chunk) in enumerate(configs, 1):
        times = []
        print(f'[{index}/{len(configs)}] {label}, chunk={chunk}: ', end='', flush=True)
        for rep in range(1, args.repeats + 1):
            mode = 'sequential' if label == 'sequential' else 'openmp'
            t = run(exe, args.scene, args.width, args.spp, args.depth,
                    mode, args.threads, None if mode == 'sequential' else schedule, chunk)
            times.append(t)
            raw.append(dict(mode=mode, schedule=schedule, chunk=chunk, threads=(1 if mode == 'sequential' else args.threads),
                            repetition=rep, render_s=t, scene=args.scene, width=args.width, spp=args.spp, depth=args.depth))
            print(f'{t:.4f} ', end='', flush=True)
        mean = statistics.mean(times)
        median = statistics.median(times)
        if label == 'sequential':
            baseline = mean
        speedup = baseline / mean
        efficiency = (speedup / (1 if label == 'sequential' else args.threads)) * 100
        summary.append(dict(mode=('sequential' if label == 'sequential' else 'openmp'),
                            schedule=schedule, chunk=chunk, threads=(1 if label == 'sequential' else args.threads),
                            mean_s=round(mean, 6), median_s=round(median, 6),
                            min_s=round(min(times), 6), max_s=round(max(times), 6),
                            speedup=round(speedup, 4), efficiency_pct=round(efficiency, 2)))
        print(f'| mean={mean:.4f}s speedup={speedup:.2f}x', flush=True)
        save_csv(out / 'raw_results.csv', raw, list(raw[0]))
        save_csv(out / 'summary.csv', summary, list(summary[0]))
    print(f'\nSaved: {out / "raw_results.csv"} and {out / "summary.csv"}')
    best = min(summary[1:], key=lambda x: x['mean_s'])
    print(f'Best OpenMP configuration: {best["schedule"]},{best["chunk"]} '
          f'({best["mean_s"]:.4f}s, {best["speedup"]:.2f}x)')

if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, ValueError, OSError) as e:
        print(f'ERROR: {e}', file=sys.stderr)
        sys.exit(1)
