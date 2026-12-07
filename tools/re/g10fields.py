#!/usr/bin/env python3
"""Find the A11's (G10) operand fields from the A12's decoded ones.

    tools/re/g10fields.py [MNEMONIC ...]

For every corpus program (tools/re/g10isa.py), the A11 instructions are
split with g10_len() and the A12 ones decoded with applegpu. An A12
mnemonic is matched with the A11 first byte (the opcode) whose count equals
the mnemonic's count in every program where either occurs; matched
instructions are paired in program order. Then, for each field applegpu
decodes for the A12 instruction (D, A, B, their types and flags), the A11
instruction bits are searched for a contiguous range that holds the same
value in every pair. Prints the opcode matches and, per mnemonic, each
field's candidate bit ranges (bit 0 = the first byte's lowest bit).
docs/G10-ISA.md has the results.
"""

import collections
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("g10isa", os.path.join(HERE, "g10isa.py"))
G = importlib.util.module_from_spec(spec)
spec.loader.exec_module(G)
sys.path.insert(0, G.APPLEGPU)
import applegpu  # noqa: E402


def a12_instructions(text):
    """[(mnemonic, {field: value})] of applegpu-decodable A12 instructions,
    padding skipped; undecodable instructions as (None, {})."""
    p, out = 0, []
    while p < len(text):
        if text[p:p + 2] in (b"\0\0", b"\x08\x00"):
            p += 2
            continue
        n = applegpu.opcode_to_number(text[p:])
        length, item = 2, (None, {})
        for o in applegpu.instruction_descriptors:
            if o.matches(n):
                try:
                    length = o.decode_size(n)
                    fields = dict(o.decode_fields(n))
                    item = (o.decode_mnem(n), fields)
                except Exception:
                    length = 2
                break
        out.append(item)
        p += length
    return out


def a11_instructions(text):
    """[(opcode byte, int value of the instruction, length)], padding skipped."""
    p, out = 0, []
    while p < len(text):
        if text[p:p + 2] in (b"\0\0", b"\x08\x00"):
            p += 2
            continue
        n = G.g10_len(text[p:])
        if not n:
            break
        out.append((text[p], int.from_bytes(text[p:p + n], "little"), n))
        p += n
    return out


def main():
    want = set(sys.argv[1:])
    progs = []
    for name, path in G.kernels():
        try:
            progs.append((name, a11_instructions(G.code(path, name, "g10p")),
                          a12_instructions(G.code(path, name, "g11p"))))
        except Exception:
            pass

    # Opcode matching: mnemonic -> A11 first byte with equal counts everywhere.
    mnems = collections.Counter(m for _, _, b in progs for m, _ in b if m)
    match = {}
    for m in mnems:
        best = None
        for op in range(256):
            agree = seen = 0
            for _, a, b in progs:
                cm = sum(1 for x, _ in b if x == m)
                ca = sum(1 for o, _, _ in a if o == op)
                if cm or ca:
                    seen += 1
                    agree += cm == ca
            # most programs agree (the A11 adds address arithmetic of its own)
            if seen and agree >= 0.6 * seen and agree >= 2 and (best is None or agree > best[1]):
                best = (op, agree)
        if best:
            match[m] = best[0]
    print("opcode matches (A12 mnemonic -> A11 first byte):")
    for m in sorted(match):
        print("  %-22s %02x" % (m, match[m]))

    for m, op in sorted(match.items()):
        if want and m not in want:
            continue
        pairs = []
        for _, a, b in progs:
            xs = [v for o, v, _ in a if o == op]
            ys = [f for x, f in b if x == m]
            if len(xs) != len(ys):          # pair only where the counts agree
                continue
            if len(xs) > 1 and all("D" in f for f in ys):
                # the two compilers may schedule differently: pair by the
                # destination register (header bits 15:10, 16-bit units),
                # where that is unambiguous
                byd = collections.defaultdict(list)
                for v in xs:
                    byd[(v >> 10) & 0x3f].append(v)
                for f in ys:
                    c = byd.get(f["D"] & 0x3f, [])
                    if len(c) == 1:
                        pairs.append((c[0], f))
                continue
            pairs += list(zip(xs, ys))
        if len(pairs) < 2:
            continue
        print("\n%s (%02x): %d pairs" % (m, op, len(pairs)))
        width = 8 * max(G.g10_len(v.to_bytes(8, "little")) for v, _ in pairs)
        for field in pairs[0][1]:
            vals = [f.get(field) for _, f in pairs]
            if None in vals or len(set(vals)) < 2:
                continue
            hits = []
            # the value as is, halved (registers in 32-bit units instead of
            # 16-bit halves) or doubled
            # also: the low 6 bits (A11 register fields are 6 bits wide) and the
            # low 2 bits (A11 operand types)
            for tname, tf in (("", lambda x: x), ("/2", lambda x: x >> 1 if x % 2 == 0 else -1),
                              ("*2", lambda x: x << 1), ("&63", lambda x: x & 63),
                              ("&3", lambda x: x & 3)):
                for size in range(1, 17):
                    for start in range(0, width - size + 1):
                        mask = (1 << size) - 1
                        if all((v >> start) & mask == tf(f[field]) for v, f in pairs):
                            hits.append("%d:%d%s" % (start + size - 1, start, tname))
                            break       # the narrowest size per start is enough
            print("  %-6s %2d values: %s" % (field, len(set(vals)),
                                             ", ".join(hits[:6]) if hits else "-- not found"))


if __name__ == "__main__":
    main()
