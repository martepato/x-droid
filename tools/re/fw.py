"""A11 GPU firmware helpers: Thumb-2 disassembly of firmware/apple/gfx-t8015.bin."""
import bisect
import functools
import os
import pickle
import struct

import capstone

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FW = open(os.path.join(REPO, "firmware", "apple", "gfx-t8015.bin"), "rb").read()

t = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
t.skipdata = True


def dis(a, n):
    for i in t.disasm(FW[a:a + n], a):
        print("%05x  %-8s %s" % (i.address, i.mnemonic, i.op_str))


def u32(a): return struct.unpack_from("<I", FW, a)[0]


def cstr(a):
    return FW[a:FW.find(b"\0", a)].decode("latin1")


@functools.lru_cache()
def insns():
    """[(addr, mnemonic, op_str)] of the code (0x1000-0x5d000), cached in .cache/re/."""
    cache = os.path.join(REPO, ".cache", "re", "fwins.pkl")
    if os.path.exists(cache):
        return pickle.load(open(cache, "rb"))
    ins = [(i.address, i.mnemonic, i.op_str) for i in t.disasm(FW[0x1000:0x5d000], 0x1000)]
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    pickle.dump(ins, open(cache, "wb"))
    return ins


@functools.lru_cache()
def funcs():
    return sorted(a for a, m, o in insns() if m.startswith("push") and "lr" in o)


def func_of(a):
    f = funcs()
    return f[bisect.bisect_right(f, a) - 1]


def callers(target):
    return [a for a, m, o in insns() if m in ("bl", "blx", "b.w", "b") and o == "#%#x" % target]
