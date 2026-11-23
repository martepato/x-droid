#!/usr/bin/env python3
"""Vertex and fragment programs from x-droid's A11 compiler against Apple's.

Each test is one render pipeline written twice: Metal (Apple's compiler,
scripts/host/g10-compile.py) and Vulkan-style GLSL (glslang -> SPIR-V ->
xd_compile --stage vert|frag). tools/re/g10emu.py runs both:

  vertex    64 vertices from the same buffer (vertex_id in r5); every
            output slot must match (position in 0-3, then the varyings
            packed in declaration order, docs/G10-ISA.md "Graphics I/O");
  fragment  64 fragments with the same random varyings (slot 1 + packed
            offset, the same layout on both sides); the colour each stores
            to the tile must match.

Buffers: buffer(i) in Metal is push-constant address i (byte offset 8i) in
GLSL; both arrive in uniforms 4i..4i+3. Floats must match bit for bit
unless a test allows ulps (fma fusion differs).

    tools/re/g10gfx.py [NAME...] [-v]
"""
import os
import random
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import g10emu  # noqa: E402
import g10test  # noqa: E402
from g10isa import g10_len  # noqa: E402

CACHE = os.path.join(g10test.CACHE, "gfx")
N = 64

METAL_HEAD = """#include <metal_stdlib>
using namespace metal;
struct V { float4 pos [[position]]; float2 uv; float4 col; };
struct P { float4 pos [[position]]; float4 col; };
struct Q { float4 pos [[position]]; };
"""
GLSL_VERT_HEAD = """#version 450
#extension GL_EXT_buffer_reference : require
layout(buffer_reference, std430) readonly buffer Vec4s { vec4 v[]; };
layout(buffer_reference, std430) readonly buffer Mat4s { mat4 m; };
"""
GLSL_FRAG_HEAD = "#version 450\n"

UV_COL_OUT = "layout(location = 0) out vec2 uv;\nlayout(location = 1) out vec4 col;\n"
UV_COL_IN = "layout(location = 0) in vec2 uv;\nlayout(location = 1) in vec4 col;\n"
COL_OUT = "layout(location = 0) out vec4 col;\n"
COL_IN = "layout(location = 0) in vec4 col;\n"
FRAG_OUT = "layout(location = 0) out vec4 o;\n"
PUSH1 = "layout(push_constant) uniform PC { Vec4s p; } pc;\n"
# a small constant buffer: its contents in uniforms (Apple preloads Metal's
# `constant T &x [[buffer(1)]]` there, from half 8; std430 puts the mat4 at
# byte 16 = half 8 too)
PUSH_MAT = "layout(push_constant) uniform PC { Vec4s p; mat4 m; } pc;\n"

VS_UVCOL = (
    "vertex V vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
    "   V v; v.pos = p[vid]; v.uv = p[vid].xy; v.col = p[vid + 3]; return v; }\n",
    PUSH1 + UV_COL_OUT +
    "void main() { vec4 q = pc.p.v[gl_VertexIndex]; gl_Position = q; uv = q.xy;\n"
    "   col = pc.p.v[gl_VertexIndex + 3]; }\n")

