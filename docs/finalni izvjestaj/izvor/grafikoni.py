import csv, glob, os, sys
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

RES = sys.argv[1]   # benchmarks/results
OUT = sys.argv[2]   # output folder
os.makedirs(OUT, exist_ok=True)

BLUE, ORANGE, AQUA, YELLOW, GRAY = "#257de0", "#f47230", "#00b894", "#f2a600", "#b5b5b5"
TXT, TXT2, GRID = "#191919", "#666666", "#e6e6e6"

plt.rcParams.update({
    "font.family": "DejaVu Sans", "font.size": 10, "axes.edgecolor": GRID,
    "axes.labelcolor": TXT, "xtick.color": TXT2, "ytick.color": TXT2,
    "axes.titlesize": 10.5, "axes.titlecolor": TXT, "axes.titlelocation": "left",
    "axes.spines.top": False, "axes.spines.right": False,
    "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.8,
    "axes.axisbelow": True, "legend.frameon": False, "savefig.dpi": 200,
})

def f(x, d=2):  # bosanski decimalni zarez
    return f"{x:.{d}f}".replace(".", ",")

def load(pattern):
    fn = glob.glob(os.path.join(RES, pattern))
    assert len(fn) == 1, (pattern, fn)
    return list(csv.DictReader(open(fn[0])))

def scaling(pattern):
    rows = load(pattern)
    seq = float([r for r in rows if r["mode"] == "sequential"][0]["median_s"])
    par = [(int(r["threads"]), float(r["median_s"])) for r in rows if r["mode"] == "openmp"]
    return seq, par

def save(fig, name):
    fig.savefig(os.path.join(OUT, name), bbox_inches="tight", facecolor="white")
    plt.close(fig)

# ---------------------------------------------------------------- 1. BVH vs bez BVH (CP2)
fig, axs = plt.subplots(1, 2, figsize=(7.2, 2.3))
for ax, (title, nb, b) in zip(axs, [
        ("Scena 1 (~480 sfera)", 2.74, 0.97),
        ("Finalna scena (~3400 objekata)", 73.2, 1.93)]):
    bars = ax.barh(["sa BVH", "bez BVH"], [b, nb], color=[BLUE, GRAY], height=0.6)
    for rect, v in zip(bars, [b, nb]):
        ax.text(rect.get_width() + nb * 0.02, rect.get_y() + rect.get_height() / 2,
                f"{f(v)} s", va="center", color=TXT, fontsize=9.5)
    ax.set_xlim(0, nb * 1.3)
    ax.set_title(f"{title}: {f(nb / b, 1) if nb / b < 10 else round(nb / b)}× brže")
    ax.grid(axis="y", visible=False)
    ax.set_xlabel("vrijeme renderovanja (s)")
fig.tight_layout(w_pad=3)
save(fig, "bvh_vs_bez_bvh.png")

# ---------------------------------------------------------------- 2. profil (CP3)
prof = [("aabb::hit (test kutije)", 25.4), ("sphere::get_sphere_uv", 15.2),
        ("constant_medium::hit (magla)", 8.2), ("quad::hit", 8.1), ("bvh_node::hit", 5.3),
        ("random_double", 4.3), ("vec3::operator[]", 4.1), ("sphere::hit", 4.0),
        ("hittable_list::hit", 3.9), ("dot", 2.7)][::-1]
fig, ax = plt.subplots(figsize=(6.4, 3.0))
cols = [BLUE if "aabb" in n or "bvh_node" in n else GRAY for n, _ in prof]
bars = ax.barh([n for n, _ in prof], [v for _, v in prof], color=cols, height=0.65)
for rect, (_, v) in zip(bars, prof):
    ax.text(rect.get_width() + 0.4, rect.get_y() + rect.get_height() / 2, f"{f(v, 1)} %",
            va="center", fontsize=9, color=TXT)
ax.set_xlim(0, 30)
ax.set_xlabel("udio ukupnog vremena (%)")
ax.grid(axis="y", visible=False)
ax.tick_params(axis="y", labelsize=9, colors=TXT)
save(fig, "profil_metode.png")

