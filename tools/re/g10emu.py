#!/usr/bin/env python3
"""A small emulator for A11 (G10) GPU code, for testing x-droid's compiler.

    from g10emu import run_kernel
    out = run_kernel(code, buffers, threads, main_offset=0)

Executes the instructions whose semantics docs/G10-ISA.md establishes:
moves, immediates, special registers, integer and fp ALU, compare-selects,
converts, device loads and stores, waits, and control flow, where the
threads of a group run together under the execution-mask stack
(run_group). run_graphics runs vertex and fragment programs with varyings,
texture instructions (a model that derives each result from every field the
instruction passes) and tile stores and reads. Apple's compute kernels start with a preamble at
offset 0 (it fills uniform registers) and the main program at a 64-byte
boundary after it; run_kernel runs the preamble once, then the main program
for every thread. Kernel buffers are given as bytearrays; buffer i's address
is in uniform halves 4i..4i+3 (buffer 1 at u2_u3), as Apple's kernels and
x-droid's compiler expect. Raises Unsupported for anything else, so a test
never passes on an instruction the emulator does not know.
"""

import math
import random
import struct
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


class Unsupported(Exception):
    pass


BASE = 0x10_0000_0000          # buffer i lives at BASE * (i + 1)


def sin_pt_1(q):
    """sin_pt_1 (Asahi/applegpu's model): a quadrant angle in [0, 4) folded
    to [-1, 1] with the same sine: q, 2 - q, q - 4 by quadrant."""
    if q < 1:
        return q
    if q < 3:
        return 2.0 - q
    return q - 4.0


def sin_pt_2(f):
    """sin_pt_2: the sinc of a folded angle, sin(f * pi / 2) / f (pi / 2 at
    0), so sin_pt_2(f) * f is the sine."""
    return math.pi / 2 if f == 0 else math.sin(f * math.pi / 2) / f


def f32(u):
    return struct.unpack("<f", struct.pack("<I", u & 0xffffffff))[0]


def u32f(x):
    try:
        return struct.unpack("<I", struct.pack("<f", x))[0]
    except OverflowError:
        return 0x7f800000 if x > 0 else 0xff800000


def f16(u):
    return struct.unpack("<e", struct.pack("<H", u & 0xffff))[0]


def u16f(x):
    try:
        return struct.unpack("<H", struct.pack("<e", x))[0]
    except OverflowError:
        return 0x7c00 if x > 0 else 0xfc00


def fp8(v):
    e, m = (v >> 4) & 7, v & 0xf
    x = (m / 16.0) * 0.25 if e == 0 else (1 + m / 16.0) * 2.0 ** (e - 3)
    return -x if v & 0x80 else x


