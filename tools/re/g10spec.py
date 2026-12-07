#!/usr/bin/env python3
"""How complete is the A11 (G10) field specification?

    tools/re/g10spec.py

The named fields of each instruction class (FIELDS, from docs/G10-ISA.md)
against all A11 code we have: the corpus (tools/re/g10isa.py) and Apple's
precompiled driver kernels (ds.g10p). For each class: how many instructions,
which bits vary across them, and which varying bits no named field covers
yet (the work that is left). Bit 0 is the first byte's lowest bit.
"""

import collections
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
spec = importlib.util.spec_from_file_location("g10isa", os.path.join(HERE, "g10isa.py"))
G = importlib.util.module_from_spec(spec)
spec.loader.exec_module(G)
import ds  # noqa: E402

# class key -> {field: (low bit, high bit)}; the class key is the opcode
# byte (the operation selector is part of it).
ALU_HDR = {"opcode": (0, 7), "dsize": (8, 8), "cache": (9, 9), "D": (10, 15)}
SRC_AB = {"A": (16, 21), "At": (22, 23), "B": (24, 29), "Bt": (30, 31)}
FP_MODS = {"Aabs": (32, 32), "Aneg": (33, 33), "A32": (34, 34), "Babs": (35, 35),
           "Bneg": (36, 36), "B32": (37, 37), "sat": (38, 38)}
INT_SIZES = {"Dsz": (32, 33), "Asz": (34, 35), "Bsz": (36, 37)}
FIELDS = {}
for op in (0x4a, 0x8a, 0x46, 0x86):
    FIELDS[op] = dict(ALU_HDR, **SRC_AB, **FP_MODS, immhi=(44, 45))
for op in (0xca, 0xc6):
    FIELDS[op] = dict(ALU_HDR, **SRC_AB, **FP_MODS, C=(40, 45), Ct=(46, 47), Cabs=(48, 48),
                      Cneg=(49, 49), C32=(50, 50))
for sel in (0x1, 0x3, 0x5, 0x7, 0xb, 0xd, 0xf):
    for lo in (0xa, 0x6):
        FIELDS[sel << 4 | lo] = dict(ALU_HDR, **SRC_AB, **FP_MODS, X=(40, 45), Xt=(46, 47),
                                     Y=(48, 53), Yt=(54, 55))
FIELDS[0x0a] = dict(ALU_HDR, A=(16, 21), At=(22, 23), A32=(26, 26), fop=(27, 30))
for op in (0x0e, 0x4e):
    FIELDS[op] = dict(ALU_HDR, **SRC_AB, **INT_SIZES, shift=(40, 43), long=(47, 47))
FIELDS[0x8e] = dict(ALU_HDR, **SRC_AB, sizes=(32, 37), long=(47, 47), C=(48, 53), Ct=(54, 55))
FIELDS[0x7e] = dict(ALU_HDR, **SRC_AB, sizes=(32, 34), tt=(36, 39))
FIELDS[0x3e] = dict(ALU_HDR, **SRC_AB, sizes=(32, 34), op=(36, 39))
FIELDS[0x1e] = dict(ALU_HDR, **SRC_AB, sizes=(32, 34), cc=(35, 37), X=(40, 45), Xt=(46, 47),
                    Y=(48, 53), Yt=(54, 55))
FIELDS[0xbe] = dict(ALU_HDR, mode=(16, 19), B=(24, 29), Bt=(30, 31), rte=(38, 38))
X2 = {"opcode": (0, 7), "D": (8, 13)}
for op in (0x62, 0xe2, 0xa2, 0x22):
    FIELDS[op] = dict(X2, SR=(16, 21), SRhi=(26, 26))
for op in (0x12, 0x92):
    FIELDS[op] = dict(X2, imm=(16, 31))
for op in (0x52, 0xd2):
    FIELDS[op] = dict(X2, imm=(16, 47))
for op in (0x02, 0x42, 0xc2, 0x82):
    FIELDS[op] = dict(X2, S=(16, 21), St=(22, 23), to_uniform=(28, 28))
