#!/bin/sh
# Compares row-based OpenMP (static / dynamic) with tile-based OpenMP (8/16/32 px)
# at 400 px and 1200 px width, all hardware threads, median of 3 runs.
# Usage: sh tools/compare_openmp.sh [build-dir]   (run from the Project folder)
B=${1:-build-omp}/raytracer
OUT=benchmarks/compare/openmp_rows_vs_tiles_$(date +%Y%m%d-%H%M%S).csv
echo "width,spp,variant,run1_s,run2_s,run3_s,median_s" > "$OUT"
run() {  # width spp label env... -- args...
    w=$1; spp=$2; label=$3; shift 3
    t=""
    for r in 1 2 3; do
        s=$(env "$@" --width "$w" --spp "$spp" --seed 1 --out none 2>&1 | sed -n 's/.*render_s=\([0-9.]*\).*/\1/p')
        t="$t $s"
    done
    med=$(echo $t | tr ' ' '\n' | sort -n | sed -n 2p)
    echo "$w,$spp,$label,$(echo $t | tr ' ' ','),$med" | tee -a "$OUT"
}
for cfg in "400 100" "1200 20"; do
    set -- $cfg; w=$1; spp=$2
    run $w $spp sequential           X=1 $B --mode sequential
    run $w $spp rows-static          OMP_SCHEDULE=static    $B --mode openmp --threads 0
    run $w $spp rows-dynamic1        OMP_SCHEDULE=dynamic,1 $B --mode openmp --threads 0
    run $w $spp tiles-8              X=1 $B --mode openmp-tiles --threads 0 --tile 8
    run $w $spp tiles-16             X=1 $B --mode openmp-tiles --threads 0 --tile 16
    run $w $spp tiles-32             X=1 $B --mode openmp-tiles --threads 0 --tile 32
done
echo "Written: $OUT"
