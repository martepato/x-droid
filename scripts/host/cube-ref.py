#!/usr/bin/env python3
"""Expected colours of the lab's cube (gpu-lab.py XD_DRAW_CUBE=1) at sample
pixels: the nearest triangle under each pixel (true depth, no culling).

    scripts/host/cube-ref.py T X,Y [X,Y ...]     (XD_SIZE as for the lab)
"""
import importlib.util
import os
import sys

spec = importlib.util.spec_from_file_location("lab", os.path.join(os.path.dirname(__file__), "gpu-lab.py"))
lab = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lab)


def project(m, p):
    v = [sum(m[r][c] * x for c, x in enumerate(list(p) + [1.0])) for r in range(4)]
    return v[0] / v[3], v[1] / v[3], v[2] / v[3]


def expected(t, px, py):
    W, H = lab.render_size()
    nx, ny = (px + 0.5) / W * 2 - 1, 1 - (py + 0.5) / H * 2
    m = lab.cube_mvp(t)
    tris = lab.cube_tris()
    best = None
    for i in range(0, 36, 3):
        (a, ca), (b, _), (c, _) = tris[i:i + 3]
        A, B, C = project(m, a), project(m, b), project(m, c)
        d = (B[0] - A[0]) * (C[1] - A[1]) - (B[1] - A[1]) * (C[0] - A[0])
        if abs(d) < 1e-12:
            continue
        w1 = ((B[0] - nx) * (C[1] - ny) - (B[1] - ny) * (C[0] - nx)) / d
        w2 = ((C[0] - nx) * (A[1] - ny) - (C[1] - ny) * (A[0] - nx)) / d
        w3 = 1 - w1 - w2
        if min(w1, w2, w3) < 0:
            continue
        z = w1 * A[2] + w2 * B[2] + w3 * C[2]
        if best is None or z < best[0]:
            best = (z, ca, "front" if d > 0 else "back")
    return best


def main():
    t = float(sys.argv[1])
    for a in sys.argv[2:]:
        x, y = (int(v) for v in a.split(","))
        e = expected(t, x, y)
        print("(%4d,%4d) %s" % (x, y, "background" if e is None else
                                "R %.2f G %.2f B %.2f (%s-facing in NDC)" % (e[1] + (e[2],))))


if __name__ == "__main__":
    main()