# (name, varying components, Metal vertex, Metal fragment, GLSL vertex,
#  GLSL fragment, buffers [floats per buffer], options)
TESTS = [
    ("col", 4,
     "vertex P vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   P v; v.pos = p[vid]; v.col = p[vid + 1]; return v; }\n",
     "fragment float4 fs_t(P in [[stage_in]]) { return in.col; }\n",
     PUSH1 + COL_OUT +
     "void main() { gl_Position = pc.p.v[gl_VertexIndex]; col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + FRAG_OUT + "void main() { o = col; }\n",
     [4 * (N + 1)], {}),
    ("const", 0,
     "vertex Q vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   Q v; v.pos = p[vid] * 0.5; return v; }\n",
     "fragment float4 fs_t() { return float4(0.25, 0.5, 0.75, 1.0); }\n",
     PUSH1 + "void main() { gl_Position = pc.p.v[gl_VertexIndex] * 0.5; }\n",
     FRAG_OUT + "void main() { o = vec4(0.25, 0.5, 0.75, 1.0); }\n",
     [4 * N], {}),
    ("mul", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) { return in.col * float4(in.uv, 1, 1); }\n",
     VS_UVCOL[1],
     UV_COL_IN + FRAG_OUT + "void main() { o = col * vec4(uv, 1.0, 1.0); }\n",
     [4 * (N + 3)], {}),
    ("uv", 2, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) { return float4(in.uv, 0, 1); }\n",
     PUSH1 + "layout(location = 0) out vec2 uv;\n"
     "void main() { vec4 q = pc.p.v[gl_VertexIndex]; gl_Position = q; uv = q.xy; }\n",
     # col unused by the fragment program: linked away (Mesa's GLSL linker)
     UV_COL_IN.replace("layout(location = 1) in vec4 col;\n", "") + FRAG_OUT +
     "void main() { o = vec4(uv, 0.0, 1.0); }\n",
     [4 * (N + 3)], {}),
    ("select", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) {\n"
     "   return in.uv.x < in.uv.y ? in.col * 2.0 : float4(in.uv, in.uv.y - in.uv.x, 1); }\n",
     VS_UVCOL[1],
     UV_COL_IN + FRAG_OUT +
     "void main() { o = uv.x < uv.y ? col * 2.0 : vec4(uv, uv.y - uv.x, 1.0); }\n",
     [4 * (N + 3)], {}),
    ("mvp", 4,
     "vertex P vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]],\n"
     "              constant float4x4 &m [[buffer(1)]]) {\n"
     "   P v; v.pos = m * p[vid]; v.col = p[vid + 1]; return v; }\n",
     "fragment float4 fs_t(P in [[stage_in]]) { return in.col * in.col.w; }\n",
     PUSH_MAT + COL_OUT +
     "void main() { gl_Position = pc.m * pc.p.v[gl_VertexIndex];\n"
     "   col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + FRAG_OUT + "void main() { o = col * col.w; }\n",
     [4 * (N + 1)], {"fint": True, "udata": (8, 16)}),
]


def apple_pair(name, vs, fs):
    src = METAL_HEAD + vs + fs
    import hashlib
    h = hashlib.sha256(src.encode()).hexdigest()[:16]
    os.makedirs(CACHE, exist_ok=True)
    paths = [os.path.join(CACHE, "%s-%s.apple.%s" % (name, h, k)) for k in ("vs", "fs")]
    if not all(os.path.exists(p) for p in paths):
        gc = g10test.load_g10_compile()
        msrc = os.path.join(CACHE, "%s-%s.metal" % (name, h))
        with open(msrc, "w") as f:
            f.write(src)
        tmp = os.path.join(CACHE, "%s-%s.exe" % (name, h))
        objs = gc.compile_render(msrc, "vs_t", "fs_t", tmp)
        for p, k in zip(paths, ("vertex", "fragment")):
            with open(p, "wb") as f:
                f.write(gc.sections(objs[k])[("__TEXT", "__text")][1])
    return [open(p, "rb").read() for p in paths]


def our_pair(name, vert, frag):
    os.makedirs(CACHE, exist_ok=True)
    out = []
    for st, body, head in (("vert", vert, GLSL_VERT_HEAD), ("frag", frag, GLSL_FRAG_HEAD)):
        base = os.path.join(CACHE, "%s.%s" % (name, st))
        with open(base, "w") as f:
            f.write(head + body)
        r = subprocess.run(["glslangValidator", "-V", "--target-env", "vulkan1.2", base,
                            "-o", base + ".spv"], capture_output=True, text=True)
        if r.returncode:
            return "glslang: " + (r.stdout + r.stderr).strip().splitlines()[-1]
        if os.path.exists(base + ".bin"):
            os.unlink(base + ".bin")
        r = subprocess.run([g10test.XD_COMPILE, base + ".spv", "main", base + ".bin", "-v",
                            "--stage", st], capture_output=True, text=True)
        with open(base + ".log", "w") as f:
            f.write(r.stderr)
        if r.returncode or not os.path.exists(base + ".bin"):
            lines = [l for l in r.stderr.splitlines() if l.startswith("xd:")]
            return "%s: %s" % (st, (lines or r.stderr.strip().splitlines()[-1:] or ["?"])[0])
        out.append(open(base + ".bin", "rb").read())
    return out