# ---------------------------------------------------------------- 3. sekvencijalno vs paralelno (vrijeme)
m5_seq, m5 = scaling("Apple-M5_binary_*.csv")
i5_seq, i5 = scaling("11th-Gen*_scalar_2026*.csv")
fig, axs = plt.subplots(1, 2, figsize=(7.4, 2.9))
for ax, (title, seq, par) in zip(axs, [
        ("Apple M5 (4 P + 6 E jezgri)", m5_seq, m5),
        ("Intel i5-1135G7 (4 jezgre / 8 niti)", i5_seq, i5)]):
    labels = ["sekv."] + [str(t) for t, _ in par]
    vals = [seq] + [v for _, v in par]
    bars = ax.bar(labels, vals, color=[GRAY] + [BLUE] * len(par), width=0.65)
    for rect, v in zip(bars, vals):
        ax.text(rect.get_x() + rect.get_width() / 2, rect.get_height() + max(vals) * 0.02,
                f(v, 1), ha="center", fontsize=8.5, color=TXT)
    ax.set_ylim(0, max(vals) * 1.15)
    ax.set_title(title)
    ax.set_xlabel("broj OpenMP niti")
    ax.grid(axis="x", visible=False)
axs[0].set_ylabel("vrijeme renderovanja (s)")
fig.tight_layout(w_pad=2.5)
save(fig, "sekvencijalno_vs_paralelno.png")

# ---------------------------------------------------------------- 4. ubrzanje i efikasnost
fig, axs = plt.subplots(1, 2, figsize=(7.4, 3.0))
ax = axs[0]
ax.plot([1, 10], [1, 10], ls="--", color=GRAY, lw=1.5)
ax.text(6.6, 7.55, "idealno", color=TXT2, fontsize=9, rotation=33)
for name, seq, par, col in [("Apple M5", m5_seq, m5, BLUE), ("Intel i5-1135G7", i5_seq, i5, ORANGE)]:
    t = [p[0] for p in par]; s = [seq / p[1] for p in par]
    ax.plot(t, s, marker="o", ms=6, lw=2, color=col, mec="white", mew=1.5)
    ax.annotate(f"{name}\n{f(s[-1])}×", (t[-1], s[-1]), xytext=(6, -4 if col == BLUE else -18),
                textcoords="offset points", fontsize=8.5, color=TXT)
ax.set_xlim(0.5, 12.5); ax.set_ylim(0, 10.5)
ax.set_xticks([1, 2, 4, 8, 10])
ax.set_xlabel("broj niti"); ax.set_ylabel("ubrzanje (×)")
ax.set_title("Ubrzanje u odnosu na sekvencijalno")
ax = axs[1]
for name, seq, par, col in [("Apple M5", m5_seq, m5, BLUE), ("Intel i5-1135G7", i5_seq, i5, ORANGE)]:
    t = [p[0] for p in par]; e = [100 * seq / p[1] / p[0] for p in par]
    ax.plot(t, e, marker="o", ms=6, lw=2, color=col, mec="white", mew=1.5, label=name)
    ax.annotate(f"{e[-1]:.0f} %", (t[-1], e[-1]), xytext=(6, -3), textcoords="offset points",
                fontsize=8.5, color=TXT)
ax.set_ylim(0, 110); ax.set_xlim(0.5, 11.8)
ax.set_xticks([1, 2, 4, 8, 10])
ax.set_xlabel("broj niti"); ax.set_ylabel("efikasnost (%)")
ax.set_title("Efikasnost = ubrzanje / broj niti")
ax.legend(loc="lower left", fontsize=8.5)
fig.tight_layout(w_pad=2.5)
save(fig, "ubrzanje_efikasnost.png")

# ---------------------------------------------------------------- 5. rasporedi
def sched(pattern):
    rows = load(pattern)
    return {r["schedule"]: float(r["speedup"]) for r in rows if r["mode"] == "openmp"}
