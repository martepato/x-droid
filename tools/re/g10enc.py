#!/usr/bin/env python3
"""Reference encoder for the A11's (G10) ALU instructions, with a round trip.

    tools/re/g10enc.py            round trip over the corpus and ds.g10p

Instructions are described semantically (struct Ins: operation, destination,
sources with hint and size, modifiers, condition, ...) and encoded by
encode(); parse() turns A11 bytes into an Ins. The round trip parses every
instruction of the encodable classes from the corpus (tools/re/g10isa.py)
and Apple's driver kernels (ds.g10p), encodes it again and compares the
bytes: a class that comes back exact is fully specified, the others show the
bits still missing. The field layout is docs/G10-ISA.md's. This was the
template for the G10 packer in Mesa (src/xdroid/compiler/xd_pack.c in the
Mesa tree, docs/MESA-G10.md), which packs every instruction the driver
emits; this encoder covers the ALU classes only.
"""

import collections
import importlib.util
import os
import sys
from dataclasses import dataclass, field

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


@dataclass
class Src:
    value: int = 0          # register (16-bit half index) or immediate
    hint: int = 1           # 0 immediate, 1 register, 2 cache, 3 discard
    size: int = 32          # 16 / 32 / 64
    abs: bool = False
    neg: bool = False


@dataclass
class Ins:
    op: str                 # fadd, fmul, ffma, fcmpsel, fop, iadd, ...
    fp16: bool = False      # the fp16 class (x6) instead of fp32 (xa)
    d: int = 0              # destination half index
    dsize: int = 32
    dcache: bool = False
    srcs: list = field(default_factory=list)
    sat: bool = False
    sel: int = 0            # fp: compare selector / single-operand op; int: tt, cc, op
    shift: int = 0
    width: int = 0          # bfi/bfeil field width
    long: bool = False
    bsext: bool = False     # iadd/isub: B sign-extended (bit 44)
    xy32: bool = False      # icmpsel: the selected values X, Y are 32-bit (bit 32)
    dhi: int = 0            # compare-selects and long iadd/isub: the destination's two
                            # extra bits (half index bits 7:6, registers above r31)
    ext: int = 0            # other long integer forms: byte 7 bits 61:56 as they are
    szraw: int = -1         # bfi/bfeil/asr/imadd: byte 4's size flags as they are (their
                            # meaning per bit is not decoded yet); -1 = not used
    d32: bool = False       # header bit 8 for the integer classes that use it
    extra: int = 0          # bits not yet understood, carried along (should be 0)


FP_OPS = {"fmul": 0x4, "fadd": 0x8, "ffma": 0xc}
INT_OPS = {"iadd": 0x0, "isub": 0x4, "imadd": 0x8, "bitop": 0x7, "bfi": 0x2, "bfeil": 0x6,
           "asr": 0xe, "bitcount": 0x3, "icmpsel": 0x1}
SZ = {16: 0, 32: 1, 64: 2}


def src_byte(s):
    return (s.value & 0x3f) | (s.hint & 3) << 6


def imm_hi(s):
    """Bits 7:6 of an 8-bit immediate source (stored apart from its operand byte)."""
    return (s.value >> 6) & 3 if s.hint == 0 else 0


def hi2(s):
    """The two extra bits of an operand: an immediate's bits 7:6, or a register's
    half index bits 7:6 (registers above r31)."""
    return (s.value >> 6) & 3


def hdr(op_byte, d, dsize_bit, cache):
    return op_byte | dsize_bit << 8 | int(cache) << 9 | (d & 0x3f) << 10


