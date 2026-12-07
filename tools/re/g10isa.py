#!/usr/bin/env python3
"""The A11 (G10) shader instruction set from Apple's own compiler.

    tools/re/g10isa.py [KERNEL ...]        side by side, all corpus kernels
    tools/re/g10isa.py --arch g13g k_fadd  another comparison target

Every kernel of tools/re/g10-corpus/*.metal (functions named k_*) is
compiled with Xcode's Metal toolchain (scripts/host/g10-compile.py) for the
A11 (applegpu_g10p) and for the A12 (applegpu_g11p, default comparison) or
another target. The comparison target is disassembled with Dougall
Johnson's applegpu (.cache/applegpu, the M1/G13 instruction set, which also
decodes almost all A12 code); the A11 code is printed as raw bytes next to
it, split into instructions by the lengths known so far (G10_LENGTHS),
unknown first words marked "?". docs/G10-ISA.md has the findings.

Results are cached in .cache/g10isa/ by source hash and architecture.
"""

import argparse
import glob
import hashlib
import importlib.util
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CORPUS = os.path.join(REPO, "tools", "re", "g10-corpus")
CACHE = os.path.join(REPO, ".cache", "g10isa")
APPLEGPU = os.path.join(REPO, ".cache", "applegpu", "applegpu-main")


