#!/usr/bin/env python3
"""Render the GPU lab's draw modes through x-droid's Mesa gallium driver on
the phone (xd-draw) and compare every pixel with Apple's shaders' render of
the same mode (docs/MESA-G10.md, stage 3).

    scripts/host/gpu-draw-check.py [--expect DIR] [--serial PHONEDIR] [MODE...]

Modes: plain (vbuf + fconst), colour (vcol + fcol), cube (vcube + fcol,
back faces culled), texture (vtex + ftex: the lab's 4x4 RGBA8 texture,
uploaded linearly, twiddled by the driver, sampled nearest), colour-x2
(the colour mode drawn twice in one pass),
all 64x64 BGRA8, cleared to (0, 0, 0, 1), with the lab's own vertex data
(gpu-lab.py draw_verts) and the lab shaders' SPIR-V
(scripts/host/build-lab-shaders.sh). The expected images are the render
targets gpu-graphics-check.sh fetched from the lab with Apple's compiled
shaders (logs/gfx-check-*/MODE-apple.rt; default: the newest directory
with all of them). The lab's target is twiddled (its PBE descriptor's
layout 0x0a: Morton order, y bit first, as iOS uploads textures); the
kernel's render job stores linearly, so the expected images are untwiddled
first.

Needs: the phone in phase-1 Linux on the x-droid kernel (Apple render jobs,
booted with powervr.apple_selftest=1), the console server, the USB network
(the Mac is 172.16.42.2), and xd-draw built by scripts/host/build-mesa-phone.sh.
"""
import base64
import glob
import gzip
import http.server
import importlib.util
import os
import struct
import subprocess
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
HOST, PORT = "172.16.42.2", 8644
SPV = os.path.join(REPO, ".cache", "frag", "ours")
XD_DRAW = os.path.join(REPO, ".cache", "mesa-lineage", "build-phone", "src", "gallium",
                       "drivers", "xdroid", "xd-draw")
W = H = 64
PIPE_FACE_BACK = 2

# mode: (lab environment, vertex shader, fragment shader, cull, floats per vertex, draws, expect)
MODES = {
    "plain": ({}, "vbuf", "fconst", 0, 2, 1, "plain"),
    "colour": ({"XD_DRAW_VARY": "1"}, "vcol", "fcol", 0, 6, 1, "colour"),
    "cube": ({"XD_DRAW_CUBE": "1"}, "vcube", "fcol", PIPE_FACE_BACK, None, 1, "cube"),
    "texture": ({"XD_DRAW_TEX": "1"}, "vtex", "ftex", 0, 4, 1, "texture"),
    "colour-x2": ({"XD_DRAW_VARY": "1"}, "vcol", "fcol", 0, 6, 2, "colour"),
}


def lab_texture():
    """the lab's 4x4 texture (gpu-lab.py texel(), alpha 0xff) as linear RGBA8 rows"""
    spec = importlib.util.spec_from_file_location("gpulab", os.path.join(HERE, "gpu-lab.py"))
    lab = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lab)
    return b"".join(bytes(lab.texel(x, y)) + b"\xff" for y in range(4) for x in range(4))


def lab_verts(env):
    for k in list(os.environ):
        if k.startswith("XD_"):
            del os.environ[k]
    os.environ.update({"XD_DRAW_VERTS": "1", "XD_SIZE": "%dx%d" % (W, H)})
    os.environ.update(env)
    spec = importlib.util.spec_from_file_location("gpulab", os.path.join(HERE, "gpu-lab.py"))
    lab = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lab)
    return lab.draw_verts()


def pad4(b):
    return bytes(b) + b"\0" * (-len(b) % 4)


def blob(b):
    return struct.pack("<I", len(b)) + pad4(b)


def bundle(modes):
    out = [b"XDDW", struct.pack("<II", 2, len(modes))]
    for m in modes:
        env, vs, fs, cull, per, draws, _ = MODES[m]
        verts = lab_verts(env)
        data = struct.pack("<%df" % len(verts), *verts)
        n = 36 if per is None else len(verts) // per
        out.append(m.encode().ljust(32, b"\0"))
        out.append(struct.pack("<4I4fI", W, H, cull, draws, 0.0, 0.0, 0.0, 1.0, n))
        out.append(blob(open(os.path.join(SPV, vs + ".vert.spv"), "rb").read()))
        out.append(blob(open(os.path.join(SPV, fs + ".frag.spv"), "rb").read()))
        out.append(blob(data))
        if "XD_DRAW_TEX" in env:
            out.append(struct.pack("<II", 4, 4) + blob(lab_texture()))
        else:
            out.append(struct.pack("<II", 0, 0) + blob(b""))
    return b"".join(out)


class Server(http.server.BaseHTTPRequestHandler):
    files = {}

    def do_GET(self):
        body = self.files.get(self.path)
        self.send_response(200 if body is not None else 404)
        self.send_header("Content-Length", str(len(body or b"")))
        self.end_headers()
        self.wfile.write(body or b"")

    def log_message(self, *a):
        pass