def encode(i):
    """The A11 bytes of instruction i."""
    if i.op in ("fadd", "fmul", "ffma", "fcmpsel", "fop"):
        lo = 0x6 if i.fp16 else 0xa
        sel = FP_OPS.get(i.op, i.sel if i.op == "fcmpsel" else 0)
        w = hdr(sel << 4 | lo, i.d, int(i.dsize == 32), i.dcache)
        a = i.srcs[0]
        if i.op == "fop":                       # 4 bytes: A, then the operation
            v = w | src_byte(a) << 16 | int(a.size == 32) << 26 | (i.sel & 0xf) << 27
            return (v | i.extra).to_bytes(4, "little")
        b = i.srcs[1]
        v = w | src_byte(a) << 16 | src_byte(b) << 24
        v |= (int(a.abs) | int(a.neg) << 1 | int(a.size == 32) << 2 | int(b.abs) << 3 |
              int(b.neg) << 4 | int(b.size == 32) << 5) << 32
        if i.op != "fcmpsel":                   # compare-selects: bits 39:38 are Y's
            v |= int(i.sat) << 38
        if i.op in ("fadd", "fmul"):
            if b.hint == 0:
                v |= ((b.value >> 6) & 3) << 44     # 8-bit immediate's bits 7:6
            return (v | i.extra).to_bytes(6, "little")
        c = i.srcs[2]
        v |= src_byte(c) << 40
        if i.op == "ffma":
            v |= (int(c.abs) | int(c.neg) << 1 | int(c.size == 32) << 2) << 48
        else:
            # the operands' two extra bits: D 57:56, A 59:58, B 61:60, X 63:62, Y 39:38
            # (corrected 2026-11-23, docs/G10-ISA.md; as Mesa's xd_pack.c packs them)
            y = i.srcs[3]
            v |= src_byte(y) << 48 | hi2(y) << 38
            v |= i.dhi << 56 | hi2(a) << 58 | hi2(b) << 60 | hi2(c) << 62
        return (v | i.extra).to_bytes(8, "little")
    if i.op in INT_OPS:
        w = hdr(INT_OPS[i.op] << 4 | 0xe, i.d, 0, i.dcache)
        a, b = i.srcs[0], i.srcs[1]
        v = w | src_byte(a) << 16 | src_byte(b) << 24
        if i.op in ("iadd", "isub"):
            v |= (SZ[i.dsize] | SZ[a.size] << 2 | SZ[b.size] << 4) << 32
            v |= (i.shift & 0xf) << 40 | int(i.bsext) << 44
        elif i.op in ("bitop", "bitcount"):
            v |= (int(i.dsize == 32) | int(a.size == 32) << 1 | int(b.size == 32) << 2 |
                  (i.sel & 0xf) << 4) << 32
        elif i.op == "icmpsel":
            x, y = i.srcs[2], i.srcs[3]
            v |= int(i.dsize == 32) << 8            # 32-bit result, as in the fp header
            v |= (int(i.xy32) | int(a.size == 32) << 1 | int(b.size == 32) << 2 |
                  (i.sel & 7) << 3) << 32
            v |= src_byte(x) << 40 | src_byte(y) << 48
            # the operands' two extra bits, as in the fp compare-selects
            v |= hi2(y) << 38 | i.dhi << 56 | hi2(a) << 58 | hi2(b) << 60 | hi2(x) << 62
            return (v | i.extra).to_bytes(8, "little")
        elif i.op in ("bfi", "bfeil"):
            v |= (i.width & 0x1f) << 40
        if i.szraw >= 0:
            v |= (i.szraw & 0x3f) << 32
        v |= int(i.d32) << 8
        # B immediate bits 7:6 in the 6-byte bitop. The 6-byte iadd/isub has no
        # such bits (on the phone, 2026-11-23): bit 44 only sign-extends a register B
        if i.op == "bitop" and b.hint == 0 and not (i.long or len(i.srcs) > 2):
            v |= imm_hi(b) << 44
        if i.long or len(i.srcs) > 2:
            v |= 1 << 47
            if len(i.srcs) > 2:
                v |= src_byte(i.srcs[2]) << 48
            if i.op in ("iadd", "isub"):            # D 57:56, A 59:58, B 61:60
                v |= (i.dhi | hi2(a) << 2 | hi2(b) << 4) << 56
            else:
                v |= (i.ext & 0x3f) << 56
            return (v | i.extra).to_bytes(8, "little")
        return (v | i.extra).to_bytes(6, "little")
    raise ValueError("cannot encode %s" % i.op)


def src_from(byte, size=32, abs_=False, neg=False):
    return Src(byte & 0x3f, byte >> 6, size, abs_, neg)