s_i5 = sched("11th-Gen*_scalar_schedules_*.csv")
s_i5i = sched("11th-Gen*_scalar_interactive_schedules_*.csv")
s_m5 = sched("Apple-M5_scalar_schedules_*.csv")
order = ["static", "static,1", "static,4", "static,8", "static,16", "dynamic,1", "dynamic,4",
         "dynamic,8", "dynamic,16", "guided,1", "guided,4", "guided,8", "guided,16"]
import numpy as np
y = np.arange(len(order))[::-1]
h = 0.26
fig, ax = plt.subplots(figsize=(7.0, 5.0))
for k, (name, d, col) in enumerate([("raytracer, Apple M5 (10 niti)", s_m5, BLUE),
                                    ("raytracer, i5-1135G7 (8 niti)", s_i5, ORANGE),
                                    ("interactive, i5-1135G7 (8 niti)", s_i5i, AQUA)]):
    vals = [d[o] for o in order]
    ax.barh(y + (1 - k) * h, vals, height=h - 0.03, color=col, label=name)
    best = max(vals)
    for yy, v, o in zip(y + (1 - k) * h, vals, order):
        if v == best or o == "static":
            ax.text(v + 0.05, yy, f(v) + ("  najbolje" if v == best else ""), va="center",
                    fontsize=7.5, color=TXT, fontweight="bold" if v == best else "normal")
ax.set_yticks(y); ax.set_yticklabels(order, fontsize=9, color=TXT, family="DejaVu Sans Mono")
ax.set_xlabel("ubrzanje u odnosu na sekvencijalno (×)")
ax.set_xlim(0, 6)
ax.grid(axis="y", visible=False)
ax.legend(loc="lower center", bbox_to_anchor=(0.45, 1.0), ncol=3, fontsize=8, handlelength=1.2,
          columnspacing=1.0)
save(fig, "rasporedi.png")

# ---------------------------------------------------------------- 6. SIMD: binary / bvh4 / bvh4-simd (i5)
def times(pattern):
    rows = load(pattern)
    out = {}
    for r in rows:
        key = "sekv." if r["mode"] == "sequential" else r["threads"]
        out[key] = float(r["median_s"])
    return out
tb = times("11th-Gen*_binary_*.csv")
t4 = times("11th-Gen*_bvh4_*.csv")
ts = times("11th-Gen*_bvh4-simd_*.csv")
keys = ["sekv.", "1", "2", "4", "8"]
x = np.arange(len(keys)); w = 0.26
fig, ax = plt.subplots(figsize=(7.0, 3.0))
for k, (name, d, col) in enumerate([("binarni BVH (skalarno)", tb, GRAY),
                                    ("BVH4 (skalarno)", t4, ORANGE),
                                    ("BVH4 + AVX2 SIMD", ts, BLUE)]):
    vals = [d[kk] for kk in keys]
    bars = ax.bar(x + (k - 1) * w, vals, width=w - 0.03, color=col, label=name)
    for rect, v in zip(bars, vals):
        ax.text(rect.get_x() + rect.get_width() / 2, v + 0.5, f(v, 1), ha="center",
                fontsize=6.8, color=TXT)
for i, kk in enumerate(keys):
    ax.text(x[i], max(tb[kk], t4[kk], ts[kk]) + 3.2, f"{f(tb[kk] / ts[kk])}×", ha="center",
            fontsize=8.5, color=TXT, fontweight="bold")
ax.set_xticks(x); ax.set_xticklabels(["sekvencijalno", "1 nit", "2 niti", "4 niti", "8 niti"])
ax.set_ylabel("vrijeme renderovanja (s)")
ax.set_ylim(0, 40)
ax.grid(axis="x", visible=False)
ax.legend(loc="upper right", fontsize=8.5)
save(fig, "simd_bvh4.png")

# ---------------------------------------------------------------- 7. put do ubrzanja (kumulativno)
m5b4_seq, m5b4 = scaling("Apple-M5_bvh4_*.csv")
steps_i5 = [("1. sekvencijalno, binarni BVH", tb["sekv."]),
            ("2. + BVH4 (4 djeteta po čvoru)", t4["sekv."]),
            ("3. + AVX2 SIMD (4 kutije odjednom)", ts["sekv."]),
            ("4. + OpenMP, 8 niti", ts["8"])]
