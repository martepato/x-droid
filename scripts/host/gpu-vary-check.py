#!/usr/bin/env python3
"""Check flat and noperspective varyings through x-droid's Mesa gallium
driver on the phone (xd-draw), against references worked out here
(docs/MESA-G10.md, "Flat and noperspective varyings").

    scripts/host/gpu-vary-check.py

Renders, all 64x64 BGRA8 cleared to (0, 0, 0, 1), no culling:

- flat: a quad of two triangles whose corners have different colours, the
  colour flat (vflat + fflat). GL's provoking vertex is the last, so it
  must equal flat-ref: the same quad drawn smooth (vpc + fcol) with every
  corner given its triangle's last colour (interpolating a constant).
- mix: one triangle with w = 1, 4, 2 at its corners (perspective), a value
  a = 0, 1, 0.5 written twice, noperspective (location 0) and perspective
  (location 2), and a flat pair (location 1) (vmix + fmix: red = the
  perspective a, green = the noperspective a, blue/alpha = the pair).
  Every pixel at least 1.5 pixels inside the triangle is compared with
  a interpolated here at the pixel centre, in screen space (green) and
  perspective-correct (red), within 2/255, and the pair with the last
  vertex's within 1/255. The two interpolations must also differ (by up to
  far more than the tolerance) for the check to mean anything.

Needs what gpu-draw-check.py needs (the phone in phase-1 Linux with Apple
render jobs, the console server, the USB network, xd-draw built by
scripts/host/build-mesa-phone.sh) and glslangValidator.
"""
import base64
import http.server
import importlib.util
import os
import struct
import subprocess
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
spec = importlib.util.spec_from_file_location("drawcheck", os.path.join(HERE, "gpu-draw-check.py"))
dc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(dc)

W = H = 64
SPV = os.path.join(REPO, ".cache", "frag", "ours")

# the quad: two triangles, counter-clockwise, w = 1; corner colours (0/1 only)
QUAD = [(-0.8, -0.8), (0.8, -0.8), (0.8, 0.8), (-0.8, -0.8), (0.8, 0.8), (-0.8, 0.8)]
QUAD_COL = [(1, 0, 0, 1), (0, 1, 0, 1), (0, 0, 1, 1), (1, 1, 0, 1), (0, 1, 1, 1), (1, 0, 1, 1)]

# the perspective triangle: clip position = (x, y) * w, w per corner
TRI = [(-0.9, -0.9, 1.0), (0.9, -0.7, 4.0), (0.0, 0.9, 2.0)]
TRI_A = [0.0, 1.0, 0.5]
TRI_F = [(0.1, 0.2), (0.3, 0.4), (1.0, 0.6)]


def spirv(name):
    os.makedirs(SPV, exist_ok=True)
    out = os.path.join(SPV, name + ".spv")
    subprocess.run(["glslangValidator", "-V", "--target-env", "vulkan1.2",
                    os.path.join(HERE, "kernels", name), "-o", out], check=True,
                   capture_output=True)
    return open(out, "rb").read()


def case(name, vs, fs, verts):
    data = struct.pack("<%df" % (8 * len(verts)), *[v for vert in verts for v in vert])
    return b"".join([name.encode().ljust(32, b"\0"),
                     struct.pack("<4I4fI", W, H, 0, 1, 0.0, 0.0, 0.0, 1.0, len(verts)),
                     dc.blob(spirv(vs)), dc.blob(spirv(fs)), dc.blob(data),
                     struct.pack("<II", 0, 0), dc.blob(b"")])


