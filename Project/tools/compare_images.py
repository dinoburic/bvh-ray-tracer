#!/usr/bin/env python3
"""
Compares rendered images with a reference image (Checkpoint 6: is the GPU image correct?).

The images are the linear images BEFORE post-processing that raytracer writes with
--save-linear FILE.pfm (PFM = "portable float map": 3 floats per pixel). Every pixel is
reduced to its luminance L = 0.2126 R + 0.7152 G + 0.0722 B. For every image it prints:
  mean   the mean luminance of the image
  diff   how much that mean differs from the mean of the reference (%)
  se     the standard error of that difference (%): how big a difference the noise alone makes
  z      diff / se; for an image without a systematic error |z| is almost always below 3
  error  the error against the reference: RMSE of the tone mapped luminance L / (1 + L),
         without the 1 % of the pixels with the largest error (--trim)

Why not compare the CPU and the GPU image pixel by pixel? Every pixel is an average of random
paths, and the GPU uses other random numbers than the CPU (and float instead of double), so the
noise is different in every pixel. Both are still estimates of the same exact image. So:
  - the mean of the whole image must be the same, up to the noise (small |z|), and
  - the error against a reference rendered with many samples must fall like 1/sqrt(N) with the
    number of samples N (4 times more samples = half the error), for the GPU as for the CPU.
A wrong formula on the GPU would make its image converge to a different image: its error would
stop falling at some level instead of going on towards zero, and |z| would grow with N.

The standard error: the pixels are independent (every pixel has its own random numbers), so the
variance of the sum of the differences d = L - L_ref is the sum of their variances, and d*d is an
estimate of the variance of d. So se = sqrt(sum d*d) / sum L_ref and z = sum d / sqrt(sum d*d).

Why the tone mapping and the 1 %? A few pixels of the sun disk are thousands of times brighter
than the rest of the image, and rare, very bright paths (fireflies) put most of the variance into a
few hundred pixels. In a plain RMSE these few pixels decide everything, and one image is not enough
to measure it reliably. L / (1 + L) compresses the bright values (as the eye and the tone mapping of
the final image do), and leaving out the worst 1 % of the pixels (576 of 57,600 at 320x180) removes
the fireflies. The mean and z are computed from all pixels, without tone mapping.

With --exact the images are instead compared bit by bit with the first one: is the same image,
rendered twice with the same settings, really the same? It prints how many pixels differ and by
how much (used to measure how reproducible the GPU image is, see the report).

Only the Python standard library is used.

Examples (from the Project folder):
  python3 tools/compare_images.py ref.pfm cpu_64.pfm gpu_64.pfm
  python3 tools/compare_images.py --exact run1.pfm run2.pfm run3.pfm
"""

import argparse
import math
import struct
import sys


def read_pfm(path):
    """Returns (width, height, list of floats r, g, b, r, g, b, ...), top row first."""
    with open(path, "rb") as f:
        if f.readline().strip() != b"PF":
            raise ValueError(path + " is not a color PFM file")
        width, height = map(int, f.readline().split())
        scale = float(f.readline())
        data = f.read(width * height * 12)
    endian = "<" if scale < 0 else ">"
    values = struct.unpack(endian + "f" * (width * height * 3), data)
    # PFM stores the bottom row first; turn it around so that row 0 is the top row.
    rows = [values[(height - 1 - j) * width * 3:(height - j) * width * 3] for j in range(height)]
    return width, height, [v for row in rows for v in row]


def luminance(values):
    """The luminance of every pixel (one number per pixel)."""
    return [0.2126 * values[i] + 0.7152 * values[i + 1] + 0.0722 * values[i + 2]
            for i in range(0, len(values), 3)]


def mean_test(lum, ref_lum):
    """Returns (diff %, standard error %, z) of the mean luminance against the reference."""
    d = [a - b for a, b in zip(lum, ref_lum)]
    total_d = sum(d)
    noise = math.sqrt(sum(x * x for x in d))       # the standard error of total_d
    ref_total = sum(ref_lum)
    z = total_d / noise if noise > 0 else 0.0
    return 100.0 * total_d / ref_total, 100.0 * noise / ref_total, z


