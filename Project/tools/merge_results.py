#!/usr/bin/env python3
"""
Joins the CSV files that tools/benchmark_raytracer.py and tools/benchmark_interactive.py wrote
on all computers (benchmarks/results/*.csv) into one Markdown summary: benchmarks/summary.md,
with one part for the raytracer and one for the interactive viewer.

  python3 tools/merge_results.py

If the same program, computer, variant, mode and thread count appear in several files (the
benchmark was repeated), the newest measurement is used. Per program, only rows with the same
settings as the most common setting are compared, so a stray --quick test does not end up in
the tables. Other CSV files in benchmarks/results (with other columns) are skipped.
"""

import collections
import csv
import glob
import os

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
RESULTS = os.path.join(PROJECT, "benchmarks", "results")
SUMMARY = os.path.join(PROJECT, "benchmarks", "summary.md")

# Columns that both benchmark scripts write. CSVs of benchmark_raytracer.py have no "program"
# column (older files), so a missing program means raytracer.
BENCHMARK_COLUMNS = {"cpu", "variant", "mode", "threads", "scene", "width", "spp", "depth",
                     "median_s", "speedup", "image_check", "date"}

PROGRAMS = [
    ("raytracer", "Raytracer",
     lambda scene, width, spp, depth:
     "Scena %s, %sx%s, %s spp, dubina %s. Vrijeme je medijan ponavljanja, bez izgradnje scene "
     "i BVH-a. Ubrzanje je u odnosu na sekvencijalnu verziju istog računara i iste varijante. "
     "Slika svake paralelne verzije se poredi sa sekvencijalnom." % (scene, width, width, spp, depth)),
    ("interactive", "Interactive (vremenska akumulacija)",
     lambda scene, width, spp, depth:
     "Finalna scena, %sx%s, akumulacija do %s spp, dubina %s, bez prozora. Vrijeme je medijan "
     "ponavljanja (do zadnjeg spp), bez izgradnje scene i BVH-a. Ubrzanje je u odnosu na "
     "--mode sequential istog računara i iste varijante. Slika se ne poredi, jer interactive "
     "nema sjeme po redu." % (width, width, spp, depth)),
]


def read_rows():
    rows = []
    for path in sorted(glob.glob(os.path.join(RESULTS, "*.csv"))):
        with open(path, newline="", encoding="utf-8") as f:
            reader = csv.DictReader(f)
            if not BENCHMARK_COLUMNS <= set(reader.fieldnames or []):
                print("Skipped (not a benchmark_raytracer / benchmark_interactive CSV):",
                      os.path.basename(path))
                continue
            for r in reader:
                r["program"] = r.get("program") or "raytracer"
                rows.append(r)
    return rows


def program_part(program, title, description, rows):
    """Markdown lines for one program, or [] if there are no rows for it."""
    rows = [r for r in rows if r["program"] == program]
    if not rows:
        return []

    setting = lambda r: (r["scene"], r["width"], r["spp"], r["depth"])
    common = collections.Counter(setting(r) for r in rows).most_common(1)[0][0]
    skipped = sum(1 for r in rows if setting(r) != common)
    rows = [r for r in rows if setting(r) == common]

    # Newest measurement per (cpu, variant, mode, threads).
    latest = {}
    for r in sorted(rows, key=lambda r: r["date"]):
        latest[(r["cpu"], r["variant"], r["mode"], int(r["threads"]))] = r
    rows = list(latest.values())
    cpus = sorted({r["cpu"] for r in rows})

    out = ["## %s\n" % title,
           description(*common) + "\n"]
    if skipped:
        out.append("(%d redova s drugim postavkama nije uzeto u obzir.)\n" % skipped)

    out.append("### Najbolji rezultat po računaru\n")
    out.append("| Procesor | Varijanta | Način | Raspored | Sekvencijalno (s) | Najbolje (s) | Niti | Ubrzanje | Slika |")
    out.append("|---|---|---|---|---|---|---|---|---|")
    for cpu in cpus:
        for variant in sorted({r["variant"] for r in rows if r["cpu"] == cpu}):
            sel = [r for r in rows if r["cpu"] == cpu and r["variant"] == variant]
            seq = next((r for r in sel if r["mode"] == "sequential"), None)
            cand = [r for r in sel if r["mode"] == "openmp"]
            if not cand:
                continue
            best = min(cand, key=lambda r: float(r["median_s"]))
            out.append("| %s | %s | %s | %s | %s | %s | %s | %.2f | %s |" % (
                cpu, variant, best["mode"], best.get("schedule") or "OMP_SCHEDULE",
                seq["median_s"] if seq else "—", best["median_s"], best["threads"],
                float(best["speedup"]), best["image_check"]))
    out.append("")

    out.append("### Ubrzanje po broju niti\n")
    for cpu in cpus:
        sel = [r for r in rows if r["cpu"] == cpu and r["mode"] != "sequential"]
        if not sel:
            continue
        counts = sorted({int(r["threads"]) for r in sel})
        out.append("#### %s\n" % cpu)
        out.append("| Varijanta / način | " + " | ".join(str(c) for c in counts) + " |")
        out.append("|---|" + "---|" * len(counts))
        for variant, mode in sorted({(r["variant"], r["mode"]) for r in sel}):
            cells = []
            for c in counts:
                r = latest.get((cpu, variant, mode, c))
                cells.append("%.2f" % float(r["speedup"]) if r else "—")
            out.append("| %s / %s | %s |" % (variant, mode, " | ".join(cells)))
        out.append("")

    # Only the raytracer image is compared with the sequential one.
    bad = [r for r in rows if program == "raytracer" and r["mode"] != "sequential"
           and r["image_check"] != "identical"]
    if bad:
        out.append("### Upozorenje: slika nije ista kao sekvencijalna\n")
        for r in bad:
            out.append("- %s, %s / %s, %s niti: %s" % (r["cpu"], r["variant"], r["mode"],
                                                       r["threads"], r["image_check"]))
        out.append("")
    return out


def main():
    rows = read_rows()
    if not rows:
        raise SystemExit("No benchmark CSV files in " + RESULTS)

    out = ["# Rezultati mjerenja\n"]

    out.append("## Računari\n")
    out.append("| Procesor | Arhitektura | Jezgre (fizičke / logičke) | OS | Kompajler |")
    out.append("|---|---|---|---|---|")
    for cpu in sorted({r["cpu"] for r in rows}):
        r = max((x for x in rows if x["cpu"] == cpu), key=lambda x: x["date"])
        cores = "%s / %s" % (r["physical_cores"], r["logical_cores"])
        if r["performance_cores"]:
            cores += " (%s P + %s E)" % (r["performance_cores"], r["efficiency_cores"])
        out.append("| %s | %s | %s | %s | %s |" % (cpu, r["arch"], cores, r["os"], r["compiler"]))
    out.append("")

    for program, title, description in PROGRAMS:
        out.extend(program_part(program, title, description, rows))

    with open(SUMMARY, "w", encoding="utf-8") as f:
        f.write("\n".join(out))
    print("Written:", os.path.relpath(SUMMARY, PROJECT))


if __name__ == "__main__":
    main()
