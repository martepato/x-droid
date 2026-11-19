"""Find an IOKit class's vtable in the AGX kext: name string -> OSMetaClass
registration -> metaclass vtable -> alloc (slot 0x68) -> instance vtable."""
import re
import io
import contextlib

import kc

BUNDLE = "com.apple.AGXG10P"


def _strings():
    a, sz = kc.kext_sect(BUNDLE, "__TEXT", "__cstring")
    b = kc.rd(a, sz)
    return {m.group().decode(): a + m.start() for m in re.finditer(rb"[\x20-\x7e]{4,}", b)}


def _dis(va, n):
    f = io.StringIO()
    with contextlib.redirect_stdout(f):
        kc.dis(va, n)
    return f.getvalue()


def vtable(name):
    target = _strings()[name]
    ins = kc.kext_insns(BUNDLE)
    pg = {}
    for k, (a, m, o) in enumerate(ins):
        if m == "adrp":
            r, imm = o.split(", ")
            pg[r] = int(imm[1:], 16)
        elif m == "add" and o.startswith("x1, ") and o.count(",") == 2:
            _, s, imm = o.split(", ")
            if s in pg and imm.startswith("#") and pg[s] + int(imm[1:], 16) == target:
                t = _dis(ins[k][0], 10)
                mm = re.search(r"adrp\s+x8, #(0x[0-9a-f]+)\n\S+\s+add\s+x8, x8, #(0x[0-9a-f]+)\n\S+\s+str\s+x8, \[x0\]", t)
                if not mm:
                    continue
                mvt = int(mm.group(1), 16) + int(mm.group(2), 16)
                alloc = kc.u64(mvt + 0x68)
                t2 = _dis(alloc, 60)
                vts = re.findall(r"adrp\s+(x\d+), #(0x[0-9a-f]+)\n\S+\s+add\s+\1, \1, #(0x[0-9a-f]+)\n\S+\s+str\s+\1, \[x(?:0|19)\]", t2)
                if vts:
                    _, p, q = vts[0]
                    return int(p, 16) + int(q, 16)
    return None


def methods(vt, n=0x140):
    out = []
    for i in range(n):
        p = kc.u64(vt + 8 * i)
        if p >> 40 != 0xffffff:
            break
        out.append((8 * i, p))
    return out
