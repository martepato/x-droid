"""Track straight-line copies src+off -> dst+off in an arm64 function.

    XD_KC=... python copymap.py START END SRC DST     (registers like x20 x21)

Linear sweep: a load from [SRC, #a] into a register (ldr/ldur/ldp, x/w/q/d)
remembers (a, size); a later store of that register to [DST, #b] prints
"dst+b <- src+a (size)". Branches are ignored; good enough for copiers.
"""
import re
import sys

import kc

SZ = {"x": 8, "w": 4, "q": 16, "d": 8, "s": 4}


def main():
    start, end = int(sys.argv[1], 16), int(sys.argv[2], 16)
    src, dst = sys.argv[3], sys.argv[4]
    regs = {}
    for i in kc.md.disasm(kc.rd(start, end - start), start):
        m, o = i.mnemonic, i.op_str
        mm = re.match(r"(\w+)(?:, (\w+))?, \[(\w+)(?:, #(-?0x[0-9a-f]+|-?\d+))?\]$", o)
        if not mm:
            dstreg = o.split(",")[0].strip()
            regs.pop(dstreg, None)
            continue
        r1, r2, base, off = mm.group(1), mm.group(2), mm.group(3), int(mm.group(4) or "0", 0)
        if m in ("ldr", "ldur", "ldp", "ldrb", "ldrh", "ldrsw"):
            for k, r in enumerate([r1, r2] if r2 else [r1]):
                if base == src:
                    sz = SZ.get(r[0], 8) if m not in ("ldrb", "ldrh") else (1 if m == "ldrb" else 2)
                    regs[r] = (off + k * SZ.get(r[0], 8), sz)
                else:
                    regs.pop(r, None)
        elif m in ("str", "stur", "stp", "strb", "strh") and base == dst:
            for k, r in enumerate([r1, r2] if r2 else [r1]):
                if r in regs:
                    a, sz = regs[r]
                    print("dst+%#x <- src+%#x (%d)" % (off + k * SZ.get(r[0], 8), a, sz))
                elif r in ("xzr", "wzr"):
                    print("dst+%#x <- 0" % (off + k * 8))


if __name__ == "__main__":
    main()
