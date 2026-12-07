#!/usr/bin/env python3
"""Disassembler for the A11's (G10) GPU instruction set.

    tools/re/g10dis.py FILE.bin [OFFSET]     raw code (e.g. .cache/g10isa/*.bin)
    tools/re/g10dis.py --hex "8a 03 c2 c0 24 00 08 01"
    tools/re/g10dis.py --check               every corpus pair against applegpu

Lengths from tools/re/g10isa.py (g10_len), fields from docs/G10-ISA.md.
Registers are printed as applegpu prints them: r<N> for a 32-bit register
(N = half index / 2), r<N>l / r<N>h for 16-bit halves, u<N> for uniforms
(also in halves), immediates as numbers. Fields not yet decoded are shown
raw. --check decodes every A11 instruction of the corpus that pairs with an
A12 instruction (tools/re/g10fields.py) and compares the destination and
the register sources with applegpu's decoding of the A12 instruction; it
reports agreement per instruction class, where the two compilers allocate
the same registers.
"""

import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def _g10isa():
    import importlib.util
    spec = importlib.util.spec_from_file_location("g10isa", os.path.join(HERE, "g10isa.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


G = _g10isa()

FP_UNARY = {0x0: "floor", 0x8: "rcp", 0x9: "rsqrt", 0xa: "sin_pt_1", 0xc: "log2",
            0xd: "exp2", 0xe: "sin_pt_2"}
INT_OPS = {0x0: "iadd", 0x4: "isub", 0x8: "imadd", 0x7: "bitop", 0x2: "bfi", 0x6: "bfeil",
           0xe: "asr", 0x3: "bitcount", 0xb: "convert", 0x1: "icmpsel", 0x9: "while_icmp",
           0xd: "pop_exec"}
BITOP_TT = {0x8: "and", 0xe: "or", 0x6: "xor", 0x5: "not", 0x3: "not"}
BITCOUNT = {0x8: "popcount", 0x4: "bitrev", 0xc: "ffs"}
ICMP_CC = {0: "ueq", 1: "ult", 2: "ugt", 4: "seq", 5: "slt", 6: "sgt"}
# fp compare-select: the opcode's bits 7:4 are (M1 condition << 1) | 1
FCMP_CC = {0: "eq", 1: "lt", 2: "gt", 3: "ltn", 5: "ge", 6: "le", 7: "gtn"}
SIZE = {0: 16, 1: 32, 2: 64}


def ireg(byte, size):
    """An integer source of the given size (16/32/64 bits; type 0 = immediate)."""
    t, n = byte >> 6, byte & 0x3f
    if t == 0:
        return "#%d" % n
    if size == 64:
        return "r%d_r%d" % (n >> 1, (n >> 1) + 1)
    return reg(n, size == 32)


def reg(half, size32=True):
    """A register operand in 16-bit halves."""
    if size32:
        return "r%d" % (half >> 1) if half % 2 == 0 else "r%d?" % (half >> 1)
    return "r%d%s" % (half >> 1, "h" if half & 1 else "l")


def fp8(v):
    """Apple's 8-bit float immediate (as on the M1): sign in bit 7, exponent
    in bits 6:4 with bias 3, mantissa in bits 3:0 (0x30 = 1.0, 0x4c = 3.5)."""
    e, m = (v >> 4) & 7, v & 0xf
    x = (m / 16.0) * 2.0 ** -2 if e == 0 else (1 + m / 16.0) * 2.0 ** (e - 3)
    return -x if v & 0x80 else x


def src(byte, size32=True, imm_hi=0, fp=False):
    """A one-byte source operand: register in bits 5:0, type in bits 7:6
    (0 = immediate for ALU instructions; fp instructions take an 8-bit float)."""
    t, n = byte >> 6, byte & 0x3f
    if t == 0:
        v = n | imm_hi << 6
        return "%g" % fp8(v) if fp else "#%d" % v
    return reg(n, size32)


def dest(word0, fp=False):
    """Destination of a 6/8-byte ALU instruction: register in bits 15:10.
    For fp instructions bit 8 is set for a 32-bit result (k_f2h: 16-bit) and
    bit 9 is a cache hint; integer results are printed as 32-bit (their size
    is not in bits 9:8; not yet found)."""
    d = (word0 >> 10) & 0x3f
    return reg(d, bool(word0 & 0x100) if fp else True)


_APPLEGPU = None


def a12_decode(b):
    """applegpu's (G13 table) decoding of an A12-identical encoding, or None."""
    global _APPLEGPU
    if _APPLEGPU is None:
        sys.path.insert(0, G.APPLEGPU)
        import applegpu
        _APPLEGPU = applegpu
    n = _APPLEGPU.opcode_to_number(b)
    for o in _APPLEGPU.instruction_descriptors:
        if o.matches(n):
            try:
                text = str(o.disassemble(n, pc=0))
            except Exception:
                return None
            mn, _, rest = text.partition(" ")
            return mn, rest.strip()
    return None


MASK_FCC = {0: "eq", 1: "lt", 2: "gt", 3: "cc3"}


def mask_decode(b, n):
    """Execution-mask instructions (docs/G10-ISA.md "Control flow"):
    (mnemonic, operands) or None. Operands as applegpu prints them: the
    condition (n... = inverted), A, B, the push/pop count."""
    op, lo = b[0], b[0] & 0xf
    if n != 6:
        return None
    if (op == 0x1e and not b[1] & 1) or op in (0x9e, 0xde):
        m = b[4]
        cnt = m >> 6
        if op == 0xde:
            return "pop_exec", "r0l, %d" % cnt
        cc = ICMP_CC.get((m >> 3) & 7, "cc%d" % ((m >> 3) & 7))
        if b[1] & 4:
            cc = "n" + cc
        name = "if_icmp" if op == 0x1e else "while_icmp"
        return name, "r0l, %s, %s, %s, %d" % (cc, ireg(b[2], 32 if m & 2 else 16),
                                             ireg(b[3], 32 if m & 4 else 16), cnt)
    if lo in (0xa, 0x6) and (op >> 4) & 3 == 2:
        m = b[4]
        kind = ("if", "else", "while", "op3")[m >> 6]
        cnt, bhi = b[5] >> 6, (b[5] >> 4) & 3
        cc = MASK_FCC[op >> 6]
        if (b[1] & 1) != ((b[1] >> 2) & 1):
            cc = "n" + cc
        size32 = lo == 0xa
        a = src(b[2], bool(m & 4) and size32, fp=True) + (".abs" if m & 1 else "") + \
            (".neg" if m & 2 else "")
        bb = src(b[3], bool(m & 0x20) and size32, bhi, fp=True) + (".abs" if m & 8 else "") + \
            (".neg" if m & 0x10 else "")
        if op == 0x26 and b[2] == 0 and b[3] == 0 and not b[1] & 5 and not bhi:
            return {"if": "push_exec", "else": "else_exec", "while": "while_exec"}.get(
                kind, kind), "r0l, %d" % cnt
        return "%s_fcmp%s" % (kind, "" if size32 else "16"), "r0l, %s, %s, %s, %d" % (
            cc, a, bb, cnt)
    return None


def decode(b):
    """(length, mnemonic, operand string, fields dict) of the instruction at b."""
    n = G.g10_len(b)
    if not n:
        return 2, "?", b[:2].hex(" "), {}
    op, lo = b[0], b[0] & 0xf
    w0 = b[0] | b[1] << 8 if len(b) > 1 else op
    f = {}
    if op == 0x08:
        return n, ("stop" if b[1] == 0x01 else "trap"), "", f
    if op == 0x38:
        return n, "wait", str(b[1]), f
    if op == 0x0d:
        return n, "threadgroup_barrier", "", f
    if op & 0x1f == 0x02 or op & 0x3f == 0x12:
        dt = (op >> 7) | ((op >> 5) & 2)            # bit 7 = cache, bit 6 = 32 bits
        f["D"] = b[1] & 0x3f
        if op & 0x20:                               # get_sr
            sr = (b[2] & 0x3f) | ((b[3] >> 2) & 1) << 6
            f["SR"] = sr
            return n, "get_sr", "%s, sr%d" % (reg(f["D"], bool(op & 0x40)), sr), f
        if op & 0x10:                               # immediate
            imm = struct.unpack_from("<I" if n == 6 else "<H", b, 2)[0]
            f["imm"] = imm
            return n, "mov_imm", "%s, %#x" % (reg(f["D"], n == 6), imm), f
        to_uniform = bool(b[3] & 0x10)
        s = b[2]
        if to_uniform:
            return n, "uniform_store", "u%d, %s" % (b[1] >> 1, reg(s & 0x3f, bool(op & 0x40))), f
        sv = "u%d" % ((s & 0x3f) >> 1) if s >> 6 == 0 else reg(s & 0x3f)
        f["A"] = s & 0x3f
        return n, "mov", "%s, %s" % (reg(f["D"], bool(op & 0x40)), sv), f
    if lo == 0x5:
        # the A12's encoding except bit 44, which the A12 sets (docs/G10-ISA.md)
        a12 = bytearray(b[:n])
        a12[5] |= 0x10
        r = a12_decode(bytes(a12) + b"\0" * 8)
        if r:
            return n, r[0], r[1], f
        return n, "mem_%02x" % op, b[1:n].hex(" "), f
    mask = mask_decode(b, n)
    if mask:
        return n, mask[0], mask[1], f
    if lo == 0xa or (lo == 0x6 and op != 0x26):
        size32 = lo == 0xa
        sel = op >> 4
        f["D"] = (w0 >> 10) & 0x3f
        d = dest(w0, fp=True)
        if sel == 0 and n == 4:
            fn = FP_UNARY.get((b[3] >> 3) & 0xf, "fop%x" % ((b[3] >> 3) & 0xf))
            f["A"] = b[2] & 0x3f
            return n, fn, "%s, %s" % (d, src(b[2], size32)), f
        base = {0x4: "fmul", 0x8: "fadd", 0xc: "fmadd"}.get(sel, "fcmpsel")
        mn = base + ("32" if size32 else "16")
        mods = b[4]
        if mods & 0x40:
            mn += ".sat"
        hi = (b[5] >> 4) & 3 if n == 6 else 0
        # byte 4: A abs/neg/32-bit = bits 0/1/2, B abs/neg/32-bit = bits 3/4/5
        a = (src(b[2], bool(mods & 0x04), fp=True) + (".abs" if mods & 0x01 else "") +
             (".neg" if mods & 0x02 else ""))
        bb = (src(b[3], bool(mods & 0x20), hi, fp=True) + (".abs" if mods & 0x08 else "") +
              (".neg" if mods & 0x10 else ""))
        f["A"], f["B"] = b[2] & 0x3f, b[3] & 0x3f
        ops = [d, a, bb]
        if base == "fmadd":         # C in byte 5, its modifiers in byte 6 (neg 1, 32-bit 2)
            if b[3] >> 6 == 0:      # an immediate B keeps bits 7:6 in 61:60
                bb = (src(b[3], False, (b[7] >> 4) & 3, fp=True) +
                      (".abs" if mods & 0x08 else "") + (".neg" if mods & 0x10 else ""))
                ops[2] = bb
            ops.append(src(b[5], bool(b[6] & 0x04), fp=True) + (".abs" if b[6] & 0x01 else "") +
                       (".neg" if b[6] & 0x02 else ""))
        elif base == "fcmpsel":
            cc = FCMP_CC.get(sel >> 1, "cc%x" % sel) if sel & 1 else "cc%x" % sel
            ops = [cc] + ops + [src(b[5], size32, fp=True), src(b[6], size32, fp=True)]
        return n, mn, ", ".join(ops), f
    if lo == 0xe:
        sel = op >> 4
        name = INT_OPS.get(sel, "int%x" % sel)
        f["D"] = (w0 >> 10) & 0x3f
        d = dest(w0)
        if name == "bitop":
            name = BITOP_TT.get(b[4] >> 4, "bitop%x" % (b[4] >> 4))
        elif name == "bitcount":
            name = BITCOUNT.get(b[4] >> 4, "bitcount%x" % (b[4] >> 4))
        elif name == "convert":
            f["mode"] = b[2] & 0xf
            return n, "convert", "mode%d, %s, %s%s" % (b[2] & 0xf, d, src(b[3]),
                                                       ", rte" if b[4] & 0x40 else ""), f
        f["A"], f["B"] = b[2] & 0x3f, b[3] & 0x3f
        ops = [d, src(b[2]), src(b[3])]
        if name in ("iadd", "isub"):        # byte 4: D 1:0, A 3:2, B 5:4 (0/1/2 = 16/32/64)
            sd, sa, sb = (SIZE.get((b[4] >> k) & 3, 32) for k in (0, 2, 4))
            ops = [ireg(0x40 | f["D"], sd), ireg(b[2], sa), ireg(b[3], sb)]
        if b[5] & 0x7f and name in ("iadd", "isub"):
            ops[-1] += ", lsl %d" % (b[5] & 0xf)
        if name == "imadd" and n == 8:
            ops.append(src(b[6]))
        if name == "icmpsel":
            cc = (b[4] >> 3) & 7
            ops = [ICMP_CC.get(cc, "cc%d" % cc)] + ops + [src(b[5]), src(b[6])]
        return n, name, ", ".join(ops), f
    if op in (0x20, 0x00, 0x0f, 0x48, 0x58, 0x09, 0x51) or (op & 0x7f == 0x01 and n == 4):
        r = a12_decode(bytes(b[:n]) + b"\0" * 8)     # byte-identical to the A12's
        if r and r[0] not in ("TODO", "<unknown>"):
            return n, r[0], r[1], f
    # 89 is st_tile with format bit 0 set, the tile reads are 79/f9
    # (docs/G10-TILE-STORES.md); 51/11/91 read a varying with perspective,
    # without, and flat; 71 is the end-of-tile store (docs/G10-ISA.md, notes
    # on the lengths table)
    known = {0x20: "jmp_exec_none", 0x00: "jmp_exec_any", 0x0f: "texture", 0x48: "wait_pix",
             0x58: "signal_pix", 0x09: "st_tile", 0x89: "st_tile", 0x79: "ld_tile",
             0xf9: "ld_tile", 0x51: "ldcf", 0x11: "ldcf_noperspective", 0x91: "ldcf_flat",
             0xc1: "discard", 0x71: "st_eot"}
    if op == 0x41 and n == 4 and b[1] == 0xfe:      # 41 fe RR 23: the depth output;
        return n, "depth_out", b[2:n].hex(" "), f   # 41 01 00 80 is not known (op41)
    if op & 0x3f == 0x21:
        # the A11's own texture instruction, not the A12's iter: 21 sample, 61
        # read, bit 7 for 3D and arrays (docs/G10-ISA.md "Textures")
        return n, "texture_read" if op & 0x40 else "texture_sample", b[1:n].hex(" "), f
    if op & 0x81 == 0x81 and n == 6:
        return n, "texture_load", b[1:n].hex(" "), f
    if op & 0x7f == 0x01:
        return n, "st_var", b[1:n].hex(" "), f
    if op in (0x20, 0x00) and n == 6:
        off = struct.unpack_from("<i", b, 2)[0]
        return n, known[op], "%+d" % off, f
    return n, known.get(op, "op%02x" % op), b[1:n].hex(" "), f


def disassemble(text, base=0, out=sys.stdout):
    p = 0
    while p < len(text):
        if text[p:p + 2] in (b"\0\0", b"\x08\x00"):
            q = p
            while text[q:q + 2] == text[p:p + 2]:
                q += 2
            if q - p > 2 or text[p] == 0:
                out.write("%6x: (%s x %d)\n" % (base + p, "zero" if text[p] == 0 else "trap",
                                               (q - p) // 2))
                p = q
                continue
        n, mn, ops, _ = decode(text[p:])
        out.write("%6x: %-24s %-18s %s\n" % (base + p, text[p:p + n].hex(" "), mn, ops))
        p += n


def check():
    import importlib.util
    import collections
    spec = importlib.util.spec_from_file_location("g10fields", os.path.join(HERE, "g10fields.py"))
    F = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(F)
    stats = collections.defaultdict(lambda: [0, 0])
    for name, path in G.kernels():
        try:
            a12 = F.a12_instructions(G.code(path, name, "g11p"))
            a11 = G.code(path, name, "g10p")
        except Exception:
            continue
        ours, p = [], 0
        while p < len(a11):
            if a11[p:p + 2] in (b"\0\0", b"\x08\x00"):
                p += 2
                continue
            n, mn, _, f = decode(a11[p:])
            ours.append((mn, f))
            p += n
        for cls, theirs in (("fadd32", "fadd32"), ("fmul32", "fmul32"), ("iadd", "iadd"),
                            ("isub", "isub"), ("imadd", "imadd"), ("get_sr", "get_sr"),
                            ("mov_imm", "mov_imm"), ("icmpsel", "icmpsel")):
            xs = [f for m, f in ours if m.split(".")[0] == cls]
            ys = [f for m, f in a12 if m and m.split(".")[0] == theirs]
            if len(xs) != 1 or len(ys) != 1:    # unambiguous pairs only
                continue
            x, y = xs[0], ys[0]
            for k in ("D", "A", "B", "SR"):
                if k in x and k in y:
                    stats[(cls, k)][0] += x[k] == (y[k] & 0x3f if k != "SR" else y[k])
                    stats[(cls, k)][1] += 1
    for (cls, k), (ok, total) in sorted(stats.items()):
        print("  %-10s %-3s %3d of %3d agree" % (cls, k, ok, total))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("file", nargs="?")
    ap.add_argument("offset", nargs="?", default="0")
    ap.add_argument("--hex")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    if args.check:
        check()
    elif args.hex:
        disassemble(bytes.fromhex(args.hex.replace(" ", "")))
    elif args.file:
        disassemble(open(args.file, "rb").read()[int(args.offset, 0):])
    else:
        ap.error("FILE, --hex or --check")


if __name__ == "__main__":
    main()
