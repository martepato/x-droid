#!/usr/bin/env python3
"""Find the render command data in an iOS capture (tools/ios-capture).

    scripts/host/ios-capture-scan.py DIR [--around HEX_ADDR [LEN]]

Searches the dumped regions for markers of the captured render pass:
tan(60)/W and tan(60)/H (Mesa's ISP merge floats), the clear colour as
floats and as half/unorm values, W-1 | (H-1) << 16 style words. Prints
every hit as region address + offset, then (with --around) a hex dump of
the area around one address, as 32-bit words.
"""
import glob
import os
import re
import struct
import sys


def regions(d):
    out = []
    for p in sorted(glob.glob(os.path.join(d, "region-*.bin"))):
        m = re.search(r"region-([0-9a-f]+)-tag(\d+)\.bin", p)
        out.append((int(m.group(1), 16), int(m.group(2)), open(p, "rb").read()))
    return out


def markers(w, h):
    f = lambda x: struct.pack("<f", x)
    return {
        "tan60/W": f(1.732051 / w), "tan60/H": f(1.732051 / h),
        "clear r,g,b,a f32": f(0.25) + f(0.5) + f(0.75) + f(1.0),
        "clear 0.75 f32": f(0.75),
        "(W-1)|(H-1)<<16": struct.pack("<I", (w - 1) | (h - 1) << 16),
        "W|H<<16": struct.pack("<I", w | h << 16),
        "rgb(64,128,191) bgra8": bytes([0xbf, 0x80, 0x40, 0xff]),
    }


def main():
    d = sys.argv[1]
    hdr = open(os.path.join(d, "regions.txt")).readline().split()
    w, h = int(hdr[1]), int(hdr[3])
    regs = regions(d)
    print("%d regions, %d bytes" % (len(regs), sum(len(b) for _, _, b in regs)))
    if "--around" in sys.argv:
        i = sys.argv.index("--around")
        addr = int(sys.argv[i + 1], 16)
        n = int(sys.argv[i + 2], 0) if len(sys.argv) > i + 2 else 0x200
        for base, tag, b in regs:
            if base <= addr < base + len(b):
                off = (addr - base) & ~0xf
                for o in range(max(0, off - n // 2), min(len(b), off + n // 2), 16):
                    words = struct.unpack_from("<4I", b, o) if o + 16 <= len(b) else ()
                    print("%016x  %s" % (base + o, " ".join("%08x" % x for x in words)))
        return
    for name, pat in markers(w, h).items():
        hits = []
        for base, tag, b in regs:
            for m in re.finditer(re.escape(pat), b):
                hits.append("%x(tag%d)" % (base + m.start(), tag))
        print("%-22s %d: %s" % (name, len(hits), " ".join(hits[:12])))


if __name__ == "__main__":
    main()
