"""Run a kernelcache function under Unicorn with argument buffers.

    from kemu import run
    out = run(FUNC_VA, {"x0": bytearray(0x1000), "x1": record_bytes}, steps=2000)

Each argument given as bytes/bytearray is mapped at its own address and the
register points at it; integers are passed as they are. Calls (bl/blr) are
skipped with x0 = 0, the function returns at its first `ret` (or after
`steps` instructions). Returns {name: bytearray} with the buffers' final
contents. Only for straight-line copiers and builders: no memory outside
the buffers, the code and a stack.
"""
import struct

import unicorn
from unicorn import arm64_const as A

import kc

STACK = 0x7f000000
BUF0 = 0x40000000


def run(va, args, steps=4000, trace=False):
    mu = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
    page = va & ~0xfff
    code = kc.rd(page, 0x10000)
    mu.mem_map(page, 0x10000)
    mu.mem_write(page, code)
    # constant data the code loads with adrp/ldr: map lazily from the kernelcache
    def on_unmapped(uc, access, addr, size, value, data):
        base = addr & ~0xfff
        try:
            blob = kc.rd(base, 0x1000)
        except Exception:
            return False
        uc.mem_map(base, 0x1000)
        uc.mem_write(base, blob)
        return True
    mu.hook_add(unicorn.UC_HOOK_MEM_READ_UNMAPPED | unicorn.UC_HOOK_MEM_FETCH_UNMAPPED, on_unmapped)
    mu.mem_map(STACK - 0x10000, 0x20000)
    mu.reg_write(A.UC_ARM64_REG_SP, STACK)
    bufs = {}
    addr = BUF0
    regs = {"x%d" % i: getattr(A, "UC_ARM64_REG_X%d" % i) for i in range(31)}
    for name, v in args.items():
        if isinstance(v, (bytes, bytearray)):
            size = (len(v) + 0xfff) & ~0xfff
            mu.mem_map(addr, size)
            mu.mem_write(addr, bytes(v))
            mu.reg_write(regs[name], addr)
            bufs[name] = (addr, len(v))
            addr += size + 0x100000
        else:
            mu.reg_write(regs[name], v)
    ret_lr = 0x10000
    mu.mem_map(ret_lr, 0x1000)
    mu.mem_write(ret_lr, struct.pack("<I", 0xd503201f) * 4)   # nop sled
    mu.reg_write(A.UC_ARM64_REG_LR, ret_lr)

    def on_code(uc, address, size, data):
        insn = uc.mem_read(address, 4)
        w = struct.unpack("<I", insn)[0]
        if (w & 0xfc000000) == 0x94000000 or (w & 0xfffffc1f) == 0xd63f0000:   # bl / blr
            uc.reg_write(A.UC_ARM64_REG_X0, 0)
            uc.reg_write(A.UC_ARM64_REG_PC, address + 4)
        if trace:
            print(hex(address))
    mu.hook_add(unicorn.UC_HOOK_CODE, on_code)
    try:
        mu.emu_start(va, ret_lr, count=steps)
    except unicorn.UcError as e:
        print("emulation stopped: %s at pc %#x" % (e, mu.reg_read(A.UC_ARM64_REG_PC)))
    return {n: bytearray(mu.mem_read(a, l)) for n, (a, l) in bufs.items()}