def cases():
    flat = [(x, y, 0.0, 1.0) + QUAD_COL[i] for i, (x, y) in enumerate(QUAD)]
    ref = [(x, y, 0.0, 1.0) + QUAD_COL[3 * (i // 3) + 2] for i, (x, y) in enumerate(QUAD)]
    mix = [(x * w, y * w, 0.0, w, TRI_A[i]) + TRI_F[i] + (0.0,) for i, (x, y, w) in enumerate(TRI)]
    return [("flat", case("flat", "vflat.vert", "fflat.frag", flat)),
            ("flat-ref", case("flat-ref", "vpc.vert", "fcol.frag", ref)),
            ("mix", case("mix", "vmix.vert", "fmix.frag", mix))]


def run(bundle):
    stripped = os.path.join(os.environ.get("TMPDIR", "/tmp"), "xd-draw")
    subprocess.run(["/opt/homebrew/opt/llvm/bin/llvm-strip", "-o", stripped, dc.XD_DRAW], check=True)
    dc.Server.files = {"/cases.bin": bundle, "/xd-draw": open(stripped, "rb").read()}
    srv = http.server.ThreadingHTTPServer((dc.HOST, dc.PORT), dc.Server)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    url = "http://%s:%d" % (dc.HOST, dc.PORT)
    log = dc.console("cd /tmp && rm -f draw.bin draw-results.bin && wget -q -O draw.bin %s/cases.bin && "
                     "wget -q -O xd-draw %s/xd-draw && chmod 755 xd-draw && "
                     "%s./xd-draw draw.bin draw-results.bin" % (url, url, os.environ.get("XD_PHONE_ENV", "")))
    print("\n".join(l for l in log.splitlines() if l.strip() and not l.startswith("[")))
    srv.shutdown()
    b64 = dc.console("base64 /tmp/draw-results.bin")
    return base64.b64decode("".join(l.strip() for l in b64.splitlines()
                                    if l.strip() and not l.startswith(("[", "console"))))


def mix_expect():
    """{(x, y): (perspective a, noperspective a)} for pixels well inside"""
    sx = [(W / 2 + W / 2 * x, H / 2 - H / 2 * y) for x, y, _ in TRI]
    (x0, y0), (x1, y1), (x2, y2) = sx
    area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    out = {}
    for py in range(H):
        for px in range(W):
            cx, cy = px + 0.5, py + 0.5
            b = [((x1 - cx) * (y2 - cy) - (x2 - cx) * (y1 - cy)) / area,
                 ((x2 - cx) * (y0 - cy) - (x0 - cx) * (y2 - cy)) / area,
                 ((x0 - cx) * (y1 - cy) - (x1 - cx) * (y0 - cy)) / area]
            # at least 1.5 pixels from every edge
            edges = [abs(area) / ((sx[(i + 1) % 3][0] - sx[(i + 2) % 3][0]) ** 2 +
                                  (sx[(i + 1) % 3][1] - sx[(i + 2) % 3][1]) ** 2) ** 0.5
                     for i in range(3)]
            if min(b[i] * edges[i] for i in range(3)) < 1.5:
                continue
            npc = sum(b[i] * TRI_A[i] for i in range(3))
            den = sum(b[i] / TRI[i][2] for i in range(3))
            per = sum(b[i] * TRI_A[i] / TRI[i][2] for i in range(3)) / den
            out[(px, py)] = (per, npc)
    return out


def main():
    names, blobs = zip(*cases())
    bundle = b"XDDW" + struct.pack("<II", 2, len(names)) + b"".join(blobs)
    res = run(bundle)
    imgs, p = {}, 0
    for n in names:
        status, w, h = struct.unpack_from("<3I", res, p)
        p += 12
        imgs[n] = (status, res[p:p + 4 * w * h])
        p += 4 * w * h
        open(os.path.join(REPO, "logs", "vary-%s.rt" % n), "wb").write(imgs[n][1])
    bad = 0

    st, a = imgs["flat"]
    st2, b = imgs["flat-ref"]
    drawn = sum(b[i:i + 4] != bytes((0, 0, 0, 255)) for i in range(0, len(b), 4))
    diff = [i // 4 for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]]
    if st or st2 or diff or not drawn:
        bad += 1
        first = ("first at x=%d y=%d: flat %s, reference %s" % (
            diff[0] % W, diff[0] // W, a[4 * diff[0]:4 * diff[0] + 4].hex(),
            b[4 * diff[0]:4 * diff[0] + 4].hex())) if diff else ""
        print("flat       DIFFERS from the reference in %d pixels (status %d/%d) %s" % (
            len(diff), st, st2, first))
    else:
        print("flat       IDENTICAL to the smooth reference with the last vertex's colours "
              "(%d pixels drawn)" % drawn)

    st, m = imgs["mix"]
    exp = mix_expect()
    fl = [round(v * 255) for v in TRI_F[2]]
    worst = [0, 0, 0]
    errs = 0
    for (x, y), (per, npc) in exp.items():
        bb, gg, rr, aa = m[4 * (y * W + x):4 * (y * W + x) + 4]
        d = (abs(rr - round(per * 255)), abs(gg - round(npc * 255)),
             max(abs(bb - fl[0]), abs(aa - fl[1])))
        worst = [max(u, v) for u, v in zip(worst, d)]
        errs += d[0] > 2 or d[1] > 2 or d[2] > 1
    spread = max(abs(p - n) for p, n in exp.values()) * 255
    if st or errs or spread < 20:
        bad += 1
        print("mix        %d of %d pixels off (status %d; worst: perspective %d, noperspective "
              "%d, flat %d /255; the two interpolations differ by up to %.0f)" % (
                  errs, len(exp), st, worst[0], worst[1], worst[2], spread))
    else:
        print("mix        all %d inner pixels match: perspective within %d/255, noperspective "
              "within %d, flat within %d (the two interpolations differ by up to %.0f/255)" % (
                  len(exp), worst[0], worst[1], worst[2], spread))
    print("== %s" % ("flat and noperspective varyings right" if not bad else "FAILED"))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
