#!/usr/bin/env python3
"""Compare Skia DM's GPU images with its CPU raster images, GM by GM.

    dm-compare.py DMDIR [--gpu gles] [--cpu 8888] [--top 40] [--list OUT]

DMDIR is DM's --writePath (DMDIR/<config>/gm/<name>.png). The GPU and CPU
backends of Skia legitimately differ in antialiasing and rounding, so the
measure is coarse: the share of pixels whose largest channel difference is
over 32 ("bad"), and the largest difference. A GM is "same" with no bad
pixel, "close" under 1% bad, "differs" above; GMs the GPU config did not
draw are listed as missing (DM failed or skipped them), PNGs that do not
decode as unreadable. Needs Pillow and
NumPy (.cache/deqp/venv has them).
"""

import argparse
import os
import sys

import numpy as np
from PIL import Image


def load(path):
    img = Image.open(path).convert("RGBA")
    return np.asarray(img, dtype=np.int16)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dmdir")
    ap.add_argument("--gpu", default="gles")
    ap.add_argument("--cpu", default="8888")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--list", help="write every GM's result here")
    a = ap.parse_args()

    gdir = os.path.join(a.dmdir, a.gpu, "gm")
    cdir = os.path.join(a.dmdir, a.cpu, "gm")
    cpu = {f[:-4] for f in os.listdir(cdir) if f.endswith(".png")}
    gpu = {f[:-4] for f in os.listdir(gdir) if f.endswith(".png")} if os.path.isdir(gdir) else set()

    rows = []
    for name in sorted(cpu & gpu):
        try:
            g, c = load(os.path.join(gdir, name + ".png")), load(os.path.join(cdir, name + ".png"))
        except (OSError, ValueError) as e:     # a truncated PNG (a full disk)
            rows.append((name, "unreadable", 100.0, 255, type(e).__name__))
            continue
        if g.shape != c.shape:
            rows.append((name, "size", 100.0, 255, f"{g.shape[1]}x{g.shape[0]} vs {c.shape[1]}x{c.shape[0]}"))
            continue
        d = np.abs(g - c).max(axis=2)
        bad = float((d > 32).mean() * 100) if d.size else 0.0
        mx = int(d.max()) if d.size else 0
        kind = "same" if bad == 0 else "close" if bad < 1 else "differs"
        rows.append((name, kind, bad, mx, f"{g.shape[1]}x{g.shape[0]}"))
    missing = sorted(cpu - gpu)

    counts = {}
    for r in rows:
        counts[r[1]] = counts.get(r[1], 0) + 1
    print(f"{len(rows)} GMs compared, {len(missing)} missing on {a.gpu}: " +
          ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    worst = sorted((r for r in rows if r[1] in ("differs", "size", "unreadable")), key=lambda r: -r[2])
    for name, kind, bad, mx, size in worst[:a.top]:
        print(f"  {kind:8} {bad:6.2f}% bad, max {mx:3d}  {size:>10}  {name}")
    if missing:
        print("missing: " + " ".join(missing[:a.top]) + (" ..." if len(missing) > a.top else ""))
    if a.list:
        with open(a.list, "w") as f:
            for name, kind, bad, mx, size in rows:
                f.write(f"{name} {kind} {bad:.2f} {mx} {size}\n")
            for name in missing:
                f.write(f"{name} missing\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