def load_compiler():
    spec = importlib.util.spec_from_file_location(
        "g10c", os.path.join(REPO, "scripts", "host", "g10-compile.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


G10C = load_compiler()


def kernels():
    """[(name, source file)] for every corpus program: compute kernels k_*,
    and render pipelines as two entries fs_X.vs / fs_X.fs (fragment function
    fs_X with vertex function vs_X, or vs_default if there is no vs_X)."""
    out = []
    for path in sorted(glob.glob(os.path.join(CORPUS, "*.metal"))):
        src = open(path).read()
        # kernel void k_x(...), and macro calls F2(k_x, ...) at the start of a line
        for m in re.finditer(r"\bkernel\s+void\s+(k_\w+)|^[A-Z]\w*\(\s*(k_\w+)", src, re.M):
            out.append((m.group(1) or m.group(2), path))
        for m in re.finditer(r"\bfragment\s+[\w<>:, ]+?\s+(fs_\w+)\s*\(|^[A-Z]\w*\(\s*(fs_\w+)",
                             src, re.M):
            fs = m.group(1) or m.group(2)
            out.append((fs + ".vs", path))
            out.append((fs + ".fs", path))
    return out


def vertex_for(src, fs):
    vs = "vs_" + fs[3:]
    return vs if re.search(r"\b%s\b" % vs, src) else "vs_default"


def code(path, name, arch):
    """The __TEXT,__text bytes of program `name` compiled for `arch` (cached)."""
    src = open(path, "rb").read()
    key = hashlib.sha256(src + name.encode() + arch.encode()).hexdigest()[:20]
    os.makedirs(CACHE, exist_ok=True)
    cached = os.path.join(CACHE, "%s.%s.%s.bin" % (name, arch, key))
    if not os.path.exists(cached):
        tmp = os.path.join(CACHE, "tmp-%s" % key)
        if name.endswith((".vs", ".fs")):
            fs = name[:-3]
            objs = G10C.compile_render(path, vertex_for(src.decode(), fs), fs, tmp,
                                       arch="applegpu_" + arch)
            obj = objs["vertex" if name.endswith(".vs") else "fragment"]
            leftovers = [tmp, tmp + ".vertex.obj", tmp + ".fragment.obj"]
        else:
            obj = G10C.compile_kernel(path, name, tmp, arch="applegpu_" + arch)
            leftovers = [tmp, tmp + ".obj"]
        text = G10C.sections(obj)[("__TEXT", "__text")][1]
        for f in leftovers:
            if os.path.exists(f):
                os.remove(f)
        with open(cached, "wb") as f:
            f.write(text)
    return open(cached, "rb").read()


def disassemble(text):
    """applegpu's listing as [(offset, hex, asm)]: runs of zero padding and of
    trap (08 00) are folded into one line; an instruction applegpu cannot
    decode is shown as its 2 bytes, and decoding goes on after them."""
    sys.path.insert(0, APPLEGPU)
    import applegpu    # noqa: E402  (applegpu's module)
    p, out = 0, []
    while p < len(text):
        if text[p:p + 2] in (b"\0\0", b"\x08\x00"):
            q = p
            while text[q:q + 2] == text[p:p + 2]:
                q += 2
            out.append((p, text[p:p + 2].hex(), "(%s x %d)" % (
                "zero" if text[p] == 0 else "trap", (q - p) // 2)))
            p = q
            continue
        n = applegpu.opcode_to_number(text[p:])
        length, asm = 2, "<unknown>"
        for o in applegpu.instruction_descriptors:
            if o.matches(n):
                try:
                    length = o.decode_size(n)
                    asm = str(o.disassemble(n, pc=p))
                except Exception as e:      # applegpu asserts on some encodings
                    length, asm = 2, "<%s: %s>" % (o.decode_mnem(n), type(e).__name__)
                break
        out.append((p, text[p:p + length].hex(), asm))
        p += length
    return out


def g10_len(b):
    """Length in bytes of the A11 instruction starting at b, or 0 if unknown.
    From the compiler pairs (docs/G10-ISA.md, "Lengths")."""
    op = b[0]
    lo = op & 0xf
    if lo == 0x5:                               # memory: load/store/atomic
        return 8
    if op in (0x08, 0x38, 0x0d):                # stop/trap, wait, barrier
        return 2
    if op == 0x20 or (op == 0x00 and len(b) > 1 and b[1] == 0xc0):
        return 6                                # jmp_exec_none / _any, as on the A12
    if op == 0x26:                              # push_exec
        return 6
    if op & 0x3f == 0x21 and len(b) > 5:        # texture sample (21) / read (61), bit 7
        return 10 if b[5] & 0x80 else 6         # 3D/array; long form: byte 5 bit 7
    if op == 0x48:                              # wait_pix, as on the A12
        return 4
    if op & 0x7f == 0x09:                       # 09/89 tile store (format bit 0 in bit 7,
        return 8                                # docs/G10-TILE-STORES.md)
    if op & 0x7f == 0x79:                       # 79/f9 tile read (G10-TILE-STORES.md)
        return 8
    if op == 0x59:                              # MSAA coverage read before a sample loop
        return 8
    if op & 0x81 == 0x81 and len(b) > 5 and b[1] == 0xc0 and b[5] == 0x20:
        return 6                                # texture loads 81/83/87 c0 .. .. 00 20
    if op & 0x7f == 0x01:                       # vertex output store, as on the A12
        return 4
    if op in (0x51, 0x11, 0x91) and len(b) > 3:  # varying read (perspective 51, linear
                                                # 11, flat 91): long form flag
        return 8 if b[3] & 0x80 else 4
    if op in (0xc1, 0x58):                      # discard, signal_pix
        return 4
    if op == 0x1e and len(b) > 1 and b[1] & 1:  # icmpsel (destination type 1 or 3): long;
        return 8                                # types 0 and 2 are the if forms
    if op == 0x41:                              # fe RR 23: the fragment's depth output;
        return 4                                # 01 00 80 before the stop of Apple's
                                                # driver shaders: not known
    if op == 0x71:                              # end-of-tile store (not a condition)
        return 6
    if op & 0x3f == 0x12:                       # immediate: bit 6 = 32 bits
        return 6 if op & 0x40 else 4
    if op & 0x1f == 0x02:                       # uniform moves, special registers
        return 4
    if lo in (0xa, 0x6) and (op >> 4) & 3 == 2:  # fp execution-mask (if/else/while
        return 6                                # _fcmp): selector (cc << 2) | 2
    if lo == 0xa:                               # fp32 ALU, selector in bits 7:4
        return {0x0: 4, 0x4: 6, 0x8: 6, 0xc: 8}.get(op >> 4, 8)
    if lo == 0x6 and op != 0x26:                # fp16: the fp32 pattern (fmul/fadd seen;
        return {0x0: 4, 0x4: 6, 0x8: 6, 0xc: 8}.get(op >> 4, 8)  # the rest by analogy)
    if lo == 0xe and len(b) > 5:                # integer/control: long form flag
        return 8 if b[5] & 0x80 else 6
    return 0


def g10_split(text):
    """Split A11 code into instructions with g10_len; stop at the first unknown."""
    p, out = 0, []
    while p < len(text):
        n = g10_len(text[p:])
        if not n:
            out.append((p, text[p:].hex(" "), "?"))
            break
        out.append((p, text[p:p + n].hex(" "), ""))
        p += n
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*")
    ap.add_argument("--arch", default="g11p", help="comparison target (default g11p, the A12)")
    args = ap.parse_args()
    for name, path in kernels():
        if args.names and name not in args.names:
            continue
        print("=" * 100)
        try:
            g10 = code(path, name, "g10p")
            ref = code(path, name, args.arch)
        except Exception as e:      # e.g. SIMD-group functions: A13 and later only
            print("%s  (%s)   does not compile: %s" % (name, os.path.basename(path),
                                                     type(e).__name__))
            continue
        print("%s  (%s)   G10 %d bytes, %s %d bytes" % (name, os.path.basename(path), len(g10),
                                                     args.arch.upper(), len(ref)))
        print("-- %s (applegpu)" % args.arch.upper())
        for off, hx, asm in disassemble(ref):
            print("  %4x: %-24s %s" % (off, hx, asm))
        print("-- G10")
        for off, hx, note in g10_split(g10):
            print("  %4x: %s %s" % (off, hx, note))


if __name__ == "__main__":
    main()