def sext(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


class Thread:
    def __init__(self, uniforms, mem, sr):
        self.r = [0] * 256            # registers in 16-bit halves
        self.u = uniforms             # shared uniform halves
        self.mem = mem
        self.sr = sr
        self.scratch = bytearray()      # thread-private scratch memory (spills)

    # register access in halves
    def get(self, half, bits):
        if bits == 16:
            return self.r[half]
        n = bits // 16
        v = 0
        for i in range(n):
            v |= self.r[half + i] << (16 * i)
        return v

    def put(self, half, bits, v):
        n = max(1, bits // 16)
        for i in range(n):
            self.r[half + i] = (v >> (16 * i)) & 0xffff

    def uget(self, half, bits):
        n = max(1, bits // 16)
        return sum(self.u[half + i] << (16 * i) for i in range(n))

    def src(self, byte, bits, imm_hi=0):
        """A one-byte source: hint 0 = 8-bit immediate. The two extra bits
        (imm_hi) are an immediate's bits 7:6, or for a register its half
        index bits 7:6 (registers above r31)."""
        if byte >> 6 == 0:
            return (byte & 0x3f) | imm_hi << 6
        return self.get((byte & 0x3f) | imm_hi << 6, bits)


def mem_load(t, addr, nbytes):
    for base, buf in t.mem:
        if base <= addr < base + len(buf):
            o = addr - base
            if o + nbytes > len(buf):
                raise IndexError("load past buffer end at %#x" % addr)
            return int.from_bytes(buf[o:o + nbytes], "little")
    raise IndexError("load from unmapped %#x" % addr)


def mem_store(t, addr, nbytes, v):
    for base, buf in t.mem:
        if base <= addr < base + len(buf):
            o = addr - base
            if o + nbytes > len(buf):
                raise IndexError("store past buffer end at %#x" % addr)
            buf[o:o + nbytes] = (v & ((1 << (8 * nbytes)) - 1)).to_bytes(nbytes, "little")
            return
    raise IndexError("store to unmapped %#x" % addr)


def fp_src(t, byte, is32, mods_abs, mods_neg, imm_hi=0, f16src=False):
    reg = (byte & 0x3f) | imm_hi << 6       # registers above r31: imm_hi
    if byte >> 6 == 0:
        x = fp8(reg)
    elif is32:
        x = f32(t.get(reg, 32))
    else:
        x = f16(t.get(reg, 16))
    if mods_abs:
        x = abs(x)
    if mods_neg:
        x = -x
    return x


def fp_dst(t, w0, x, sat, dext=0):
    if sat:
        x = 0.0 if x != x else min(max(x, 0.0), 1.0)
    d = (w0 >> 10) & 0x3f | dext << 6
    if w0 & 0x100:
        t.put(d, 32, u32f(x))
    else:
        t.put(d, 16, u16f(x))


# compare-select extension fields: operand -> (byte, shift)
# (searched over all assignments on Apple's register-heavy sel40/isel40: the
# only one matching the C reference; immediates' bits 7:6 sit there too)
CMPSEL_EXT = {"D": (7, 0), "A": (7, 2), "B": (7, 4), "X": (7, 6), "Y": (4, 6)}


# 8-byte integer forms with a third source (imad, bfi, bfeil): operand ->
# (byte, shift) of its 2 extension bits (registers above r31, immediates)
LONG3_EXT = {"D": (7, 0), "A": (7, 2), "B": (7, 4), "C": (7, 6)}


def long3_ext(b, op, n):
    if n != 8:
        return 0
    byte, sh = LONG3_EXT[op]
    return (b[byte] >> sh) & 3


def cmpsel_ext(b, op):
    byte, sh = CMPSEL_EXT[op]
    return (b[byte] >> sh) & 3


TEX_COORDS = {0: 1, 1: 2, 2: 3, 3: 3}               # 1D, 2D, 3D, cube


def texture(t, b, n):
    """Texture sample/read (docs/G10-ISA.md "Textures"). No real texture:
    each component is a value derived from what the instruction means
    (texture, sampler, dimension, coordinates and array layer, LOD kind and
    value, offset, compare reference, gather component), so two programs
    agree only if they pass the same things, however they encode them (a
    level from a uniform or from a register). The masked components come
    back packed from the destination."""
    import zlib
    dim, flag = b[1] & 3, b[0] >> 7
    d, res32 = b[1] >> 2, b[3] & 1
    creg = ((b[3] >> 1) & 0x1f) * 2
    icoord = bool(b[0] & 0x40)
    coords = tuple(t.get(creg + 2 * i, 32) for i in range(TEX_COORDS[dim]))
    layer = t.get(creg + 4, 16) if flag and dim == 1 else None   # 2D array
    mode = b[5] & 7
    if mode == 0:
        lod = ("auto",)
    elif mode == 2:                                 # level from a 16-bit uniform
        lod = ("level", t.u[b[6]] if n == 10 else 0)
    elif mode == 6:
        lod = ("level", t.get(b[6], 16))
    elif mode == 5:
        lod = ("bias", t.get(b[6], 16))
    elif mode == 4:                                 # gradients: dx, dy interleaved
        lod = ("grad", tuple(t.get(b[6] + 2 * i, 32) for i in range(2 * len(coords))))
    else:
        raise Unsupported("LOD mode %d" % mode)
    if lod[0] == "level" and lod[1] in (0, 0x8000):  # fp16 or integer zero
        lod = ("level", 0)
    offset = ref = None
    if n == 10:
        kind = b[9]
        x = b[8] & ~1                               # extra operand group
        if kind & 0x80:                             # compare reference first,
            ref = t.get(x, 32)                      # then the offset
            x += 2
        if kind & 0x40:
            offset = t.get(x, 16)
    gather = (b[4] >> 4) & 3 if b[4] & 0x40 else None
    key = (b[2] & 0xf, b[2] >> 4, dim, flag, icoord, coords, layer, lod, offset, ref, gather)
    k = 0
    for c in range(4):
        if b[4] >> c & 1:
            v = (zlib.crc32(repr((key, c)).encode()) % 1021) / 1024.0
            if res32:
                t.put(d + 2 * k, 32, u32f(v))
            else:
                t.put(d + k, 16, u16f(v))
            k += 1


def step(t, b, g10_len):
    """Execute the instruction at b; returns its length, or 0 to stop."""
    n = g10_len(b)
    if not n:
        raise Unsupported("unknown instruction %s" % b[:8].hex(" "))
    op, lo, sel = b[0], b[0] & 0xf, b[0] >> 4
    w0 = b[0] | b[1] << 8
    v = int.from_bytes(b[:n], "little")

    if op == 0x08:
        return 0                                    # stop / trap
    if op in (0x38, 0x0d):
        return n                                    # wait, barrier

    # graphics I/O (docs/G10-ISA.md "Graphics I/O")
    if op & 0x7f == 0x01:                           # vertex output
        bits = 32 if w0 & 0x100 else 16             # byte 3: register bits 7:6
        t.out[(b[2] & 0x3f) | (b[3] & 4) << 4] = \
            t.get((w0 >> 10) & 0x3f | (b[3] & 3) << 6, bits)  # and slot bit 6
        return n
    if op in (0x51, 0x11, 0x91):                    # varying -> registers (51
                                                    # perspective, 11 linear, 91 flat)
        d, cnt, slot = (w0 >> 10) & 0x3f, (b[2] >> 6) or 4, b[2] & 0x3f
        if n == 8:                                  # long form, byte 7: register
            d |= (b[7] & 3) << 6                    # bits 7:6, slot bit 6 (Apple's
            slot |= (b[7] & 4) << 4                 # 20 vec4 varyings)
        if op == 0x91:                              # flat: three 32-bit registers
            t.put(d, 32, 0)                         # from the destination, the
            t.put(d + 2, 32, 0)                     # value in the third (the
            d += 4                                  # first two zero: GPU, 2026-11-23)
        for i in range(cnt):
            v = t.vary[slot + i]                    # fp32 bits
            if w0 & 0x200:
                t.put(d + 2 * i, 32, v)
            else:
                t.put(d + i, 16, u16f(f32(v)))
        return n
    if op & 0x3f == 0x21:                           # texture sample (21) / read (61)
        texture(t, b, n)
        return n
    if op == 0x48 or op == 0x58:                    # wait_pix, 58 (after discard)
        return n
    if op == 0x41 and b[1] == 0xfe and b[3] == 0x23:  # depth output ([[depth(any)]]):
        t.depth = t.get(b[2] >> 2, 32)              # the float's register as a
        return n                                    # header's destination
    if op == 0xc1 and b[2] == 0x02 and b[3] == 0x20:  # Apple's discard before a depth
        if t.get(b[1] >> 2, 16):                    # output (c1 20 02 20): a
            t.keep = 0                              # nonzero flag drops the pixel
        return n                                    # (Apple's flag, read so)
    if op == 0xc1:                                  # discard: keep flag (fs_discard
        if b[1] != 0xfe or b[3] != 0x23:            # c1 fe 00 23, flag in r0l)
            raise Unsupported("c1 form %s" % b[:4].hex(" "))
        t.keep = int(t.get(b[2] >> 2, 16) != 0)     # register as a header's dst
        return n
    if op & 0x7f in (0x09, 0x79):                   # tile store 09/89, read 79/f9
        # docs/G10-TILE-STORES.md section 6: format F, byte offset, 32-bit
        # registers or halves, components packed from the register
        F = (op >> 7) | (b[1] & 3) << 1 | (b[6] & 1) << 3
        off = (b[2] >> 4) | (b[4] & 3) << 4
        is32 = bool(b[6] & 2)
        r, mask = (w0 >> 10) & 0x3f, b[6] >> 4
        bits = 32 if is32 else 16
        k = 0
        vals = []
        for c in range(4):
            if mask >> c & 1:
                if op & 0x70 == 0x70:               # read: the tile's (made-up) contents
                    t.put(r + (2 if is32 else 1) * k, bits, tile_value(t.sr.get(80, 0), off, c, bits))
                else:
                    vals.append(t.get(r + (2 if is32 else 1) * k, bits))
                k += 1
        if op & 0x70 != 0x70:
            t.tile, t.tile_bits = vals, bits        # the last store (one attachment)
            if not hasattr(t, "tiles"):
                t.tiles = {}
            t.tiles[off] = (F, bits, mask, vals)    # every attachment's
        return n
    if op & 0x1f == 0x02 or op & 0x3f == 0x12:      # x2 class
        d = b[1] & 0x7f
        bits = 32 if op & 0x40 else 16
        if op & 0x20:                               # get_sr
            sr = (b[2] & 0x3f) | ((b[3] >> 2) & 1) << 6
            if sr not in t.sr:
                raise Unsupported("sr%d" % sr)
            t.put(d, bits, t.sr[sr])
        elif op & 0x10:                             # immediate
            imm = int.from_bytes(b[2:n], "little")
            t.put(d, bits, imm)
        elif b[3] & 0x10:                           # register -> uniform
            # byte 3 bits 3:2: the source's half index bits 7:6
            val = t.get((b[2] & 0x3f) | ((b[3] >> 2) & 3) << 6, bits)
            for i in range(max(1, bits // 16)):
                t.u[d + i] = (val >> (16 * i)) & 0xffff
        else:                                       # mov from a uniform
            s = b[2]
            if s >> 6 != 0:
                # not a register copy on the GPU (phone, 2026-11-23); Apple's
                # code never has it
                raise Unsupported("x2 move from a register %s" % b[:4].hex(" "))
            # byte 3 bits 3:2: the uniform's half index bits 7:6 (buffers past
            # the 16th: c2 00 00 04 = u64)
            t.put(d, bits, t.uget((s & 0x3f) | ((b[3] >> 2) & 3) << 6, bits))
        return n

    if op & 0x7f in (0x05, 0x45):                   # device load / store
        if (v >> 24) & 1 == 0:
            raise Unsupported("register index")
        F = ((v >> 7) & 7) | ((v >> 48) & 1) << 3
        if F not in (0, 1, 2):
            raise Unsupported("format %d" % F)
        size = {0: 1, 1: 2, 2: 4}[F]
        R = ((v >> 10) & 0x3f) | ((v >> 40) & 3) << 6
        A = ((v >> 16) & 0xf) | ((v >> 36) & 0xf) << 4
        O = ((v >> 20) & 0xf) | ((v >> 32) & 0xf) << 4 | ((v >> 56) & 0xff) << 8
        shift = (v >> 42) & 3
        mask = (v >> 52) & 0xf
        scratch = (v >> 28) & 1                     # thread-private scratch (spills)
        base = 0 if scratch else t.uget(A, 64) if (v >> 27) & 1 else t.get(A, 64)
        addr = base + (O * size << shift)
        rbits = 32 if (v >> 49) & 1 else 16
        step_h = rbits // 16
        k = 0
        for c in range(4):
            if not mask >> c & 1:
                continue
            a = addr + c * size
            if scratch:
                buf = t.scratch
                if a + size > len(buf):
                    buf.extend(bytes(a + size - len(buf)))
                if op & 0x7f == 0x45:
                    buf[a:a + size] = (t.get(R + k * step_h, rbits) & ((1 << (8 * size)) - 1)).to_bytes(size, "little")
                else:
                    t.put(R + k * step_h, rbits, int.from_bytes(buf[a:a + size], "little"))
            elif op & 0x7f == 0x45:
                mem_store(t, a, size, t.get(R + k * step_h, rbits))
            else:
                val = mem_load(t, a, size)
                t.put(R + k * step_h, rbits, val)
            k += 1
        return n

    if lo in (0xa, 0x6) and op != 0x26:             # fp ALU
        m = b[4] if n > 4 else 0
        if sel == 0 and n == 4:                     # single operand
            fop = (b[3] >> 3) & 0xf
            x = fp_src(t, b[2], bool(b[3] & 4), False, False)
            try:
                y = {0x0: math.floor, 0x8: lambda a: 1.0 / a, 0x9: lambda a: 1.0 / math.sqrt(a),
                     0xc: math.log2, 0xd: lambda a: 2.0 ** a,
                     0xa: sin_pt_1, 0xe: sin_pt_2}[fop](x)
            except KeyError:
                raise Unsupported("fop %x" % fop)
            except (ValueError, ZeroDivisionError):
                y = float("nan") if fop in (0x9, 0xc) else float("inf")
            fp_dst(t, w0, y, False)
            return n
        hi = (b[5] >> 4) & 3 if n == 6 else 0
        cmpsel = bool(sel & 1)
        # registers above r31: 2 extension bits per operand, where the
        # immediates keep their bits 7:6 (6 bytes: byte 5 = D 1:0, A 3:2,
        # B 5:4; fmadd: byte 7 = D, A, B, C) - Apple's code above r31
        # compare-selects (8 bytes): byte 7 = X 1:0, A 3:2, Y 5:4, D 7:6
        ext = b[5] if n == 6 else b[7] if sel == 0xc else 0
        dext = cmpsel_ext(b, "D") if cmpsel and n == 8 else ext & 3
        aext = cmpsel_ext(b, "A") if cmpsel and n == 8 else (ext >> 2) & 3
        a = fp_src(t, b[2], bool(m & 4), m & 1, m & 2, imm_hi=aext)
        bhi = hi if n == 6 else (b[7] >> 4) & 3 if sel == 0xc else cmpsel_ext(b, "B") if cmpsel else 0
        bb = fp_src(t, b[3], bool(m & 0x20), m & 8, m & 0x10, imm_hi=bhi)
        if sel == 0x8:
            y = a + bb
        elif sel == 0x4:
            y = a * bb
        elif sel == 0xc:
            c = fp_src(t, b[5], bool(b[6] & 4), b[6] & 1, b[6] & 2, imm_hi=b[7] >> 6)
            y = a * bb + c
        elif sel & 1:                                # compare-select
            cc = sel >> 1
            x = fp_src(t, b[5], bool(w0 & 0x100), 0, 0, imm_hi=cmpsel_ext(b, "X"))
            yy = fp_src(t, b[6], bool(w0 & 0x100), 0, 0, imm_hi=cmpsel_ext(b, "Y"))
            cond = {0: a == bb, 1: a < bb, 2: a > bb, 5: a >= bb, 6: a <= bb,
                    3: a < bb, 7: a > bb}.get(cc)
            if cond is None:
                raise Unsupported("fcmp cc %d" % cc)
            y = x if cond else yy
        else:
            raise Unsupported("fp op %x" % sel)
        fp_dst(t, w0, y, bool(m & 0x40) and not cmpsel, dext=dext)
        return n

    if op in (0x0e, 0x4e):                          # iadd / isub
        m = b[4]
        sz = lambda k: {0: 16, 1: 32, 2: 64}.get((m >> k) & 3, 64)
        dbits, abits, bbits = sz(0), sz(2), sz(4)
        long_ = bool(b[5] & 0x80)
        a = t.src(b[2], abits, imm_hi=(b[7] >> 2) & 3 if long_ and n == 8 else 0)
        bsigned = bool(b[5] & 0x10) and b[3] >> 6 != 0 and not long_
        # immediate bits 7:6: only the long form has them (61:60); in the
        # short form bit 44 sign-extends a register B, and the GPU reads a
        # short-form immediate 64 (bit 44 set) as 0 (phone, 2026-11-23)
        bv = t.src(b[3], bbits, imm_hi=(b[7] >> 4) & 3 if long_ else 0)
        if b[2] >> 6 != 0 and abits < dbits:
            a &= (1 << abits) - 1
        if bsigned:
            bv = sext(bv, bbits)
        bv <<= b[5] & 0xf
        res = a - bv if op == 0x4e else a + bv
        # long form: byte 7 = D 1:0, A 3:2, B 5:4 (registers above r31)
        dext = b[7] & 3 if long_ and n == 8 else 0
        t.put((w0 >> 10) & 0x3f | dext << 6, dbits, res & ((1 << dbits) - 1))
        return n

    if op == 0x8e:                                  # imad
        # byte 4 = sizes: D bits 1:0 (1 32-bit, 2 64-bit), A 32-bit bit 2, B
        # bit 3, C bits 5:4 (0 none, 1 32-bit, 2 64-bit): Apple's vertex
        # address r4_r5 = r5 * #24 + r0_r1 is 8e 20 ca 18 26 80 c0 00
        m = b[4]
        dbits = {1: 32, 2: 64}.get(m & 3, 16)
        abits, bbits = (32 if m & 4 else 16), (32 if m & 8 else 16)
        cbits = {1: 32, 2: 64}.get((m >> 4) & 3, 0)
        if m & 3 == 1 and not m & 0x30 and (m >> 2) & 3 == 3:
            abits = bbits = 32                      # 0d / 1d: the 32-bit forms
        a = t.src(b[2], abits, imm_hi=long3_ext(b, "A", n))
        bv = t.src(b[3], bbits, imm_hi=long3_ext(b, "B", n))
        c = t.src(b[6], cbits or dbits, imm_hi=long3_ext(b, "C", n)) \
            if n == 8 and b[5] & 0x80 and (cbits or m & 0x10) else 0
        t.put((w0 >> 10) & 0x3f | long3_ext(b, "D", n) << 6, dbits,
              (a * bv + c) & ((1 << dbits) - 1))
        return n

    if op in (0x2e, 0x6e):                          # bfi, bfeil
        m = b[4]
        dbits = 32 if m & 1 else 16
        a = t.src(b[2], 32 if m & 2 else 16, imm_hi=long3_ext(b, "A", n))
        bv = t.src(b[3], 32 if m & 4 else 16, imm_hi=long3_ext(b, "B", n))
        sh = t.src(b[6], 32 if m & 8 else 16, imm_hi=long3_ext(b, "C", n)) & 0x1f if n == 8 else 0
        w = b[5] & 0x1f
        full = (1 << dbits) - 1
        mask = full if w == 0 else (1 << w) - 1
        if op == 0x2e:
            res = (a & ~(mask << sh)) | ((bv & mask) << sh)
        else:
            res = (a & ~mask) | ((bv >> sh) & mask)
        t.put((w0 >> 10) & 0x3f | long3_ext(b, "D", n) << 6, dbits, res & full)
        return n

    if op == 0xee:                                  # asr
        m = b[4]
        dbits = 32 if m & 1 else 16
        abits = 32 if m & 2 else 16
        a = sext(t.src(b[2], abits), abits)
        sh = min(t.src(b[3], 32 if m & 4 else 16), abits - 1)
        t.put((w0 >> 10) & 0x3f, dbits, (a >> sh) & ((1 << dbits) - 1))
        return n

    if op == 0x7e:                                  # bitop
        m = b[4]
        dbits = 32 if m & 1 else 16
        # byte 5: D 1:0, A 3:2, B 5:4 (registers above r31 / B's bits 7:6)
        a = t.src(b[2], 32 if m & 2 else 16, imm_hi=(b[5] >> 2) & 3)
        bv = t.src(b[3], 32 if m & 4 else 16, imm_hi=(b[5] >> 4) & 3)
        tt = m >> 4
        res = 0
        for i in range(dbits):
            idx = ((a >> i) & 1) | ((bv >> i) & 1) << 1
            res |= ((tt >> idx) & 1) << i
        t.put((w0 >> 10) & 0x3f | (b[5] & 3) << 6, dbits, res)
        return n

    if op == 0x1e and b[1] & 1:                     # icmpsel
        m = b[4]
        abits = 32 if m & 2 else 16
        bbits = 32 if m & 4 else 16
        xybits = 32 if m & 1 else 16
        # byte 7 = X 1:0, A 3:2, Y 5:4, D 7:6; B's in byte 4 bits 7:6
        a = t.src(b[2], abits, imm_hi=cmpsel_ext(b, "A"))
        bv = t.src(b[3], bbits, imm_hi=cmpsel_ext(b, "B"))
        x = t.src(b[5], xybits, imm_hi=cmpsel_ext(b, "X"))
        y = t.src(b[6], xybits, imm_hi=cmpsel_ext(b, "Y"))
        cc = (m >> 3) & 7
        sa, sb = sext(a, abits), sext(bv, bbits)
        cond = {0: a == bv, 1: a < bv, 2: a > bv, 4: sa == sb, 5: sa < sb,
                6: sa > sb}.get(cc)
        if cond is None:
            raise Unsupported("icmp cc %d" % cc)
        t.put((w0 >> 10) & 0x3f | cmpsel_ext(b, "D") << 6, 32 if w0 & 0x100 else 16,
              x if cond else y)
        return n

    if op == 0xbe:                                  # convert
        mode = b[2] & 0xf
        # the source (byte 3) keeps its bits 7:6 in 45:44, D in 41:40, as
        # the other 6-byte forms (Apple's cvt40: be 02 0b d8 61 10)
        sh = (b[3] & 0x3f) | ((b[5] >> 4) & 3) << 6
        d = (w0 >> 10) & 0x3f | (b[5] & 3) << 6
        if mode in (8, 9):
            x = f32(t.get(sh, 32))
            if x != x:
                r = 0
            else:
                r = int(x) if mode == 9 else max(0, int(x))
                lim = (1 << 31) if mode == 9 else (1 << 32)
                r = max(-lim if mode == 9 else 0, min(r, lim - 1))
            t.put(d, 32, r & 0xffffffff)
        elif mode == 4:                             # float -> 16-bit unsigned (an
            x = f32(t.get(sh, 32))                  # array layer, Apple's only use)
            r = 0 if x != x else max(0, min(int(x), 0xffff))
            t.put(d, 16, r)
        elif mode in (0xa, 0xb):
            val = t.src(b[3], 32, imm_hi=(b[5] >> 4) & 3)
            x = float(sext(val, 32) if mode == 0xb else val)
            fp_dst(t, w0 | (0x100 if b[4] & 1 else 0), x, False, dext=b[5] & 3)
        else:
            raise Unsupported("convert mode %d" % mode)
        return n

    raise Unsupported("instruction %s" % b[:n].hex(" "))


SIMD = 32
ICMP = {0: lambda a, b, sa, sb: a == b, 1: lambda a, b, sa, sb: a < b,
        2: lambda a, b, sa, sb: a > b, 4: lambda a, b, sa, sb: sa == sb,
        5: lambda a, b, sa, sb: sa < sb, 6: lambda a, b, sa, sb: sa > sb}
FCMP = {0: lambda a, b: a == b, 1: lambda a, b: a < b, 2: lambda a, b: a > b}


def mask_update(kind, v, n, cond):
    """The M1's execution-mask stack semantics (applegpu), per thread:
    v = the thread's r0 (32 bits), cond() its condition (evaluated only if needed)."""
    if kind == "pop":
        return max(0, v - n)
    if kind == "if":
        if v != 0:
            return v + n
        return v if cond() else 1
    if kind == "else":
        if v == 0:
            return n
        if v == 1:
            return 0 if cond() else 1
        return v
    if kind == "while":
        if v < n:
            return 0 if cond() else n
        return v
    raise Unsupported(kind)


def mask_instruction(b):
    """(kind, n, cond(thread)) of an execution-mask instruction, or None.
    Integer (1e with header bit 8 clear: if; 9e while; de pop): A byte 2, B
    byte 3, byte 4 = sizes (A 32-bit 1, B 2) | condition << 3 | n << 6,
    header bit 10 inverts. fp (xa fp32 / x6 fp16, selector (cc << 2) | 2:
    eq 0, lt 1, gt 2): byte 4 = A/B modifiers | operation << 6 (if 0, else
    1, while 2), byte 5 = B's immediate bits 7:6 << 4 | n << 6, header
    bits 8 and 10 both invert. Bit 9 is a cache hint."""
    op, lo = b[0], b[0] & 0xf
    if (op == 0x1e and not b[1] & 1) or op in (0x9e, 0xde):
        if b[1] & ~0x06 or b[5]:
            raise Unsupported("integer mask form %s" % b[:6].hex(" "))
        kind = {0x1e: "if", 0x9e: "while", 0xde: "pop"}[op]
        m = b[4]
        n, cc, inv = m >> 6, (m >> 3) & 7, bool(b[1] & 4)
        if cc not in ICMP:
            raise Unsupported("icmp cc %d" % cc)
        abits, bbits = (32 if m & 2 else 16), (32 if m & 4 else 16)

        def cond(t):
            a, bv = t.src(b[2], abits), t.src(b[3], bbits)
            return ICMP[cc](a, bv, sext(a, abits), sext(bv, bbits)) != inv
        return kind, n, cond
    if lo in (0xa, 0x6) and (op >> 4) & 3 == 2:
        if b[1] & ~0x07 or b[5] & 0xf:
            raise Unsupported("fp mask form %s" % b[:6].hex(" "))
        m = b[4]
        cc, n, kind = op >> 6, b[5] >> 6, m >> 6
        if cc not in FCMP or kind == 3:
            raise Unsupported("fp mask %s" % b[:6].hex(" "))
        kind = ("if", "else", "while")[kind]
        inv = bool(b[1] & 1) != bool(b[1] & 4)
        bhi = (b[5] >> 4) & 3

        def cond(t):
            a = fp_src(t, b[2], bool(m & 4), m & 1, m & 2)
            bv = fp_src(t, b[3], bool(m & 0x20), m & 8, m & 0x10, imm_hi=bhi)
            return FCMP[cc](a, bv) != inv
        return kind, n, cond
    return None


def run_group(threads, code, start, g10_len, limit=1000000):
    """Run a SIMD group in lockstep: ALU and memory instructions for the
    active threads, execution-mask instructions and jumps for the group.
    All threads start active (r0 is not the mask until a mask instruction
    sets it)."""
    exec_ = [True] * len(threads)
    p = start
    for _ in range(limit):
        b = code[p:]
        if not b:
            raise IndexError("ran off the end of the program")
        op = b[0]
        if op == 0x08 and b[1] == 0x00:              # between the vertex outputs
            p += 2                                  # before slots 32 and 64 (Apple's)
            continue
        if op == 0x08:
            if b[1] != 0x01:
                raise Unsupported("trap")
            if not all(exec_):
                # on the GPU such a job never completes (phone, 2026-11-23)
                raise RuntimeError("stop with threads switched off")
            return
        if op == 0x20 or (op == 0x00 and b[1] == 0xc0):     # jmp_exec_none / any
            off = int.from_bytes(b[2:6], "little", signed=True)
            taken = any(exec_) if op == 0x00 else not any(exec_)
            p = p + off if taken else p + 6
            continue
        mi = mask_instruction(b)
        if mi:
            kind, n, cond = mi
            for i, t in enumerate(threads):
                # the counter is all of r0: with r0l zeroed and junk in r0h
                # the GPU leaves the threads off and the job never ends
                # (phone, 2026-11-23); Apple's code zeroes r0 as 32 bits
                v = mask_update(kind, t.r[0] | t.r[1] << 16, n, lambda: cond(t))
                t.r[0], t.r[1] = v & 0xffff, (v >> 16) & 0xffff
                exec_[i] = v == 0
            p += 6
            continue
        k = g10_len(b)
        for i, t in enumerate(threads):
            if exec_[i]:
                k = step(t, b, g10_len)
                if k == 0:
                    raise Unsupported("stop inside the group")
        p += k
    raise RuntimeError("instruction limit")


def run_program(t, code, start, g10_len, limit=100000):
    run_group([t], code, start, g10_len, limit)


def main_offset(code, g10_len):
    """Apple's kernels: the main program at the first 64-byte boundary after
    the preamble's stop (padding is trap). 0 if there is no padding."""
    p = 0
    while p < len(code):
        if code[p:p + 2] == b"\x08\x01":
            q = p + 2
            while code[q:q + 2] == b"\x08\x00":
                q += 2
            if q % 64 == 0 and q < len(code):
                return q
            return 0
        k = g10_len(code[p:])
        if not k:
            return 0
        p += k
    return 0


def tile_value(tid, off, comp, bits):
    """What a tile read returns in the emulator: a small value in [0, 1),
    the same for every program (fp32 or fp16 bits; as integers small
    positive numbers)"""
    v = ((tid * 7 + off * 3 + comp * 5) % 16) / 16.0
    return u32f(v) if bits == 32 else u16f(v)


def run_graphics(code, buffers, threads, g10_len, vary=None, fragz=None, udata=None):
    """Run a vertex program (vary None: thread i is vertex i, vertex_id in
    r5, instance_id 0 in r6, base instance u4 = 0) or a fragment program
    (vary[i]: {slot: fp32 bits} for thread i, fragz[i] its z, pixel x = i in
    sr80, y = 0 in sr81; z is a varying slot like the others). Buffer i's address in uniforms 4i..4i+3 as for
    kernels; udata (half offset, bytes): data preloaded into uniforms (a
    small constant buffer, as Apple's pipelines expect it). Returns the
    threads: t.out {slot: value} (vertex), t.tile and t.tile_bits
    (fragment)."""
    uniforms = [0] * 512
    mem = []
    for i, buf in enumerate(buffers):
        addr = BASE * (i + 1)
        mem.append((addr, buf))
        for h in range(4):
            uniforms[4 * i + h] = (addr >> (16 * h)) & 0xffff
    for off, data in ([udata] if udata and isinstance(udata[0], int) else udata or []):
        for k in range(0, len(data), 2):
            uniforms[off + k // 2] = int.from_bytes(data[k:k + 2], "little")
    start = main_offset(code, g10_len)
    if start:
        run_program(Thread(uniforms, mem, {}), code, 0, g10_len)
    rng = random.Random(1)
    done = []
    for g in range(0, threads, SIMD):
        group = []
        for tid in range(g, min(g + SIMD, threads)):
            sr = {80: tid, 81: 0, 48: tid % SIMD, 0: tid // SIMD}
            t = Thread(uniforms, mem, sr)
            t.r = [rng.getrandbits(16) for _ in range(256)]
            t.out, t.tile, t.tile_bits, t.keep, t.depth = {}, None, 0, 1, None
            if vary is None:
                t.put(10, 32, tid)                  # r5 = vertex_id
                t.put(12, 32, 0)                    # r6 = instance_id
            else:
                t.vary = vary[tid]
                t.fragz = fragz[tid] if fragz else 0
            group.append(t)
        run_group(group, code, start, g10_len)
        done += group
    return done


def run_kernel(code, buffers, threads, g10_len, preamble=None):
    """Run code for threads 0..threads-1. buffers: list of bytearrays
    (modified in place). preamble: True/False, or None to detect Apple's."""
    uniforms = [0] * 512
    mem = []
    for i, buf in enumerate(buffers):
        addr = BASE * (i + 1)
        mem.append((addr, buf))
        for h in range(4):
            uniforms[4 * i + h] = (addr >> (16 * h)) & 0xffff
    start = main_offset(code, g10_len) if preamble is None else (main_offset(code, g10_len) if preamble else 0)
    if start:
        run_program(Thread(uniforms, mem, {}), code, 0, g10_len)
    rng = random.Random(1)
    for g in range(0, threads, SIMD):
        group = []
        for tid in range(g, min(g + SIMD, threads)):
            sr = {80: tid, 81: 0, 82: 0, 48: tid % SIMD, 0: tid // SIMD}
            t = Thread(uniforms, mem, sr)
            # registers start with junk: reading one before writing it fails
            t.r = [rng.getrandbits(16) for _ in range(256)]
            group.append(t)
        run_group(group, code, start, g10_len)