def parse(b):
    """The Ins of the A11 instruction at b, or None for classes not encodable yet."""
    op, lo, sel = b[0], b[0] & 0xf, b[0] >> 4
    w = b[0] | b[1] << 8
    d, cache = (w >> 10) & 0x3f, bool(w & 0x200)
    if lo == 0xa or (lo == 0x6 and op != 0x26):
        fp16 = lo == 0x6
        dsize = 32 if w & 0x100 else 16
        if sel == 0:
            if b[3] & 0x83:                     # bits not understood: carry them
                pass
            i = Ins("fop", fp16, d, dsize, cache, [src_from(b[2], 32 if b[3] & 4 else 16)],
                    sel=(b[3] >> 3) & 0xf)
        else:
            m = b[4]
            a = src_from(b[2], 32 if m & 4 else 16, bool(m & 1), bool(m & 2))
            bb = src_from(b[3], 32 if m & 0x20 else 16, bool(m & 8), bool(m & 0x10))
            name = {0x4: "fmul", 0x8: "fadd", 0xc: "ffma"}.get(sel, "fcmpsel")
            i = Ins(name, fp16, d, dsize, cache, [a, bb],
                    sat=bool(m & 0x40) and name != "fcmpsel", sel=sel)
            if name in ("fadd", "fmul") and bb.hint == 0:
                bb.value |= ((b[5] >> 4) & 3) << 6
            if name == "ffma":
                i.srcs.append(src_from(b[5], 32 if b[6] & 4 else 16, bool(b[6] & 1),
                                       bool(b[6] & 2)))
            elif name == "fcmpsel":
                i.srcs += [src_from(b[5]), src_from(b[6])]
                i.dhi = b[7] & 3
                for s_, hi in ((a, b[7] >> 2), (bb, b[7] >> 4), (i.srcs[2], b[7] >> 6),
                               (i.srcs[3], m >> 6)):
                    s_.value |= (hi & 3) << 6
        enc = encode(i)
        i.extra = int.from_bytes(bytes(x ^ y for x, y in zip(b[:len(enc)], enc)), "little")
        return i
    if lo == 0xe and sel in INT_OPS.values() and not (op == 0x1e and not b[1] & 1):
        name = [k for k, v in INT_OPS.items() if v == sel][0]
        m = b[4]
        sizes = {0: 16, 1: 32, 2: 64, 3: 64}
        if name in ("iadd", "isub"):
            i = Ins(name, False, d, sizes[m & 3], cache,
                    [src_from(b[2], sizes[(m >> 2) & 3]), src_from(b[3], sizes[(m >> 4) & 3])],
                    shift=b[5] & 0xf, long=bool(b[5] & 0x80))
            i.bsext = bool(b[5] & 0x10)
            if i.long:
                i.dhi = b[7] & 3
                i.srcs[0].value |= ((b[7] >> 2) & 3) << 6
                i.srcs[1].value |= ((b[7] >> 4) & 3) << 6
        elif name in ("bitop", "bitcount", "icmpsel"):
            i = Ins(name, False, d, 32 if m & 1 else 16, cache,
                    [src_from(b[2], 32 if m & 2 else 16), src_from(b[3], 32 if m & 4 else 16)],
                    sel=(m >> 4) if name != "icmpsel" else (m >> 3) & 7)
            if name == "bitop" and i.srcs[1].hint == 0:
                i.srcs[1].value |= ((b[5] >> 4) & 3) << 6
            if name == "icmpsel":
                i.xy32 = bool(m & 1)
            if name == "icmpsel":
                i.dsize = 32 if b[1] & 1 else 16
                i.srcs += [src_from(b[5]), src_from(b[6])]
                i.dhi = b[7] & 3
                for s_, hi in ((i.srcs[0], b[7] >> 2), (i.srcs[1], b[7] >> 4),
                               (i.srcs[2], b[7] >> 6), (i.srcs[3], b[4] >> 6)):
                    s_.value |= (hi & 3) << 6
        else:
            i = Ins(name, False, d, 32, cache, [src_from(b[2]), src_from(b[3])],
                    width=b[5] & 0x1f if name in ("bfi", "bfeil") else 0,
                    long=bool(b[5] & 0x80))
            i.szraw = m & 0x3f
            i.d32 = bool(b[1] & 1)
            if b[5] & 0x80 and len(b) > 6:
                i.srcs.append(src_from(b[6]))
                i.ext = b[7] & 0x3f
        enc = encode(i)
        i.extra = int.from_bytes(bytes(x ^ y for x, y in zip(b[:len(enc)], enc)), "little")
        return i
    return None


def main():
    spec = importlib.util.spec_from_file_location("g10spec", os.path.join(HERE, "g10spec.py"))
    S = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(S)
    stats = collections.defaultdict(lambda: [0, 0, 0])
    for opb, v, n in S.instructions():
        b = v.to_bytes(n, "little")
        i = parse(b)
        if i is None:
            continue
        key = "%02x %s" % (opb, i.op)
        st = stats[key]
        st[1] += 1
        if i.extra == 0 and len(encode(i)) == n:
            st[0] += 1
        else:
            st[2] |= i.extra
    tot = sum(s[1] for s in stats.values())
    ok = sum(s[0] for s in stats.values())
    print("round trip: %d of %d instructions of encodable classes re-encode byte-exactly (%.1f %%)"
          % (ok, tot, 100.0 * ok / tot))
    for key, (good, count, resid) in sorted(stats.items(), key=lambda kv: -kv[1][1]):
        bits = [k for k in range(64) if resid >> k & 1]
        print("  %-16s %6d of %6d exact   bits still missing: %s" %
              (key, good, count, ",".join(map(str, bits)) or "-"))


if __name__ == "__main__":
    main()
