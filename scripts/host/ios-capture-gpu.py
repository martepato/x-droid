#!/usr/bin/env python3
"""Read a capture's memory by GPU address.

    scripts/host/ios-capture-gpu.py NAME GPU_ADDR [LEN] [--pre]

GPU addresses 0x15_xxxx_xxxx map to the process linearly
(CPU = GPU - 0x15_0000_0000 + K); K is found from 0x15_... values that point
into the dump within 0x1000 bytes of where they are stored (descriptor blocks
point at themselves), taking the most common candidate.
"""
import collections
import glob
import os
import re
import struct
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".cache", "ios-capture")


def load(name, pre):
    d = os.path.join(ROOT, name, "pre" if pre else "")
    regs = []
    for p in sorted(glob.glob(os.path.join(d, "region-*.bin"))):
        regs.append((int(re.search(r"region-([0-9a-f]+)", p).group(1), 16), open(p, "rb").read()))
    return regs


def mapping(regs):
    """K from the clear-colour state block: a 0x15_... pointer stored 0x10
    bytes before the floats (0.25, 0.5, 0.75, 1.0) points 8 bytes past
    itself."""
    floats = struct.pack("<4f", 0.25, 0.5, 0.75, 1.0)
    c = collections.Counter()
    for base, b in regs:
        for m in re.finditer(re.escape(floats), b):
            o = m.start() - 0x10
            if o >= 0:
                v = struct.unpack_from("<Q", b, o)[0]
                if v >> 32 == 0x15:
                    c[(base + o + 8) - (v - 0x1500000000)] += 1
    return c.most_common(3)


def read(regs, cpu, n):
    for base, b in regs:
        if base <= cpu < base + len(b):
            return b[cpu - base:cpu - base + n]
    return None


def main():
    name, gpu = sys.argv[1], int(sys.argv[2], 16)
    n = int(sys.argv[3], 0) if len(sys.argv) > 3 and not sys.argv[3].startswith("--") else 0x100
    regs = load(name, "--pre" in sys.argv)
    m = mapping(regs)
    print("K candidates:", [(hex(k), c) for k, c in m])
    k = m[0][0]
    data = read(regs, gpu - 0x1500000000 + k, n)
    if data is None:
        sys.exit("GPU %#x (CPU %#x) not in the dump" % (gpu, gpu - 0x1500000000 + k))
    for o in range(0, len(data), 16):
        print("%#x  %s" % (gpu + o, data[o:o + 16].hex(" ")))


if __name__ == "__main__":
    main()