steps_m5 = [("1. sekvencijalno, binarni BVH", m5_seq),
            ("2. + BVH4 (4 djeteta po čvoru)", m5b4_seq),
            ("3. + OpenMP, 10 niti", dict(m5b4)[10])]
fig, axs = plt.subplots(2, 1, figsize=(7.0, 3.9), gridspec_kw={"height_ratios": [4, 3]})
for ax, title, steps in [(axs[0], "Intel i5-1135G7 (AVX2)", steps_i5),
                         (axs[1], "Apple M5 (ARM, bez AVX2)", steps_m5)]:
    names = [s[0] for s in steps][::-1]; vals = [s[1] for s in steps][::-1]
    cols = [BLUE] + [GRAY] * (len(vals) - 2) + [GRAY]
    cols = [BLUE if i == 0 else "#9dc8f7" for i in range(len(vals))]
    cols[-1] = GRAY
    bars = ax.barh(names, vals, color=cols, height=0.62)
    base = steps[0][1]
    for rect, v in zip(bars, vals):
        lab = f"{f(v)} s" if v == base else f"{f(v)} s   ({f(base / v)}× brže)"
        ax.text(v + base * 0.015, rect.get_y() + rect.get_height() / 2, lab, va="center",
                fontsize=8.8, color=TXT)
    ax.set_xlim(0, base * 1.45)
    ax.set_title(title)
    ax.grid(axis="y", visible=False)
    ax.tick_params(axis="y", colors=TXT, labelsize=9)
axs[1].set_xlabel("vrijeme renderovanja finalne scene (s), 400×400, 100 spp, dubina 20")
fig.tight_layout(h_pad=1.2)
save(fig, "put_do_ubrzanja.png")

# ---------------------------------------------------------------- 8. interactive skaliranje
im5_seq, im5 = scaling("Apple-M5_scalar_interactive_*.csv")
ii5_seq, ii5 = scaling("11th-Gen*_scalar_interactive_2026*.csv")
fig, ax = plt.subplots(figsize=(4.6, 2.8))
ax.plot([1, 10], [1, 10], ls="--", color=GRAY, lw=1.5)
for name, seq, par, col, dy in [("Apple M5", im5_seq, im5, BLUE, -4), ("Intel i5-1135G7", ii5_seq, ii5, ORANGE, -14)]:
    t = [p[0] for p in par]; s = [seq / p[1] for p in par]
    ax.plot(t, s, marker="o", ms=6, lw=2, color=col, mec="white", mew=1.5)
    ax.annotate(f"{name}: {f(s[-1])}×", (t[-1], s[-1]), xytext=(6, dy), textcoords="offset points",
                fontsize=8.5, color=TXT)
ax.set_xlim(0.5, 15.5); ax.set_ylim(0, 10.5); ax.set_xticks([1, 2, 4, 8, 10])
ax.set_xlabel("broj niti"); ax.set_ylabel("ubrzanje (×)")
save(fig, "interactive_ubrzanje.png")

# ---------------------------------------------------------------- 9. reprojekcija RMSE (CP4)
xs = [1, 16, 64, 256, 512]
series = [("brisanje bafera", [63.6, 43.7, 23.2, 11.3, 8.3], GRAY),
          ("reprojekcija (težina 32)", [22.4, 20.7, 16.8, 10.9, 8.4], BLUE)]
fig, ax = plt.subplots(figsize=(4.6, 2.7))
for name, v, col in series:
    ax.plot(xs, v, marker="o", ms=6, lw=2, color=col, mec="white", mew=1.5)
    ax.annotate(name, (xs[0], v[0]), xytext=(8, 2), textcoords="offset points", fontsize=8.5, color=TXT)
ax.set_xscale("log", base=2); ax.set_xticks(xs); ax.set_xticklabels([str(v) for v in xs])
ax.set_ylim(0, 70)
ax.set_xlabel("broj novih uzoraka po pikselu nakon okreta")
ax.set_ylabel("greška (RMSE)")
save(fig, "reprojekcija_rmse.png")

print("ok")
