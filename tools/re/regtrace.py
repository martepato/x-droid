"""Symbolic sweep of a firmware SKU-op handler: which GPU registers it
writes and where the values come from.

    .cache/re-venv/bin/python tools/re/regtrace.py START END

Linear sweep (branches ignored) over Thumb code. Register values are kept as
symbolic strings: constants, 'GPU' (the GPU register base, loaded from fw
0x8e128), 'op' (the op pointer r4 at entry), and loads from those
('op+0x8', '[op+0x8]+0x10'). Every store whose address is GPU+const is
printed with its value expression. Good enough to map a handler; read the
disassembly for control flow.
"""
import re
import sys

import capstone

import fw

MD = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
MD.detail = False
GPU_PTR = 0x8e128


def parse_imm(s):
    s = s.strip().lstrip("#")
    return int(s, 0)


class Val:
    def __init__(self, base=None, off=0, const=None):
        self.base, self.off, self.const = base, off, const

    def __repr__(self):
        if self.const is not None:
            return "%#x" % self.const
        if self.base is None:
            return "?"
        return self.base + ("%+#x" % self.off if self.off else "")

    def add(self, k):
        if self.const is not None:
            return Val(const=(self.const + k) & 0xffffffff)
        if self.base is None:
            return Val()
        return Val(self.base, self.off + k)


def trace(start, end):
    regs = {"r4": Val("op")}
    out = []
    for i in MD.disasm(fw.FW[start:end], start):
        m, ops = i.mnemonic, [o.strip() for o in re.split(r",(?![^\[]*\])", i.op_str)]
        m = m.split(".")[0]
        try:
            if m in ("movw", "mov", "movs") and len(ops) == 2 and ops[1].startswith("#"):
                regs[ops[0]] = Val(const=parse_imm(ops[1]))
            elif m == "movt" and regs.get(ops[0]) and regs[ops[0]].const is not None:
                regs[ops[0]] = Val(const=(regs[ops[0]].const & 0xffff) | parse_imm(ops[1]) << 16)
            elif m in ("mov", "movs") and len(ops) == 2 and ops[1] in regs:
                regs[ops[0]] = regs[ops[1]]
            elif m in ("add", "adds", "sub", "subs") and len(ops) in (2, 3):
                dst = ops[0]
                a, b = (ops[0], ops[1]) if len(ops) == 2 else (ops[1], ops[2])
                va = regs.get(a, Val())
                if b.startswith("#"):
                    k = parse_imm(b)
                    regs[dst] = va.add(k if m.startswith("add") else -k)
                else:
                    vb = regs.get(b, Val())
                    if m.startswith("add") and va.const is not None and vb.base:
                        regs[dst] = vb.add(va.const)
                    elif m.startswith("add") and vb.const is not None and va.base:
                        regs[dst] = va.add(vb.const)
                    elif m.startswith("add") and va.const is not None and vb.const is not None:
                        regs[dst] = Val(const=(va.const + vb.const) & 0xffffffff)
                    else:
                        regs[dst] = Val()
            elif m in ("ldr", "ldrd", "ldrb", "ldrh"):
                mm = re.match(r"\[(\w+)(?:, #(-?0x[0-9a-f]+|-?\d+))?\](!?)", ops[-1])
                if mm:
                    base = regs.get(mm.group(1), Val())
                    k = int(mm.group(2), 0) if mm.group(2) else 0
                    if base.const == GPU_PTR:
                        v = Val("GPU")
                    elif base.base or base.const is not None:
                        v = Val("[%r%+#x]" % (base, k) if k else "[%r]" % base)
                    else:
                        v = Val()
                    if m == "ldrd":
                        regs[ops[0]] = v
                        regs[ops[1]] = Val(v.base + "+4") if v.base else Val()
                    else:
                        regs[ops[0]] = v
                    if mm.group(3) == "!":
                        regs[mm.group(1)] = base.add(k)
                else:
                    regs[ops[0]] = Val()
            elif m in ("str", "strd", "strb", "strh"):
                mm = re.match(r"\[(\w+)(?:, (#-?0x[0-9a-f]+|#-?\d+|\w+))?\]", ops[-1])
                if mm:
                    base = regs.get(mm.group(1), Val())
                    idx = mm.group(2)
                    if idx and idx.startswith("#"):
                        addr = base.add(parse_imm(idx))
                    elif idx:
                        iv = regs.get(idx, Val())
                        addr = base.add(iv.const) if iv.const is not None else (
                            iv.add(0) if base.const is not None and iv.base and False else Val())
                        if iv.base == "GPU" and base.const is not None:
                            addr = Val("GPU", base.const)
                    else:
                        addr = base
                    if addr.base == "GPU":
                        vals = [regs.get(ops[0], Val())]
                        if m == "strd":
                            vals.append(regs.get(ops[1], Val()))
                        for n, v in enumerate(vals):
                            out.append((i.address, addr.off + 4 * n, v))
            elif m in ("bl", "blx"):
                for r in ("r0", "r1", "r2", "r3", "ip", "lr"):
                    regs.pop(r, None)
            elif m in ("orr", "bic", "and", "lsl", "lsls", "lsr", "lsrs", "ubfx", "bfi", "orrs",
                       "ands", "bics", "uxtb", "uxth", "mul", "muls", "adc", "sbc", "sbcs", "eor"):
                regs[ops[0]] = Val()
        except (ValueError, KeyError, IndexError):
            if ops:
                regs[ops[0]] = Val()
    return out


if __name__ == "__main__":
    s, e = (int(x, 0) for x in sys.argv[1:3])
    for addr, reg, val in trace(s, e):
        print("%05x  GPU+%#07x <- %r" % (addr, reg & 0xffffffff, val))