def tone_mapped_error(lum, ref_lum, trim=0.01):
    """RMSE of L / (1 + L) against the reference, without the fraction `trim` of the pixels with
    the largest error."""
    squares = sorted((a / (1.0 + a) - b / (1.0 + b)) ** 2 for a, b in zip(lum, ref_lum))
    keep = len(squares) - int(len(squares) * trim)
    return math.sqrt(sum(squares[:keep]) / keep)


def expected_ratio(n_prev, n, ref_spp):
    """How many times the error should fall from n_prev to n samples. The reference has its own
    noise (ref_spp samples) and the two noises add up: error^2 ~ 1/n + 1/ref_spp. Without that
    noise (ref_spp = infinity) the ratio is sqrt(n / n_prev), 2.0 for 4 times more samples."""
    return math.sqrt((1.0 / n_prev + 1.0 / ref_spp) / (1.0 / n + 1.0 / ref_spp))


def compare(reference_path, image_paths, trim=0.01):
    """Returns the mean luminance of the reference and a list of dicts (one per image)."""
    w, h, ref = read_pfm(reference_path)
    ref_lum = luminance(ref)
    results = []
    for path in image_paths:
        wi, hi, img = read_pfm(path)
        if (wi, hi) != (w, h):
            raise ValueError("%s is %dx%d, the reference %dx%d" % (path, wi, hi, w, h))
        if any(not math.isfinite(v) for v in img):
            raise ValueError(path + " contains NaN or infinite values")
        lum = luminance(img)
        diff, se, z = mean_test(lum, ref_lum)
        results.append({
            "image": path,
            "mean": sum(lum) / len(lum),
            "diff_pct": diff,
            "se_pct": se,
            "z": z,
            "error": tone_mapped_error(lum, ref_lum, trim),
        })
    return sum(ref_lum) / len(ref_lum), results


def exact_differences(first_path, path):
    """Pixels of image `path` that are not bit for bit the same as in `first_path`: their number
    and the largest difference of one color channel."""
    w, h, a = read_pfm(first_path)
    wi, hi, b = read_pfm(path)
    if (wi, hi) != (w, h):
        raise ValueError("%s is %dx%d, %s %dx%d" % (path, wi, hi, first_path, w, h))
    differ, largest = 0, 0.0
    for i in range(0, len(a), 3):
        if a[i] != b[i] or a[i + 1] != b[i + 1] or a[i + 2] != b[i + 2]:
            differ += 1
            largest = max(largest, abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2]))
    return differ, w * h, largest


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("reference", help="reference image (PFM), rendered with many samples")
    ap.add_argument("images", nargs="+", help="images to compare (PFM)")
    ap.add_argument("--trim", type=float, default=0.01,
                    help="fraction of the pixels with the largest error left out of the error (default 0.01)")
    ap.add_argument("--exact", action="store_true",
                    help="compare the images bit by bit with the first one instead")
    args = ap.parse_args()

    if args.exact:
        for path in args.images:
            differ, total, largest = exact_differences(args.reference, path)
            print("%s: %d of %d pixels differ from %s (%.4f %%), largest difference %.4g" % (
                path, differ, total, args.reference, 100.0 * differ / total, largest))
        return 0

    ref_mean, results = compare(args.reference, args.images, args.trim)
    print("reference %s: mean %.4f" % (args.reference, ref_mean))
    print("%-40s %10s %8s %7s %6s %9s" % ("image", "mean", "diff", "se", "z", "error"))
    for r in results:
        print("%-40s %10.4f %7.2f%% %6.2f%% %6.2f %9.5f" % (
            r["image"][-40:], r["mean"], r["diff_pct"], r["se_pct"], r["z"], r["error"]))


if __name__ == "__main__":
    sys.exit(main())
