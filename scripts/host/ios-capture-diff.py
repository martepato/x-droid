#!/usr/bin/env python3
"""Compare the render records of several iOS captures (ios-capture.sh).

    scripts/host/ios-capture-diff.py NAME... [--all]

Finds, in each capture's pre-commit dump (.cache/ios-capture/NAME/pre), the
16 KiB pages that start with the render record header {0x10000, 0x800, 4}
(record = page + 0x18) and prints every 32-bit word that is nonzero in any
capture (record offset, value per capture), marking the ones that differ.
--all also lists words that are equal everywhere (default: they are listed
too; --diff shows only differing words).
"""
import glob
import os
import re
import struct
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".cache", "ios-capture")
HDR = struct.pack("<3I", 0x10000, 0x800, 4)


def records(name):
    out = []
    for p in sorted(glob.glob(os.path.join(ROOT, name, "pre", "region-*.bin"))):
        base = int(re.search(r"region-([0-9a-f]+)", p).group(1), 16)
        b = open(p, "rb").read()
        for off in range(0, len(b), 0x4000):
            if b[off:off + 12] == HDR:
                out.append((base + off, b[off:off + 0x4000]))
    return out


def main():
    names = [a for a in sys.argv[1:] if not a.startswith("--")]
    only_diff = "--diff" in sys.argv
    recs = {}
    for n in names:
        r = records(n)
        if not r:
            sys.exit("%s: no render record found" % n)
        if len(r) > 1:
            print("%s: %d records, using the first (%s)" % (n, len(r), ", ".join(hex(a) for a, _ in r)))
        recs[n] = r[0][1]
    print("record offset  " + "  ".join("%-10s" % n[:10] for n in names))
    for off in range(0, 0x4000, 4):
        vals = [struct.unpack_from("<I", recs[n], off)[0] for n in names]
        if not any(vals):
            continue
        differ = len(set(vals)) > 1
        if only_diff and not differ:
            continue
        print("%s %+7x  %s" % ("*" if differ else " ", off - 0x18,
                               "  ".join("%08x  " % v for v in vals)))


if __name__ == "__main__":
    main()