FIELDS[0x38] = {"opcode": (0, 7), "i": (8, 15)}
for op in (0x2e, 0x6e):         # bfi, bfeil: m = field width, C = shift (imadd's slot)
    FIELDS[op] = dict(ALU_HDR, **SRC_AB, sizes=(32, 37), m=(40, 44), long=(47, 47), C=(48, 53),
                      Ct=(54, 55))
FIELDS[0xee] = dict(ALU_HDR, **SRC_AB, sizes=(32, 37))
FIELDS[0xde] = {"opcode": (0, 7), "cache": (9, 9), "n": (38, 39)}
FIELDS[0x9e] = dict(ALU_HDR, **SRC_AB, sizes=(32, 34), cc=(35, 37), n=(38, 39))

# Byte-identical to the A12's encoding (applegpu's fields apply), and the
# memory instructions (the A12's but bit 44).
A12_SAME = {0x20, 0x00, 0x0f, 0x8f, 0x09, 0x48, 0x58, 0x51, 0x01, 0x81, 0x83, 0x87}
MEMORY = {0x05, 0x45, 0x85, 0x15, 0xc5}
# The A11's own encodings whose fields are written down in the docs but not
# in FIELDS: the texture sample and read (docs/G10-ISA.md "Textures"; first
# taken for the A12's iter), st_tile with format bit 0 set
# (docs/G10-TILE-STORES.md; first taken for a tile load), the end-of-tile
# store (docs/G10-ISA.md, notes on the lengths table) and push_exec
# (docs/G10-ISA.md "Control flow").
IN_DOCS = {0x21, 0x61, 0xa1, 0x89, 0x71, 0x26}


def instructions():
    """(opcode byte, int value, length) of every A11 instruction we have."""
    texts = []
    for name, path in G.kernels():
        try:
            texts.append(G.code(path, name, "g10p"))
        except Exception:
            pass
    for (_, _, obj) in ds.records():
        texts.append(ds.sections(obj).get(("__TEXT", "__text"), b""))
    for t in texts:
        p = 0
        while p < len(t):
            if t[p:p + 2] in (b"\0\0", b"\x08\x00"):
                p += 2
                continue
            n = G.g10_len(t[p:])
            if not n:
                break
            yield t[p], int.from_bytes(t[p:p + n], "little"), n
            p += n


def main():
    by = collections.defaultdict(list)
    for op, v, n in instructions():
        by[op].append((v, n))
    total_named = total = total_a12 = total_docs = 0
    rows = []
    for op, items in sorted(by.items(), key=lambda kv: -len(kv[1])):
        n = max(l for _, l in items)
        ones = zeros = 0
        for v, _ in items:
            ones |= v
            zeros |= ~v & ((1 << (8 * n)) - 1)
        varying = ones & zeros
        covered = 0
        for lo, hi in FIELDS.get(op, {}).values():
            covered |= ((1 << (hi - lo + 1)) - 1) << lo
        left = varying & ~covered
        bits = [i for i in range(8 * n) if left >> i & 1]
        total += len(items)
        if op in FIELDS:
            total_named += len(items)
        elif op in A12_SAME or op in MEMORY:
            total_a12 += len(items)
        elif op in IN_DOCS:
            total_docs += len(items)
        rows.append((op, len(items), n, bin(varying).count("1"), bits))
    print("%d instructions: %d (%.0f %%) in classes with an A11 field map, %d (%.0f %%) in"
          " A12-identical or memory classes (applegpu's fields), %d (%.0f %%) in classes"
          " whose fields are in the docs only, %.1f %% left" %
          (total, total_named, 100.0 * total_named / total, total_a12,
           100.0 * total_a12 / total, total_docs, 100.0 * total_docs / total,
           100.0 * (total - total_named - total_a12 - total_docs) / total))
    print(" op   count  len  varying bits  not yet in a named field")
    for op, count, n, nvar, bits in rows:
        if count < 20:
            continue
        mark = "" if op in FIELDS else ("  (applegpu)" if op in A12_SAME | MEMORY
                                        else "  (fields in the docs)" if op in IN_DOCS
                                        else "  (no field map)")
        print(" %02x  %6d  %3d  %12d  %s%s" % (op, count, n, nvar,
                                              ",".join(map(str, bits)) or "-", mark))


if __name__ == "__main__":
    main()
