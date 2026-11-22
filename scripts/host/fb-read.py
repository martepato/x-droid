#!/usr/bin/env python3
"""Read the phone's framebuffer back over the serial console (needs /tmp/peek
on the phone: scripts/host/push-file.py tools/peek/peek /tmp/peek --mode 755).

    scripts/host/fb-read.py rows Y [Y ...]       run-length summary of whole rows
    scripts/host/fb-read.py px X,Y [X,Y ...]     single pixels, decoded to R G B

Coordinates are in the full scanout buffer (1125 x 2436, row 0 = the top of
the panel, beside the notch; stride 1136 pixels, x2r10g10b10). m1n1 gives
Linux only rows 90.. of it (docs/GPU.md, "Display geometry").
"""
import re
import subprocess
import sys

FB_PA, STRIDE_PX, WIDTH = 0x8b1624000, 1136, 1125


def peek(cmds):
    out = subprocess.run(["python3", "scripts/host/console.py", "run", "; ".join(cmds)],
                         capture_output=True, text=True, timeout=600).stdout
    return [int(m.group(1), 16) for m in re.finditer(r"^[0-9a-f]{9,}: ([0-9a-f]{8})", out, re.M)]


def rgb(v):
    return tuple(((v >> s) & 0x3ff) / 1023 for s in (20, 10, 0))


def rows(ys):
    for y in ys:
        words = peek(["/tmp/peek %#x %d" % (FB_PA + 4 * STRIDE_PX * y, STRIDE_PX)])
        runs, start = [], 0
        for i in range(1, len(words) + 1):
            if i == len(words) or words[i] != words[start]:
                runs.append("%08x x%d @%d" % (words[start], i - start, start))
                start = i
        print("row %d (%d words): %s" % (y, len(words), ", ".join(runs[:10]) + (" ..." if len(runs) > 10 else "")))


def pixels(pts):
    vals = peek(["/tmp/peek %#x" % (FB_PA + 4 * (STRIDE_PX * y + x)) for x, y in pts])
    for (x, y), v in zip(pts, vals):
        print("(%4d,%4d) %08x  R %.2f G %.2f B %.2f" % ((x, y, v) + rgb(v)))


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("rows", "px"):
        sys.exit(__doc__)
    if sys.argv[1] == "rows":
        rows([int(a, 0) for a in sys.argv[2:]])
    else:
        pixels([tuple(int(v) for v in a.split(",")) for a in sys.argv[2:]])


if __name__ == "__main__":
    main()
