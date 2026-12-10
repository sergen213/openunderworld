#!/usr/bin/env python3
"""cine-compare: judge two cutscene frames (or two moments of one) by numbers, not by eye.

  cine-compare.py pair A B [--out PREFIX] [--grid COLSxROWS] [--region X,Y,W,H]
      A and B: images of the same moment (the original under Wine vs ou-game, or a build before vs after a change),
      aligned on a cinematic event, not a raw timestamp. Prints SSIM and mean absolute difference for the whole frame,
      the region and every grid cell (worst cells first), and with --out writes PREFIX-side.png (A | B),
      PREFIX-overlay.png (50 % blend), PREFIX-diff.png (|A - B| x 4, grey) and PREFIX-ssim.png (local SSIM map, dark = differs).
  cine-compare.py motion A B [--region X,Y,W,H] [--min MEAN]
      A and B: two frames of one run under a still camera (e.g. ou-game --cine-frames 220,250). Prints the mean absolute
      difference inside the region; exit 1 when it is below --min (the region did not move: static water).

Images: anything Pillow reads (PPM from ou-game --screenshot / --cine-frames, PNG from the Wine harness). Sizes must match
(scale the reference first: `magick ref.png -resize 1920x1080! ref1080.png`). Regions are in pixels of the image.
SSIM: Wang et al. 2004 on luma (Rec. 601), Gaussian window sigma 1.5, K1 0.01, K2 0.03, L 255.
"""
import argparse
import sys

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter


def load(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float64)


def luma(rgb):
    return rgb[..., 0] * 0.299 + rgb[..., 1] * 0.587 + rgb[..., 2] * 0.114


def ssim_map(a, b):
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    mean_a, mean_b = gaussian_filter(a, 1.5), gaussian_filter(b, 1.5)
    var_a = gaussian_filter(a * a, 1.5) - mean_a ** 2
    var_b = gaussian_filter(b * b, 1.5) - mean_b ** 2
    cov = gaussian_filter(a * b, 1.5) - mean_a * mean_b
    return ((2 * mean_a * mean_b + c1) * (2 * cov + c2)) / ((mean_a ** 2 + mean_b ** 2 + c1) * (var_a + var_b + c2))


def parse_region(text, shape):
    if not text:
        return 0, 0, shape[1], shape[0]
    x, y, w, h = (int(v) for v in text.split(","))
    if w <= 0 or h <= 0 or x < 0 or y < 0 or x + w > shape[1] or y + h > shape[0]:
        sys.exit(f"cine-compare: region {text} is outside the {shape[1]}x{shape[0]} image")
    return x, y, w, h


def same_size(a, b, pa, pb):
    if a.shape != b.shape:
        sys.exit(f"cine-compare: {pa} is {a.shape[1]}x{a.shape[0]}, {pb} is {b.shape[1]}x{b.shape[0]}")


def pair(args):
    a, b = load(args.a), load(args.b)
    same_size(a, b, args.a, args.b)
    smap = ssim_map(luma(a), luma(b))
    absdiff = np.abs(a - b).mean(axis=2)
    x, y, w, h = parse_region(args.region, a.shape)
    print(f"frame  ssim {smap.mean():.4f}  mean_abs_diff {absdiff.mean():.2f}")
    if args.region:
        print(f"region {x},{y},{w},{h}  ssim {smap[y:y + h, x:x + w].mean():.4f}  mean_abs_diff {absdiff[y:y + h, x:x + w].mean():.2f}")
    cols, rows = (int(v) for v in args.grid.lower().split("x"))
    cells = []
    for r in range(rows):
        for c in range(cols):
            y0, y1 = a.shape[0] * r // rows, a.shape[0] * (r + 1) // rows
            x0, x1 = a.shape[1] * c // cols, a.shape[1] * (c + 1) // cols
            cells.append((smap[y0:y1, x0:x1].mean(), absdiff[y0:y1, x0:x1].mean(), c, r, x0, y0, x1 - x0, y1 - y0))
    for s, d, c, r, x0, y0, cw, ch in sorted(cells)[: min(len(cells), 8)]:
        print(f"cell {c},{r} ({x0},{y0},{cw},{ch})  ssim {s:.4f}  mean_abs_diff {d:.2f}")
    if args.out:
        Image.fromarray(np.concatenate([a, b], axis=1).astype(np.uint8)).save(args.out + "-side.png")
        Image.fromarray(((a + b) * 0.5).astype(np.uint8)).save(args.out + "-overlay.png")
        Image.fromarray(np.clip(absdiff * 4, 0, 255).astype(np.uint8)).save(args.out + "-diff.png")
        Image.fromarray(np.clip(smap * 255, 0, 255).astype(np.uint8)).save(args.out + "-ssim.png")


def motion(args):
    a, b = load(args.a), load(args.b)
    same_size(a, b, args.a, args.b)
    x, y, w, h = parse_region(args.region, a.shape)
    d = np.abs(a - b)[y:y + h, x:x + w].mean()
    print(f"region {x},{y},{w},{h}  mean_abs_diff {d:.3f}  (min {args.min})")
    return 0 if d >= args.min else 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    q = sub.add_parser("pair")
    q.add_argument("a"), q.add_argument("b")
    q.add_argument("--out"), q.add_argument("--grid", default="4x4"), q.add_argument("--region")
    m = sub.add_parser("motion")
    m.add_argument("a"), m.add_argument("b"), m.add_argument("--region")
    m.add_argument("--min", type=float, default=0.5)
    args = p.parse_args()
    return pair(args) or 0 if args.cmd == "pair" else motion(args)


if __name__ == "__main__":
    sys.exit(main())
