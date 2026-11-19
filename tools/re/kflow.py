"""Linear dataflow over an arm64 kext function: for each store into the
object in DST (default x1), show the source as [SRC+off] when the value was
loaded from the other argument (default x2) or a pointer derived from it.

    .cache/re-venv/bin/python tools/re/kflow.py FUNC_VA [N] [DST] [SRC]
"""
import re
import sys

import kc


def flow(va, n=400, dst="x1", src="x2"):
    regs = {dst: ("DST", 0), src: ("SRC", 0)}
    out = []
    for a, m, o in [(i.address, i.mnemonic, i.op_str) for i in kc.md.disasm(kc.rd(va, 4 * n), va)]:
        ops = [x.strip() for x in re.split(r",(?![^\[]*\])", o)]
        def val(r):
            return regs.get(r.replace("w", "x", 1) if r.startswith("w") else r)
        if m == "ret":
            break
        if m == "add" and len(ops) == 3 and ops[2].startswith("#") and val(ops[1]):
            b, k = val(ops[1])
            regs[ops[0]] = (b, k + int(ops[2][1:], 0))
            continue
        if m == "mov" and len(ops) == 2 and val(ops[1]):
            regs[ops[0]] = val(ops[1])
            continue
        mm = re.match(r"\[(\w+)(?:, #(-?0x[0-9a-f]+|-?\d+))?\]", ops[-1]) if ops else None
        if m.startswith("ld") and mm and val(mm.group(1)):
            b, k = val(mm.group(1))
            off = k + (int(mm.group(2), 0) if mm.group(2) else 0)
            for r in ops[:-1]:
                key = r.replace("w", "x", 1) if r.startswith("w") else r
                regs[key] = ("[%s+%#x]" % (b, off), 0) if b == "SRC" else ("?", 0)
            continue
        if m.startswith("st") and mm and val(mm.group(1)) and val(mm.group(1))[0] == "DST":
            b, k = val(mm.group(1))
            off = k + (int(mm.group(2), 0) if mm.group(2) else 0)
            for r in ops[:-1]:
                key = r.replace("w", "x", 1) if r.startswith("w") else r
                s = regs.get(key, ("computed", 0))[0] if not r.endswith("zr") else "0"
                out.append((a, off, m, r, s))
            continue
        if ops and re.match(r"[wxqdsv]\d+", ops[0]) and not m.startswith(("st", "cmp", "tst", "b", "cb", "tb")):
            key = ops[0].replace("w", "x", 1) if ops[0].startswith("w") else ops[0]
            regs[key] = ("computed", 0)
    return out


if __name__ == "__main__":
    va = int(sys.argv[1], 0)
    n = int(sys.argv[2], 0) if len(sys.argv) > 2 else 400
    dst = sys.argv[3] if len(sys.argv) > 3 else "x1"
    src = sys.argv[4] if len(sys.argv) > 4 else "x2"
    for a, off, m, r, s in flow(va, n, dst, src):
        print("%x  dst+%#05x %-5s <- %s" % (a, off, m, s))
