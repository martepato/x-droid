#!/usr/bin/env python3
"""Check a GPU lab job offline: build the memory image the lab would write
(gpu-lab.py's job lines, for a made-up heap address), walk the GPU page
tables in it the way the GPU does (docs/GPU.md "GPU page tables": 40-bit
VAs, 16 KiB pages, L0 32-bit entries, L1/L2 64-bit), and check that what
the job means is where the GPU will look:

  xdtest   the kernel's code in the shader page, the buffer addresses in
           the uniform block the state program loads, every input buffer
           byte for byte at its address, the output buffer zeroed
  gfx      for each lab draw mode (plain, colour, texture, cube): the ta3d
           job with Apple's shaders and with ours (XD_DRAW_OURS=1) differ
           only in the shader mains and the launch words that point at
           them, ours sit where those words point, and in the emulator our
           vertex main gives Apple's outputs on the job's own vertex data
           and our fragment main Apple's tile values

    scripts/host/gpu-lab-verify.py xdtest [TEST...]    (all g10test kernels)
    scripts/host/gpu-lab-verify.py gfx

No phone needed. Exit status 0 if every check holds.
"""
import importlib.util
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
HEAP_PA = 0x9_8000_0000          # any 16 KiB-aligned address will do


def load_lab():
    spec = importlib.util.spec_from_file_location("gpulab", os.path.join(HERE, "gpu-lab.py"))
    lab = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lab)
    return lab


class Image:
    """The heap words a job writes, read back as the GPU would."""

    def __init__(self, lines):
        self.w = {}
        for line in lines:
            f = line.split()
            if f[0] != "heap":
                continue
            base = int(f[1], 0)
            for i, v in enumerate(f[2:]):
                self.w[base + 4 * i] = int(v, 0) & 0xffffffff

    def u32(self, off):
        return self.w.get(off, 0)

    def u64(self, off):
        return self.u32(off) | self.u32(off + 4) << 32

    def walk(self, lab, va):
        """Heap offset behind GPU VA va (context 0), or None."""
        i0, i1, i2 = (va >> 30) & 0x3ff, (va >> 21) & 0x1ff, (va >> 14) & 0x7f
        l0 = self.u32(lab.HEAP_GPU_ROOT + 4 * i0)
        if not l0 & 1:
            return None
        l1_pa = (l0 >> 4) << 12
        l1 = self.u64(l1_pa - HEAP_PA + 8 * i1)
        if l1 & 3 != 3:
            return None
        l2_pa = l1 & ~0x3ff
        l2 = self.u64(l2_pa - HEAP_PA + 8 * i2)
        if not l2 & 1:
            return None
        page = (l2 & 0xfffffffff000) & ~(lab.GPU_PAGE - 1)
        return page - HEAP_PA + (va & (lab.GPU_PAGE - 1))

    def read(self, lab, va, n):
        out = bytearray()
        for k in range(n):
            off = self.walk(lab, va + k)
            if off is None:
                return None
            out.append((self.u32(off & ~3) >> (8 * (off & 3))) & 0xff)
        return bytes(out)


def check_xdtest(lab, name):
    os.environ["XD_TEST"] = name
    lab.XDTEST.clear()
    case = lab.xdtest_case()
    img = Image(lab.job_xdtest(HEAP_PA))
    problems = []
    # code: somewhere in the shader page at USC_BASE
    page = img.read(lab, lab.USC_BASE, lab.GPU_PAGE)
    if page is None or case["code"] not in page:
        problems.append("kernel code not in the shader page")
    # buffer addresses in the uniform block (state program: STATE_BASE)
    ub = img.read(lab, lab.STATE_BASE + lab.UBLOCK, 8 * len(case["bufs"]))
    if ub is None:
        problems.append("uniform block not mapped")
        return problems
    vas = struct.unpack("<%dQ" % len(case["bufs"]), ub)
    for i, (va, b) in enumerate(zip(vas, case["bufs"])):
        got = img.read(lab, va, len(b))
        if got is None:
            problems.append("buffer %d at %#x not mapped" % (i, va))
        elif i == 0 and any(got):
            problems.append("output buffer not zeroed")
        elif i > 0 and got != bytes(b):
            problems.append("buffer %d differs at %#x" % (i, va))
    # the result check reads the output buffer where it is
    if lab.XDTEST.get("out_heap") != img.walk(lab, vas[0]):
        problems.append("the result check would read the wrong place")
    return problems


GFX_MODES = {
    "plain": {"XD_DRAW_COLOR": "1,0.06,0.94,1"},
    "colour": {"XD_DRAW_VARY": "1"},
    "texture": {"XD_DRAW_TEX": "1"},
    "cube": {"XD_DRAW_CUBE": "1", "XD_PPP_CULL": "1"},
}
GFX_COMMON = {"XD_DRAW_VERTS": "1", "XD_TA_DRAW": "1", "XD_3D_BG": "clear"}


def gfx_job(mode, ours):
    """(lab module, job image, programs) for a draw mode, Apple's shaders or ours"""
    for k in list(os.environ):
        if k.startswith("XD_"):
            del os.environ[k]
    os.environ.update(GFX_COMMON)
    os.environ.update(GFX_MODES[mode])
    if ours:
        os.environ["XD_DRAW_OURS"] = "1"
    lab = load_lab()                       # DRAW_VMAIN/FMAIN depend on XD_DRAW_OURS
    progs = dict(lab.draw_programs())
    return lab, Image(lab.job_ta3d(HEAP_PA)), progs