def floats_close(a, b, ulp):
    if a == b:
        return True
    return g10test.ulp_diff(a, b) <= ulp


def run_test(t, verbose):
    name, ncomp, mvs, mfs, gvs, gfs, sizes, opts = t
    try:
        apple = apple_pair(name, mvs, mfs)
    except Exception as e:  # noqa: BLE001
        return "APPLE-FAIL", str(e)
    ours = our_pair(name, gvs, gfs)
    if isinstance(ours, str):
        return "NO-COMPILE", ours
    rng = random.Random(name)
    # fint: small integer-valued floats, exact in any order of evaluation
    val = (lambda: float(rng.randrange(-8, 8))) if opts.get("fint") else \
        (lambda: rng.uniform(-100, 100))
    bufs = [bytearray(struct.pack("<%df" % n, *[val() for _ in range(n)])) for n in sizes]
    ulp = opts.get("ulp", 0)
    udata = None
    if "udata" in opts:
        off, n = opts["udata"]
        udata = (off, struct.pack("<%df" % n, *[val() for _ in range(n)]))
    # vertex
    try:
        va = g10emu.run_graphics(apple[0], [bytearray(b) for b in bufs], N, g10_len,
                                 udata=udata)
    except Exception as e:  # noqa: BLE001
        return "EMU-APPLE", "vertex: %s" % e
    try:
        vo = g10emu.run_graphics(ours[0], [bytearray(b) for b in bufs], N, g10_len,
                                 udata=udata)
    except Exception as e:  # noqa: BLE001
        return "EMU-OURS", "vertex: %s" % e
    for i in range(N):
        if sorted(va[i].out) != sorted(vo[i].out):
            return "FAIL", "vertex %d: slots %s, ours %s" % (i, sorted(va[i].out), sorted(vo[i].out))
        for k in va[i].out:
            if not floats_close(va[i].out[k], vo[i].out[k], ulp):
                return "FAIL", "vertex %d slot %d: Apple %r, ours %r" % (
                    i, k, g10emu.f32(va[i].out[k]), g10emu.f32(vo[i].out[k]))
    # fragment
    vary = [{1 + j: g10emu.u32f(rng.uniform(-100, 100)) for j in range(ncomp)}
            for _ in range(N)]
    for v in vary:
        v[0] = g10emu.u32f(1.0)                   # the position's w
    try:
        fa = g10emu.run_graphics(apple[1], [], N, g10_len, vary=vary)
    except Exception as e:  # noqa: BLE001
        return "EMU-APPLE", "fragment: %s" % e
    try:
        fo = g10emu.run_graphics(ours[1], [], N, g10_len, vary=vary)
    except Exception as e:  # noqa: BLE001
        return "EMU-OURS", "fragment: %s" % e
    for i in range(N):
        if fa[i].tile is None or fo[i].tile is None:
            return "FAIL", "fragment %d: no tile store (Apple %s, ours %s)" % (
                i, fa[i].tile is not None, fo[i].tile is not None)
        if fa[i].tile_bits != fo[i].tile_bits or len(fa[i].tile) != len(fo[i].tile):
            return "FAIL", "fragment %d: tile format" % i
        for c, (x, y) in enumerate(zip(fa[i].tile, fo[i].tile)):
            if not floats_close(x, y, ulp):
                return "FAIL", "fragment %d comp %d: Apple %r, ours %r" % (
                    i, c, g10emu.f32(x), g10emu.f32(y))
    return "PASS", "(vs %d vs Apple %d bytes, fs %d vs %d)" % (
        len(ours[0]), len(apple[0]), len(ours[1]), len(apple[1]))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("-")]
    verbose = "-v" in sys.argv
    tests = [t for t in TESTS if not args or t[0] in args]
    results = {}
    for t in tests:
        status, why = run_test(t, verbose)
        results[status] = results.get(status, 0) + 1
        print("%-10s %-8s %s" % (status, t[0], why))
    print("\n" + ", ".join("%d %s" % (n, s) for s, n in sorted(results.items())))
    sys.exit(0 if set(results) <= {"PASS"} else 1)


if __name__ == "__main__":
    main()