def console(cmd, timeout=600):
    r = subprocess.run([sys.executable, os.path.join(HERE, "console.py"), "run", "--timeout",
                        str(timeout), cmd], capture_output=True, text=True)
    return r.stdout


def expect_dir(modes):
    need = {MODES[m][6] for m in modes}
    for d in sorted(glob.glob(os.path.join(REPO, "logs", "gfx-check-*")), reverse=True):
        if all(os.path.exists(os.path.join(d, n + "-apple.rt")) for n in need):
            return d
    sys.exit("no logs/gfx-check-* directory with Apple's renders (scripts/host/gpu-graphics-check.sh)")


def untwiddle(d, w, h):
    """a twiddled w x h BGRA8 image (Morton order, y bit first) as linear rows"""
    out = bytearray(len(d))
    for y in range(h):
        for x in range(w):
            i = 0
            for b in range(max(w, h).bit_length()):
                i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1)
            out[4 * (y * w + x):4 * (y * w + x) + 4] = d[4 * i:4 * i + 4]
    return bytes(out)


def main():
    args = sys.argv[1:]
    edir = None
    # --serial DIR: no USB network (Android): the files go over the serial
    # console, gzipped (push-file.py), into DIR on the phone
    serial = None
    if "--serial" in args:
        serial = args[args.index("--serial") + 1]
        del args[args.index("--serial"):args.index("--serial") + 2]
    if "--expect" in args:
        edir = args[args.index("--expect") + 1]
        del args[args.index("--expect"):args.index("--expect") + 2]
    modes = args or list(MODES)
    edir = edir or expect_dir(modes)
    data = bundle(modes)
    stripped = os.path.join(os.environ.get("TMPDIR", "/tmp"), "xd-draw")
    subprocess.run(["/opt/homebrew/opt/llvm/bin/llvm-strip", "-o", stripped, XD_DRAW], check=True)
    env = os.environ.get("XD_PHONE_ENV", "")
    if serial:
        tmp = os.environ.get("TMPDIR", "/tmp")
        for name, body in (("draw.bin", data), ("xd-draw", open(stripped, "rb").read())):
            gz = os.path.join(tmp, name + ".gz")
            with gzip.open(gz, "wb", 9) as f:
                f.write(body)
            subprocess.run([sys.executable, os.path.join(HERE, "push-file.py"), gz,
                            "%s/%s.gz" % (serial, name)], check=True)
        log = console("cd %s && rm -f draw-results.bin && gunzip -f draw.bin.gz xd-draw.gz && "
                      "chmod 755 xd-draw && %s./xd-draw draw.bin draw-results.bin" % (serial, env),
                      timeout=600)
        where = serial
    else:
        Server.files = {"/cases.bin": data, "/xd-draw": open(stripped, "rb").read()}
        srv = http.server.ThreadingHTTPServer((HOST, PORT), Server)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        url = "http://%s:%d" % (HOST, PORT)
        log = console("cd /tmp && rm -f draw.bin draw-results.bin && wget -q -O draw.bin %s/cases.bin && "
                      "wget -q -O xd-draw %s/xd-draw && chmod 755 xd-draw && "
                      "%s./xd-draw draw.bin draw-results.bin" % (url, url, env), timeout=600)
        srv.shutdown()
        where = "/tmp"
    print("\n".join(l for l in log.splitlines() if l.strip() and not l.startswith("[")))
    b64 = console("base64 %s/draw-results.bin" % where, timeout=600)
    res = base64.b64decode("".join(l.strip() for l in b64.splitlines()
                                   if l.strip() and not l.startswith(("[", "console"))))
    os.makedirs(os.path.join(REPO, "logs"), exist_ok=True)
    p, good = 0, 0
    print("expected: Apple's renders in %s" % os.path.relpath(edir, REPO))
    for m in modes:
        status, w, h = struct.unpack_from("<3I", res, p)
        p += 12
        px = res[p:p + 4 * w * h]
        p += 4 * w * h
        open(os.path.join(REPO, "logs", "draw-%s.rt" % m), "wb").write(px)
        want = untwiddle(open(os.path.join(edir, MODES[m][6] + "-apple.rt"), "rb").read(), w, h)
        if status:
            verdict = "FAILED (status %d)" % status
        elif px == want:
            clear = max(set(px[i:i + 4] for i in range(0, len(px), 4)),
                        key=lambda c: px.count(c))
            drawn = sum(px[i:i + 4] != clear for i in range(0, len(px), 4))
            verdict = "IDENTICAL to Apple's (%d of %d pixels drawn)" % (drawn, w * h)
            good += 1
        else:
            diff = [i // 4 for i in range(0, len(px), 4) if px[i:i + 4] != want[i:i + 4]]
            i = diff[0]
            verdict = "DIFFERS in %d pixels (first at x=%d y=%d: ours %s, Apple's %s)" % (
                len(diff), i % w, i // w, px[4 * i:4 * i + 4].hex(), want[4 * i:4 * i + 4].hex())
        print("%-10s %s" % (m, verdict))
    print("== %d of %d renders identical to Apple's (through Mesa's gallium driver)" % (good, len(modes)))
    sys.exit(0 if good == len(modes) else 1)


if __name__ == "__main__":
    main()