def launch_target(word):
    return (word >> 38) << 6


def check_gfx(mode):
    import random
    sys.path.insert(0, os.path.join(REPO, "tools", "re"))
    import g10emu
    from g10isa import g10_len
    problems = []
    la, ia, pa = gfx_job(mode, False)
    lo, io, po = gfx_job(mode, True)
    vm_a, fm_a = pa[la.DRAW_VMAIN], pa[la.DRAW_FMAIN]
    vm_o, fm_o = po[lo.DRAW_VMAIN], po[lo.DRAW_FMAIN]
    # ours where the launch words point
    usc = lambda img, off, n: bytes((img.u32(lo.GPU_SHADER + ((off + k) & ~3)) >>
                                     (8 * ((off + k) & 3))) & 0xff for k in range(n))
    if usc(io, lo.DRAW_VMAIN, len(vm_o)) != vm_o or usc(io, lo.DRAW_FMAIN, len(fm_o)) != fm_o:
        problems.append("our mains not at DRAW_VMAIN/FMAIN in the job image")
    vs, fs = po[lo.DRAW_VS_PROG], po[lo.DRAW_FS_PROG]
    vlaunch = [w for w in struct.unpack("<%dQ" % (len(vs) // 8), vs[:len(vs) // 8 * 8])
               if w & 0xff in (0x0f, 0x1f)]
    flaunch = [w for w in struct.unpack("<%dQ" % (len(fs) // 8), fs[:len(fs) // 8 * 8])
               if w & 0xff == 0x1f]
    if not vlaunch or launch_target(vlaunch[-1]) != lo.DRAW_VMAIN:
        problems.append("vertex launch word does not point at our vertex main")
    if not flaunch or launch_target(flaunch[-1]) != lo.DRAW_FMAIN:
        problems.append("fragment launch word does not point at our fragment main")
    # nothing else differs: compare the images outside the USC page
    usc_lo, usc_hi = lo.GPU_SHADER, lo.GPU_SHADER + lo.GPU_PAGE
    diff = [o for o in set(ia.w) | set(io.w)
            if not usc_lo <= o < usc_hi and ia.u32(o) != io.u32(o)]
    if diff:
        problems.append("%d words differ outside the shader page (first at heap %#x)" %
                        (len(diff), min(diff)))
    # the emulator: vertex outputs on the job's own vertex data
    verts = la.draw_verts()
    data = bytearray(struct.pack("<%df" % len(verts), *verts))
    n = 36 if la.cube_on() else len(verts) // (6 if la.vary_on() else 4 if la.tex_on() else 2)
    try:
        va = g10emu.run_graphics(vm_a, [bytearray(data)], n, g10_len)
        vo = g10emu.run_graphics(vm_o, [bytearray(data)], n, g10_len)
        for i in range(n):
            if sorted(va[i].out) != sorted(vo[i].out):
                problems.append("vertex %d: output slots %s, ours %s" % (
                    i, sorted(va[i].out), sorted(vo[i].out)))
                break
            bad = [k for k in va[i].out if abs(g10emu.f32(va[i].out[k]) - g10emu.f32(vo[i].out[k]))
                   > 1e-5 * max(1.0, abs(g10emu.f32(va[i].out[k])))]
            if bad:
                problems.append("vertex %d slot %d: Apple %r, ours %r" % (
                    i, bad[0], g10emu.f32(va[i].out[bad[0]]), g10emu.f32(vo[i].out[bad[0]])))
                break
    except Exception as e:  # noqa: BLE001
        problems.append("vertex emulation: %s" % e)
    # fragment: the same varyings (slot 0 = w, then the varying)
    rng = random.Random(mode)
    ncomp = 4 if (la.vary_on() or la.cube_on()) else 2 if la.tex_on() else 0
    vary = [{j: g10emu.u32f(rng.uniform(0, 1)) for j in range(ncomp + 1)} for _ in range(32)]
    try:
        fa = g10emu.run_graphics(fm_a, [], 32, g10_len, vary=vary)
        fo = g10emu.run_graphics(fm_o, [], 32, g10_len, vary=vary)
        for i in range(32):
            if (fa[i].tile, fa[i].tile_bits) != (fo[i].tile, fo[i].tile_bits):
                problems.append("fragment %d: Apple %s/%d, ours %s/%d" % (
                    i, fa[i].tile, fa[i].tile_bits, fo[i].tile, fo[i].tile_bits))
                break
    except Exception as e:  # noqa: BLE001
        problems.append("fragment emulation: %s" % e)
    return problems


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "gfx":
        bad = 0
        for mode in GFX_MODES:
            problems = check_gfx(mode)
            print("%-8s %s" % (mode, "ok" if not problems else "; ".join(problems)))
            bad += bool(problems)
        print("== %d of %d draw modes check out" % (len(GFX_MODES) - bad, len(GFX_MODES)))
        sys.exit(1 if bad else 0)
    if len(sys.argv) < 2 or sys.argv[1] != "xdtest":
        sys.exit(__doc__)
    lab = load_lab()
    names = sys.argv[2:] or subprocess.run(
        [sys.executable, os.path.join(REPO, "tools", "re", "g10test.py"), "--names"],
        capture_output=True, text=True, check=True).stdout.split()
    bad = 0
    for name in names:
        problems = check_xdtest(lab, name)
        print("%-10s %s" % (name, "ok" if not problems else "; ".join(problems)))
        bad += bool(problems)
    print("== %d of %d jobs check out" % (len(names) - bad, len(names)))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
