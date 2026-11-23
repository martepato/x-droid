#!/usr/bin/env python3
"""Drive the GPU init-data lab on the phone (kernel/phase1-patches/0003).

    gpu-lab.py info                  window/heap addresses, Fender, RTKit state
    gpu-lab.py restart               firmware from a fresh image (no reboot)
    gpu-lab.py fender N              Fender power state N
    gpu-lab.py init [--no-send]      write the current G10P init layout and
                                     send the init message (0x81) on 0x20
    gpu-lab.py dump win|heap OFF LEN hexdump of the window or heap
    gpu-lab.py fetch win|heap OFF LEN FILE   raw copy to the Mac (4 KiB units)
    gpu-lab.py try                   restart, Fender 1, write the layout, send
                                     init, print the outcome (crash registers
                                     and call stack, or messages)
    gpu-lab.py probe ADDR [ADDR...]  plant a Thumb undefined instruction at
                                     each firmware address in turn, restart,
                                     report whether the firmware got there
                                     (it crashes) - needs patch 0004
    gpu-lab.py log [-n N]            the driver's kernel log lines
    gpu-lab.py cmd "LINE"            a raw lab command (see the driver)

Needs the phase 1 kernel booted with xdroid_gfx_kf.enable=1 and cma=160M (the
64 MiB heap comes from CMA; the default 32 MiB pool fails the probe with -12)
and the console server from boot.sh (CONSOLE=agent). Everything goes through
console.py, so it works the same for a person and for Claude. docs/GPU.md has
the plan.

The layout (layout_g10p) is the working hypothesis for the A11's init data;
it grows as the firmware tells us what it is missing.
"""

import argparse
import math
import os
import re
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import console  # noqa: E402

DBG = "/sys/kernel/debug/gfx-kf"

# Window offsets (coprocessor address == window offset), as on the A10
WIN_INIT = 0x98000
WIN_DESC = 0x9c000
WIN_FW_INIT_COPY = 0x8e158   # the firmware's copy of the init page (0x98 bytes)

# Heap: mapped by descriptor 0 at firmware VA 0x100000 (the A10's choice)
FW_VA_HEAP = 0x100000
HEAP_SIZE = 0x4000000   # gfx-kf HEAP_SIZE (64 MiB since 2026-11-22; 4 MiB before)
# Firmware VA 0x1f0000 maps the firmware's own page table (page table at
# image 0x38000): a heap mapping across it hangs the descriptor loop.
HEAP_MAPPED = 0xe0000    # 0x100000-0x1e0000
HEAP_X = 0x00000     # main context, 0x6ab0 bytes (iOS init header)
HEAP_P = 0x08000     # device context (X+0xfc)
HEAP_T = 0x10000     # MMU context table, 0xc100 bytes (iOS init header)
HEAP_RING = 0x20000  # mapping-ring control (init+0x20)
HEAP_SEQ = 0x21000   # empty sequence program (init+0x08)
HEAP_PAGES = 0x30000  # from here: zeroed pages handed out by layout_g10p
HEAP_SCRATCH = 0x80000   # 0x80000-0xe0000: zeroed, mapped, free for experiments
# Work rings have 256 entries of 0x20 bytes (8 KiB; Orchard: fw consumer
# +1 & 0xff); layout_g10p hands each ring one 4 KiB page, so rings 0 (TA),
# 1 (3D) and 2 (compute) get 8 KiB of their own in free scratch heap (between
# the TA job's area, up to ~0x92900, and the 3D job's at 0xb0000; the
# kernel's compute queue follows at 0x9a000).
RING_ENT_BIG = {0: 0x94000, 1: 0x96000, 2: 0x98000}   # 256 entries each (the kernel resubmits)
RING_ENTRIES = 256
EVENT_IDX = HEAP_PAGES + 0x2000 + 0x40 * 13   # event ring (X+0x68): fw producer +0x20, host consumer +0


def ring_ent(ring):
    """Heap offset of work ring `ring`'s entries."""
    return RING_ENT_BIG.get(ring, HEAP_PAGES + 0x3000 + 0x1000 * ring)


def render_size():
    """(W, H) of TA/3D renders: XD_SIZE=N (square) or WxH."""
    v = os.environ.get("XD_SIZE", "64").lower()
    w, _, h = v.partition("x")
    return int(w, 0), int(h or w, 0)


def mtile_dims():
    """Tiles per macrotile (x, y), Asahi/Orchard: round_up(ceil(tiles / 4), 4), 32x32 tiles."""
    W, H = render_size()
    return tuple(-(-(-(-(-(-n // 32)) // 4)) // 4) * 4 for n in (W, H))


def rgn_words():
    """rgn_size: one macrotile's 5-byte region headers, in words (TA layout, 3D ISP_RGN 0x16048)."""
    mx, my = mtile_dims()
    return -(-(5 * mx * my) // 4) * 4 // 4
HEAP_EVENTS = 0xd0000    # firmware -> host event ring entries (X+0x6c)
HEAP_FWRINGS = 0xd8000   # entries of the rings at X+0x74/+0x7c/+0x84 (3 pages)
HEAP_IO_RAM = 0x300000   # RAM behind I/O entries we do not know yet
HEAP_GPU_ROOT = 0x100000  # context 0 GPU page-table root (GPU reads it by PA)

# I/O table in P: 0x18-byte entries {pa, -, size, 0, 1} (A10 P+0x640)
P_IO_TABLE = 0x640
FENDER_PA, FENDER_SIZE = 0x204d00000, 0x5000
RGX_PA, RGX_SIZE = 0x204000000, 0x20000
IO_FENDER, IO_RGX, IO_ENTRIES = 0, 3, 7

MSG_INIT = 0x81 << 48

# GPU virtual memory (iOS's AGXGartG10, docs/GPU.md "GPU page tables"):
# 40-bit VAs, 16 KiB pages, three levels. L0: VA[39:30], 32-bit entries
# ((table PA >> 12) << 4) | 1; L1: VA[29:21], 64-bit entries (L2 PA,
# 1 KiB aligned) | 3; L2: VA[20:14], 64-bit entries PA | 1 | bit 1 (a
# permission, from the mapping's flags) | bit 62. Shaders live in the
# 4 GiB at USC_BASE (iOS's VA region 1).
USC_BASE = 0x1100000000
GPU_DATA_VA = 0x1500000000           # iOS's VA region 5 (user buffers)
GPU_PAGE = 0x4000
GPU_L1A, GPU_L1B = 0x104000, 0x108000   # heap offsets of two L1 tables (16 KiB)
GPU_L2A, GPU_L2B = 0x10c000, 0x10c400   # and two L2 tables (1 KiB)
GPU_SHADER = 0x110000    # heap page mapped at USC_BASE
GPU_STREAM = 0x114000    # heap page mapped at GPU_DATA_VA: the CDM control stream
GPU_BUFFER = 0x118000    # heap page mapped at GPU_DATA_VA + 0x4000: the shader's output
GPU_SPARE = 0x11c000     # zeroed page behind every other GPU page we map
# Preamble loads (uniform DMA) address memory as a 32-bit word offset in a
# register from STATE_BASE (session 12: r0 = 0x4100 faulted at
# 0x17_0001_0400); the firmware's power-up path writes the 0x17 into
# GPU+0x11874. The layout maps STATE_BASE to the output page.
STATE_BASE = 0x1700000000
# TVB / parameter-manager heap: XD_TA_HEAP (heap offset) and XD_TA_HEAP_SIZE.
# The PM needs a page per touched tile's control stream, so big renders need
# far more than the default 1 MiB (it runs out between 512 and 768 px); a
# larger lab heap (gfx-kf HEAP_SIZE) allows e.g. XD_TA_HEAP=0x400000
# XD_TA_HEAP_SIZE=0x3000000.
TA_HEAP_VA = 0x1600000000
TA_HEAP = int(os.environ.get("XD_TA_HEAP", "0x200000"), 0)
TA_HEAP_SIZE = int(os.environ.get("XD_TA_HEAP_SIZE", "0x100000"), 0)
TA_L2_BASE = int(os.environ.get("XD_TA_L2", "0x1d0000"), 0)   # heap offset of the TVB L2 tables
                                                              # (1 KiB per 2 MiB) beyond the first
GPU_L1D, GPU_L2D = 0x148000, 0x10cc00
GPU_L1C, GPU_L2C = 0x120000, 0x10c800


def gart_config_g10():
    """The 0x68 bytes iOS puts at init page +0x24: page size, shift, levels,
    then per level {entry size, low bits, OA shift, VA shift, entries,
    page size, valid bit, OA mask, VA mask}."""
    cfg = bytearray(0x68)
    struct.pack_into("<HBB", cfg, 0, 0x4000, 14, 3)
    levels = [(4, 4, 12, 30, 4096, 0xfffffff0, 0xffc0000000),
              (8, 10, 10, 21, 2048, 0xfffffffc00, 0x3fe00000),
              (8, 12, 12, 14, 512, 0xfffffff000, 0x1fc000)]
    for n, (esize, low, oa, va, count, oamask, vamask) in enumerate(levels):
        struct.pack_into("<BBBBHHQQQ", cfg, 4 + 0x20 * n, esize, low, oa, va, count, 0x4000,
                         1, oamask, vamask)
    return bytes(cfg)


def gpu_map(heap_pa, va, heap_off, l1, l2, leaf_bits=1):
    """Pokes mapping one 16 KiB GPU page (context 0, root at HEAP_GPU_ROOT)."""
    i0, i1, i2 = (va >> 30) & 0x3ff, (va >> 21) & 0x1ff, (va >> 14) & 0x7f
    l0e = (((heap_pa + l1) >> 12) << 4) | 1
    l1e = (heap_pa + l2) | 3
    l2e = (heap_pa + heap_off) | leaf_bits
    return ["heap %#x %#x" % (HEAP_GPU_ROOT + 4 * i0, l0e),
            "heap %#x %#x %#x" % (l1 + 8 * i1, l1e & 0xffffffff, l1e >> 32),
            "heap %#x %#x %#x" % (l2 + 8 * i2, l2e & 0xffffffff, l2e >> 32)]


def poke_blob(heap_off, data, per_line=32):
    """'heap OFF W...' lines for data, at most per_line words each, zero
    runs skipped (the heap starts zeroed)."""
    data = data + b"\0" * (-len(data) % 4)
    words = struct.unpack("<%dI" % (len(data) // 4), data)
    out = []
    for i in range(0, len(words), per_line):
        chunk = words[i:i + per_line]
        if any(chunk):
            out.append("heap %#x %s" % (heap_off + 4 * i, " ".join("%#x" % w for w in chunk)))
    return out


def words_of(data):
    data = data + b"\0" * (-len(data) % 4)
    return " ".join("%#x" % w for w in struct.unpack("<%dI" % (len(data) // 4), data))


def fw_va(heap_off):
    return FW_VA_HEAP + heap_off


class Mem:
    """Sparse 32-bit writes into the window and the heap."""

    def __init__(self):
        self.words = {"win": {}, "heap": {}}

    def w32(self, region, off, val):
        assert off % 4 == 0 and 0 <= val < 1 << 32
        self.words[region][off] = val

    def w64(self, region, off, val):
        self.w32(region, off, val & 0xffffffff)
        self.w32(region, off + 4, val >> 32)

    def w16pair(self, region, off, lo, hi):
        self.w32(region, off, (lo & 0xffff) | (hi & 0xffff) << 16)

    def commands(self, per_line=40):
        out = []
        for region, words in self.words.items():
            offs = sorted(words)
            i = 0
            while i < len(offs):
                run = [offs[i]]
                while (i + len(run) < len(offs) and len(run) < per_line
                       and offs[i + len(run)] == run[-1] + 4):
                    run.append(offs[i + len(run)])
                out.append("poke %s %#x %s" % (region, run[0],
                                               " ".join("%#x" % words[o] for o in run)))
                i += len(run)
        return out


def layout_g10p(win_pa, heap_pa):
    """Init data for the A11 firmware, version 0.

    Init page: what iOS's AGXG10P writes (docs/GPU.md, "Init data from the
    iOS side"): header words, sequence PA, X, T, ring control, descriptor
    page, and since session 12 the 0x68 page-table configuration bytes at
    +0x24 (XD_PTCFG=0 leaves them zero, as before).
    X, P and T are zeroed pages except for X+0xfc (P) and P's I/O table,
    which the firmware uses right after the copy (handler 0x19318 ->
    0x15cf2 reads P+0x640).
    """
    m = Mem()
    pages = iter(range(HEAP_PAGES, HEAP_MAPPED, 0x1000))  # zeroed 4 KiB pages
    # init page
    m.w64("win", WIN_INIT + 0x00, 0x00980600c1006ab0)
    m.w64("win", WIN_INIT + 0x08, heap_pa + HEAP_SEQ)
    m.w32("win", WIN_INIT + 0x18, fw_va(HEAP_X))
    m.w32("win", WIN_INIT + 0x1c, fw_va(HEAP_T))
    m.w32("win", WIN_INIT + 0x20, fw_va(HEAP_RING))
    m.w64("win", WIN_INIT + 0x8c, win_pa + WIN_DESC)
    m.w32("win", WIN_INIT + 0x94, 1)
    # +0x24..+0x8b: the GPU page-table geometry, iOS's AGXSharedGartTableBackingG10
    # +0x18..+0x7f (filled by 0xfffffff006b94960, copied by 0xfffffff006b99fb0)
    if os.environ.get("XD_PTCFG", "1") != "0":
        cfg = gart_config_g10()
        for i in range(0, len(cfg), 4):
            m.w32("win", WIN_INIT + 0x24 + i, struct.unpack_from("<I", cfg, i)[0])
    # descriptor 0: {fw va, pfn, 0, u16 pages, u16 flags}, 4 KiB pages
    m.w32("win", WIN_DESC + 0x0, FW_VA_HEAP)
    m.w32("win", WIN_DESC + 0x4, heap_pa >> 12)
    m.w32("win", WIN_DESC + 0x8, 0)
    m.w16pair("win", WIN_DESC + 0xc, HEAP_MAPPED >> 12, 0)
    # X -> P
    m.w32("heap", HEAP_X + 0xfc, fw_va(HEAP_P))
    # X fields the firmware dereferenced after init (one zeroed page each):
    # +0xf4 read by 0xba58 from the main task (A10: firmware trace control),
    # +0xf8 its A10 partner (trace records)
    for off in (0xf4, 0xf8):
        m.w32("heap", HEAP_X + off, fw_va(next(pages)))
    # 13 rings at X+0x00..+0x60, 8 bytes each: [0] index block (the firmware
    # compares +0x00 and +0x20: two indices on separate cache lines, read by
    # the pending-work check 0x6d94), [4] presumably the ring entries
    idx_page = next(pages)
    for k in range(13):
        m.w32("heap", HEAP_X + 8 * k, fw_va(idx_page + 0x40 * k))
        page = next(pages)
        m.w32("heap", HEAP_X + 8 * k + 4, fw_va(RING_ENT_BIG.get(k, page)))
    # X+0x68/+0x6c: the firmware's event ring towards the host (index block,
    # firmware producer at +0x20; entries): posted after a command completes
    # (0x6b36). The A10 had its event ring at X+0xdc/+0xe0.
    m.w32("heap", HEAP_X + 0x68, fw_va(idx_page + 0x40 * 13))
    m.w32("heap", HEAP_X + 0x6c, fw_va(HEAP_EVENTS))
    # X+0x70..+0x84: three more firmware -> host rings iOS sets up (index
    # block, entries); X+0x80/+0x84 carries the GPU fault report of 0x4794
    # (posted through 0xbf06, which crashed on a null ring in session 12)
    for k, off in enumerate((0x70, 0x78, 0x80)):
        m.w32("heap", HEAP_X + off, fw_va(idx_page + 0x40 * (14 + k)))
        m.w32("heap", HEAP_X + off + 4, fw_va(HEAP_FWRINGS + 0x1000 * k))
    # X+0xec: a large firmware state object (0x23f38 uses +0x10, +0x54 and
    # +0x40b8; the A10's power-state struct is >= 0x4314 bytes): 5 pages
    big = [next(pages) for _ in range(5)]
    m.w32("heap", HEAP_X + 0xec, fw_va(big[0]))
    # its neighbours, iPhOmarchy's busy block (A10: event ring, unit pages)
    for off in (0xe0, 0xe4, 0xe8, 0xf0):
        m.w32("heap", HEAP_X + off, fw_va(next(pages)))
    # mapping-update ring (init+0x20, consumer 0x1999c on a doorbell kick):
    # [0] index block (consumer +0x00, producer +0x10, 8-bit), [4] 256
    # entries of 16 bytes in the memory-descriptor format
    m.w32("heap", HEAP_RING + 0x0, fw_va(next(pages)))
    m.w32("heap", HEAP_RING + 0x4, fw_va(next(pages)))
    # GPU MMU roots (power-up path 0x19abe after a doorbell): T+0x914c points
    # to 64-bit root PAs per context, T+0x9150.. are bitmasks of valid
    # contexts; the firmware writes the context to GPU +0x17030 and the root
    # >> 12 to +0x17038. Context 0: an empty (zeroed) 16 KiB root, PA only.
    roots = next(pages)
    m.w32("heap", HEAP_T + 0x914c, fw_va(roots))
    # Every context gets the same tables (XD_CONTEXTS, default 32): a unit
    # on the parameter-manager side walks MMU context 2 (iOS's fault decoder,
    # 0xfffffff006b92e48: bits 16-20 of GPU+0x17040 = context), and with only
    # context 0 set up it walked from physical address 0 -> random AF faults.
    nctx = int(os.environ.get("XD_CONTEXTS", "32"), 0)
    for c in range(nctx):
        m.w64("heap", roots + 8 * c, heap_pa + HEAP_GPU_ROOT)
    m.w32("heap", HEAP_T + 0x9150, (1 << nctx) - 1 if nctx < 32 else 0xffffffff)
    # MMU generations (scheduler 0x19cd4): T+0x9148 per-context generation,
    # X+0x100 the firmware's acknowledged generations. A10: T+0x7dc and
    # X+0x188, generation 0x400000 to force a full invalidation.
    gens, acked = next(pages), next(pages)
    m.w32("heap", HEAP_T + 0x9148, fw_va(gens))
    for c in range(nctx):
        m.w32("heap", gens + 4 * c, 0x400000)
    m.w32("heap", HEAP_X + 0x100, fw_va(acked))
    # T+0xb1bc: host request to (re)initialise the scheduler; the power-up
    # path (0x1c40a) then installs the engine handlers (0xc206, 0x28fc,
    # 0x73e2 from 0x2f870..) and clears it. Without it the scheduler calls
    # a null handler as soon as a real command arrives.
    m.w32("heap", HEAP_T + 0xb1bc, 1)
    # Further words iOS's firmware-init routine (0xfffffff006b743f0) writes:
    # P+0x00..0x27, of which the power-up path 0x8070 programs P+0x18 into
    # GPU+0x10000 (the shader base: shader addresses in CDM launches and
    # preambles are 32-bit offsets from 0x11_0000_0000); T+0x44 = 0x78,
    # T+0x9170 = 1 (next to the MMU roots).
    if os.environ.get("XD_IOSINIT", "1") != "0":
        m.w32("heap", HEAP_P + 0x04, 0x14)
        m.w64("heap", HEAP_P + 0x08, 0xffc00000)
        m.w64("heap", HEAP_P + 0x10, USC_BASE)
        m.w64("heap", HEAP_P + 0x18, USC_BASE)
        m.w64("heap", HEAP_P + 0x20, 0x18ffff8000)
        m.w32("heap", HEAP_T + 0x44, 0x78)
        m.w32("heap", HEAP_T + 0x9170, 1)
    # Hardware channel unit masks (init copies P+0x15f8.. to fw 0x32758..;
    # 0xcc80 builds the channels from them): P+0x15f8 per-channel disable
    # bits (0 = all enabled), P+0x1604 channel 0, P+0x1600 channel 1,
    # P+0x1608 channel 2 (compute, class 2). Zero masks = no unit available:
    # the scheduler never picks a command.
    for off in (0x1600, 0x1604, 0x1608):
        m.w32("heap", HEAP_P + off, 0xffffffff)
    # P fields iOS's init builder sets (0xfffffff006b81b38..ba4): +0x1644 = 1,
    # +0x1650/+0x1654 = 1, +0x165c..+0x168b all ones (unit masks? the A10
    # has one scheduling unit per engine at P+0x16c0..), +0x168c = 0
    m.w32("heap", HEAP_P + 0x1644, 1)
    m.w32("heap", HEAP_P + 0x1650, 1)
    m.w32("heap", HEAP_P + 0x1654, 1)
    for off in range(0x165c, 0x168c, 4):
        m.w32("heap", HEAP_P + off, 0xffffffff)
    # P: I/O table
    for k in range(IO_ENTRIES):
        if k == IO_FENDER:
            pa, size = FENDER_PA, FENDER_SIZE
        elif k == IO_RGX:
            pa, size = RGX_PA, RGX_SIZE
        else:
            pa, size = heap_pa + HEAP_IO_RAM + 0x20000 * k, 0x20000
        e = HEAP_P + P_IO_TABLE + 0x18 * k
        m.w64("heap", e + 0x0, pa)
        m.w32("heap", e + 0xc, size)
        m.w32("heap", e + 0x14, 1)
    return m


def job_wait0(ring=0):
    """One queue on work ring 0 holding one type-4 command (wait for a stamp
    to reach 0: satisfied at once). The firmware binds the queue to scheduler
    slot 0 and completes the command without touching the GPU core."""
    ring0_idx = HEAP_PAGES + 0x2000 + 0x40 * ring    # the ring's index block
    ring0_ent = ring_ent(ring)                       # the ring's entries
    q, status, qstate, cmdring, cmd, stamp = (HEAP_SCRATCH + 0x1000 * i for i in range(6))
    w = [
        (ring0_ent + 0x04, fw_va(q)),        # entry: queue
        (ring0_ent + 0x08, 1),               #        new command write index
        (ring0_ent + 0x0c, 0),               #        scheduler slot / engine id
        (q + 0x00, fw_va(qstate)),           # queue: state
        (q + 0x04, fw_va(cmdring)),          #        command ring (pointers)
        (q + 0x84, fw_va(status)),           #        status block
        (q + 0x0c, fw_va(HEAP_SCRATCH + 0x6000)),  # scheduling entries, 128 x 0x2c (A10 too)
        (qstate + 0x50, 0x100),              # state: ring size
        (cmdring + 0x00, fw_va(cmd)),        # command 0
        (cmd + 0x00, 4),                     # type 4: wait for stamp
        (cmd + 0x04, fw_va(stamp)),          #   stamp address
        (cmd + 0x08, 0),                     #   target
        (cmd + 0x0c, 0x80),                  #   no other dependency
        (ring0_idx + 0x20, 1),               # ring 0 producer index: last
    ]
    return ["heap %#x %#x" % kv for kv in w]


def job_compute_on(ring):
    cmd = HEAP_SCRATCH + 0x4000
    out = []
    for x in job_wait0(ring=ring):
        if x.startswith("heap %#x " % cmd):
            out.append("heap %#x 0x3" % cmd)
        elif not any(x.startswith("heap %#x " % (cmd + o)) for o in (4, 8, 0xc)):
            out.append(x)
    return out


def job_compute0():
    """A zeroed type-3 (compute) command of 0x2c0 bytes on work ring 2 (the
    compute data master, as on the A10; ring 0 is geometry and its handler
    rejects other types): shows what the firmware reads from it."""
    cmd = HEAP_SCRATCH + 0x4000
    out = []
    for x in job_wait0(ring=2):
        if x.startswith("heap %#x " % cmd):
            out.append("heap %#x 0x3" % cmd)
        elif not any(x.startswith("heap %#x " % (cmd + o)) for o in (4, 8, 0xc)):
            out.append(x)
    return out


def job_compute2():
    """A compute command (type 3) on ring 2 with the entry's data-master
    field (+0x00) = 2, so the compute data master (handler 0x73e2) gets it.
    Grows as the handler names what it needs."""
    ent = ring_ent(2)
    cmd = HEAP_SCRATCH + 0x4000
    ctx = HEAP_SCRATCH + 0x8000
    useq = HEAP_SCRATCH + 0xc000
    stamp = HEAP_SCRATCH + 0xd000
    return job_compute_on(2) + [
        "heap %#x 0x2" % ent,                       # entry: data master 2 (compute)
        # queue +0x20 / +0x38: copied into the slot; 0x12924 sets the slot's bit
        # in mask arrays 0x68fa0+0x80+16*[+0x20] and +0xc0+16*[+0x38]
        "heap %#x %#x" % (HEAP_SCRATCH + 0x20, int(os.environ.get("XD_Q20", "2"), 0)),
        "heap %#x %#x" % (HEAP_SCRATCH + 0x38, int(os.environ.get("XD_Q38", "1"), 0)),
        # queue +0x30 = 1: the compute handler (0x7780) takes the slot's unit
        # mask from channel word +0x6c (else +0x70 + 4*[Q+0x34], zero here)
        "heap %#x %#x" % (HEAP_SCRATCH + 0x30, int(os.environ.get("XD_Q30", "1"), 0)),
        # queue +0x44: hardware unit mask (A10 queue +0x44 too); the pick
        # 0x13ac0 needs channel bits & Q+0x44 & slot unit mask
        "heap %#x 0x1" % (HEAP_SCRATCH + 0x44),
        "heap %#x %#x" % (cmd + 0x14, fw_va(ctx)),   # cmd: context state (0x74 bytes; A10 too)
        # context state +0x00: pointer to a fence word compared with +0x08
        # after completion (0x65f6); +0x64 links the next block (0 = end)
        "heap %#x %#x" % (ctx, fw_va(HEAP_SCRATCH + 0xe000)),
        # queue context chain read by 0x6bf4: Q+8 -> S, S+4 -> T2, T2+4 -> T3
        "heap %#x %#x" % (HEAP_SCRATCH + 0x0008, fw_va(HEAP_SCRATCH + 0x9000)),
        "heap %#x %#x" % (HEAP_SCRATCH + 0x9004, fw_va(HEAP_SCRATCH + 0xa000)),
        # S+0x08: where the post-completion path (0x65f6) stores the value of
        # the command's +0x284 record (a per-context "last completed" word)
        "heap %#x %#x" % (HEAP_SCRATCH + 0x9008, fw_va(HEAP_SCRATCH + 0xf000)),
        "heap %#x %#x" % (HEAP_SCRATCH + 0xa004, fw_va(HEAP_SCRATCH + 0xb000)),
        # microsequence ("SKU commands", interpreter 0xd694; cmd+0x1e8 pointer,
        # +0x1ec size as on the A10). Op word: bits 0-5 opcode, bits 28-31 = 2
        # for an immediate operand. Test program:
        #   op 14 (store 32 bits): [op] [address] [value]       -> stamp+0
        #   op 43 (finalize, 0x20 bytes): retires the command through
        #         0x13814 and stores [+0x10] at address [+0x0c]  -> stamp+4
        "heap %#x %#x" % (cmd + 0x1e8, fw_va(useq)),
        "heap %#x 0x2c" % (cmd + 0x1ec),
        "heap %#x 0x2000000e %#x 0x11111111" % (useq, fw_va(stamp)),
        "heap %#x 0x2b 0x0 0x0 %#x 0x22222222 0x0 0x0 0x0" % (useq + 0xc, fw_va(stamp + 4)),
        # cmd+0x26c: completion stamp record (0x18 bytes, written after the
        # command retires, 0x6a3c): +0x0 address, +0x8 (= cmd+0x274) value,
        # +0xc flags. The A10's host stamp too (+0x26c address, +0x274
        # value). Bits 8-14 of the value also pick the scheduling entry at
        # bind, so they stay 0 here (entry 0).
        "heap %#x %#x 0x0 0x33000033 0x0" % (cmd + 0x26c, fw_va(stamp + 8)),
    ]


def fbits(x):
    """IEEE single-precision bits of x."""
    return struct.unpack("<I", struct.pack("<f", x))[0]


def shader_store(addr, value):
    """A G10 program that stores one 32-bit word, built from Apple's compiler
    output (scripts/host/g10-compile.py on 'out[tid] = 0x12345678'):
    52 RR imm32 = mov 32-bit immediate (RR = register * 2), 45 11 00 01 00 c0
    = device store r2 -> [r0:r1] (address from GPRs), 12 00 = wait for the
    store, 08 01 = stop."""
    mov = lambda reg, imm: bytes([0x52, 2 * reg]) + struct.pack("<I", imm)
    return (mov(0, addr & 0xffffffff) + mov(1, addr >> 32) + mov(2, value)
            + bytes.fromhex("45 11 00 01 00 c0  12 00  08 01"))


def cdm_stream(shader_off, regs=2, threads=1, group=1):
    """CDM control stream for one direct dispatch of 1x1x1 threads (iOS
    performEnqueueKernel / emitComputeProgramVariantAndArguments):
    launch {header, preamble offset | register chunks << 2, total threads
    x/y/z, threadgroup size x/y/z}, 0xc0000160 after the launch,
    0x80000000 ends the stream (ComputeContext::endComputePass). Header 3 =
    no shared memory, no uniforms, no textures."""
    assert shader_off % 64 == 0
    hdr = int(os.environ.get("XD_HDR", "3"), 0)    # 0x13: uniforms (bits 8:4)
    prog = int(os.environ.get("XD_CDM_PROG", "0"), 0) or shader_off   # tripwire tests
    launch = [hdr, prog | (regs & 0xf) << 2, threads, 1, 1, group, 1, 1]
    return struct.pack("<10I", *launch, 0xc0000160, 0x80000000)


DISPATCH_MAGIC = 0xc0de600d

# Apple's compiler output (g10-compile.py) for
#   kernel void k1(device uint *out [[buffer(0)]], uint tid [[thread_position_in_grid]])
#   { out[tid] = 0x600dc0de + tid; }
# It reads the buffer address from u0:u1.
KERNEL_K1 = bytes.fromhex("e2061004 d200dec00d60 0e1086c01500 c2000000 c2020200"
                          "0e00c0c61a02 451100010 0c0 1200 0801".replace(" ", ""))


def g10_mov(reg, imm):
    """52 RR imm32: 32-bit immediate into register reg (RR = reg * 2)."""
    return bytes([0x52, 2 * reg]) + struct.pack("<I", imm)


def g10_uload(dest, count, base=0, extra=0):
    """The preamble's uniform load (ESLStateLoadEncoderGen1::
    addIndirectUniformDMA, offset 0): 8 bytes, 0x1b (0x3b for dest >= 0x80)
    | dest << 9 | count << 21 (32 = 0) | base register << 27, from the
    64-bit address in that register pair. XD_ULD_EXTRA ORs in more bits
    (0x40 = bit 16 of the driver's register spec, 0x80 its flag)."""
    w = (0x1b if dest < 0x80 else 0x3b) | (dest & 0x7f) << 9 | (count & 0x1f) << 21 | base << 27 | extra
    return struct.pack("<Q", w)


def g10_launch_main(off, chunks=1, mode=0):
    """The 8-byte word finish() emits first (ESLStateLoadEncoderGen1 +0x60,
    built by the ProgramVariantESLState constructor at 0x209ec8264):
    0xf | register chunks << 4 (16 = 0) | 1 << 16 | mode << 36 | main
    shader offset >> 6 << 38. Starts the per-thread main shader; the state
    program then stops (08 01)."""
    assert off % 64 == 0
    return struct.pack("<Q", 0x1000f | (chunks & 0xf) << 4 | (mode & 3) << 36 | (off >> 6) << 38)


G10_WAIT = bytes.fromhex("3800")      # what finish() emits before the jump
G10_PIXEL_END = bytes.fromhex("090200000000f0ff")   # ends every fragment shader (Apple's compiler)


def g10_frag_launch(off, chunks=2):
    """Fragment launch word of a background/end-of-tile state program, as
    captured from iOS (e.g. 0x00000e71_0009012f): the compute launch word
    plus bits 8, 19 and 32; mode 3; main shader offset >> 6 << 38."""
    assert off % 64 == 0
    return struct.pack("<Q", 0xf | (chunks & 0xf) << 4 | 1 << 8 | 1 << 16 | 1 << 19 | 1 << 32
                       | 3 << 36 | (off >> 6) << 38)
G10_STOP = bytes.fromhex("0801")
# Render-target formats, from iOS captures (f-*: the same draw into each
# format): image descriptor word 0 (byte 0 = layout 0x0a twiddled / 0x02
# linear | format bits 6-7, byte 1 = format, byte 2 = channel order), the
# tile store a fragment shader ends with (after `48 00 c2 00 48 0c 00 00`
# packs f16 r0 = (R, G), r1 = (B, A)) and the one the clear shader uses
# (f32 r0..r3). Tile store byte 6 low nibble: bit 0 = 10-bit target, bit 1 =
# f32 source. BGR10A2 = the framebuffer's XRGB2101010 (B bits 0-9).
# Also per format in iOS's end-of-tile/background data block: the PBE state
# word at +0x238/+0x498, the background state word at +0x64c and the
# background's descriptor word 0 at +0x4c0.
# Descriptor word 0 (AGXMetalA11 PBEStateEncoderGen4::StateFields): bits
# 0-3 layout/flags, 5-11 format code (40 BGRA8, 50 RGBA16F, 38 BGR10A2),
# 12-14, then three 2-bit channel selects at bits 15-16, 17-18, 19-20 (0 R,
# 1 G, 2 B, 3 A / constant) for output channels 0-2,
# alpha select at bits 21-22 (same code, the driver's table at 0x209f70af0:
# A -> 3), width - 1 at bit 23, height - 1 at bit 37. iOS's captured words select
# (2, 2, 0); with our tile (channels in order R, G, B, A from byte 0, PBE
# selector 0) the right selects are (2, 1, 0) for BGRA / BGR10A2 and (0, 1,
# 2) for RGBA.
PBE_FMT = {
    "bgra8":   (0xfb63050a, "090200000000f0ff", "090200000000f2ff", 0x83, 0x10020300, 0x1fe3050a),
    "rgba8":   (0xfb72050a, "090200000000f0ff", "090200000000f2ff", 0x83, 0x10020300, 0x1ff2050a),
    "bgr10a2": (0xfb6304ca, "090000000000f1ff", "090000000000f3ff", 0x93, 0x10021300, 0x1fe304ca),
    "rgba16f": (0xfb44464a, "890000000000f0ff", "090200000000f2ff", 0x8c, 0x10020c00, 0x1ff2464a),
}
G10_PACK_F16 = bytes.fromhex("4800c200480c0000")    # Apple's compiler, before the 8/10-bit tile store


def fmt3d():
    return os.environ.get("XD_3D_FMT", "bgra8")


def f16(x):
    return struct.unpack("<H", struct.pack("<e", x))[0]


def colour_pixel_shader(rgba):
    """A fragment main returning a constant colour, as Apple's compiler emits
    it (capture fc-a: half4(0.25, 0.5, 0.75, 1) -> 52 00 3800_3400, 52 02
    3c00_3a00, 48 00 c2 00 48 0c 00 00, tile store, stop)."""
    r, g, b, a = (f16(v) for v in rgba)
    return (g10_mov(0, r | g << 16) + g10_mov(1, b | a << 16) + G10_PACK_F16
            + bytes.fromhex(PBE_FMT[fmt3d()][1]) + G10_STOP)


def clear_pixel_shader(rgba):
    """The background (clear) pixel shader: r0..r3 = the colour as f32 (iOS
    moves them from uniforms with 42 xx), f32 tile store, stop."""
    return (b"".join(g10_mov(i, fbits(v)) for i, v in enumerate(rgba))
            + bytes.fromhex(PBE_FMT[fmt3d()][2]) + G10_STOP)


# iOS's driver objects (captured, .cache/ios-capture/all200): agc.background
# (the clear: four colour outputs, pixel end) and agc.eot (the PBE store).
AGC_CLEAR = bytes.fromhex("42000400 42020600 42040800 42060a00 090200000000f2ff 0801".replace(" ", ""))
AGC_EOT = bytes.fromhex("02000400 710100410074 0801".replace(" ", ""))
EOT_PAGE, EOT_HEAP = 16, 0x1b0000      # GPU data page / heap page of the end-of-tile data block
PBE_PAGE, PBE_HEAP = 17, 0x1b4000      # and of the 64x64 render target the end-of-tile program stores
RGN_PAGE, RGN_HEAP = 18, 0x1bc000      # a hand-made macro-tile array + region headers (XD_3D_RGN_FILL)
FB3D_L1 = 0x1b8000                     # L1 table for the framebuffer in 3D jobs (0x15c000 maps VA 0 there; 0x160000-0x1a0000 are the preempt buffers)


def g10_jump(off):
    """finish()'s jump to the main shader: 40 c0 + 32-bit offset from USC_BASE."""
    return bytes.fromhex("40c0") + struct.pack("<I", off)


def job_dispatch(heap_pa):
    """compute2 plus a real compute start: GPU page tables (context 0) map a
    shader page at USC_BASE and a stream page and an output page at
    GPU_DATA_VA; the microsequence is iOS's compute program without the
    timestamps: op 14 (stamp+0xc = 0x11111111, program started), op 41
    (CDM start, 0x48 bytes, handler 0xed3a), op 1 0x101 (wait for compute
    done), op 14 (stamp+0 = 0x44444444), op 43 (finalize, stamp+4). The
    shader stores DISPATCH_MAGIC at GPU_DATA_VA + 0x4000 = heap GPU_BUFFER:
    the first proof the GPU core runs code."""
    leaf = int(os.environ.get("XD_PTE", "1"), 0)       # leaf PTE low bits
    regs = int(os.environ.get("XD_REGS", "2"), 0)      # launch register chunks
    shader_off = 0x100
    cmd = HEAP_SCRATCH + 0x4000
    useq = HEAP_SCRATCH + 0xc000
    stamp = HEAP_SCRATCH + 0xd000
    misc = HEAP_SCRATCH + 0x10000       # op 41's counter (u64 = 1) and zero words
    stream_va, out_va = GPU_DATA_VA, GPU_DATA_VA + GPU_PAGE
    if "XD_OUT_VA" in os.environ:                       # kernel output elsewhere (job_fb)
        out_va = int(os.environ["XD_OUT_VA"], 0)
    code, data, threads, group = program(os.environ.get("XD_SHADER", "store"), shader_off, out_va)
    stream = cdm_stream(shader_off, regs, threads, group)
    # block +8 (GPU+0x14000): with the stream end there the CDM read from
    # +0x28 on until it faulted; XD_CDM8=end restores that
    cdm8 = stream_va + len(stream) if os.environ.get("XD_CDM8") == "end" else stream_va
    op41 = [0x29, fw_va(cmd + 0x18), fw_va(cmd + 0x68),
            fw_va(misc + 0x100),     # +0x0c: launch records, 0x18 bytes per channel;
            0x5a5a,                  #        after the start entry[ch] = {0, 1, +0x10}
            0,                       # +0x14: GPU+0x10200 bits 8+ (cmd+0x10)
            0, 0,                    # +0x1c: GPU+0x10200 bits 0-5 (context)
            0, 0, 0,
            fw_va(misc + 0x10),      # +0x2c: must point to 0 (else 0x104e0)
            0, 0,
            fw_va(misc + 0x10),      # +0x38: kill flag (cmd+0x2bc in iOS), 0 = run
            0, 0,                    # +0x3c: u64 sequence, must be below *(+0x44)
            fw_va(misc)]             # +0x44: -> u64 counter
    prog = ([0x2000000e, fw_va(stamp + 0xc), 0x11111111] + op41 + [0x101]
            + [0x2000000e, fw_va(stamp), 0x44444444])
    if os.environ.get("XD_CD_END", "ios") == "ios":
        # iOS's tail (encoder 0xfffffff006b944d4): op 42 CDM end (op 41's
        # launch records, +0x10, cmd+0x10, zero word, +0x34, kill flag; the
        # stamp address and value; the address after the op), op 0x18 (end
        # of program, retires the command). With op 43 (XD_CD_END=43, what
        # every lab job used) the kernel driver's second compute command on
        # the same firmware boot was consumed but never started.
        off42 = 4 * len(prog)
        prog += [0x2a, fw_va(misc + 0x100), 0x5a5a, 0, fw_va(misc + 0x10), 0, 0,
                 fw_va(stamp + 4), 0x22222222, fw_va(useq + off42 + 0x2c), fw_va(misc + 0x10),
                 0x40000018]
    else:
        prog += [0x2b, 0, 0, fw_va(stamp + 4), 0x22222222, 0, 0, 0]
    keep = [x for x in job_compute2()
            if not x.startswith(("heap %#x " % (cmd + 0x1e8), "heap %#x " % (cmd + 0x1ec),
                                 "heap %#x " % useq, "heap %#x " % (useq + 0xc)))]
    return keep + [
        "heap %#x %#x" % (cmd + 0x1e8, fw_va(useq)),
        "heap %#x %#x" % (cmd + 0x1ec, 4 * len(prog)),
        "heap %#x %s" % (useq, " ".join("%#x" % w for w in prog)),
        "heap %#x 0x1 0x0" % misc,
        # cmd+0x68: the CDM block op 41 programs: +0 -> GPU+0x14020 (stream
        # start), +8 -> GPU+0x14000 (here the stream end), +0x10.. one u64
        # per cluster -> GPU+0x118d0
        "heap %#x %#x %#x" % (cmd + 0x68, stream_va & 0xffffffff, stream_va >> 32),
        "heap %#x %#x %#x" % (cmd + 0x70, cdm8 & 0xffffffff, cdm8 >> 32),
        "heap %#x %s" % (GPU_STREAM, words_of(stream)),
    ] + poke_blob(GPU_SHADER + shader_off, code) \
      + [x for off, blob in data for x in poke_blob(GPU_BUFFER + off, blob)] + gpu_map(heap_pa, USC_BASE, GPU_SHADER, GPU_L1A, GPU_L2A, leaf) \
      + gpu_map(heap_pa, stream_va, GPU_STREAM, GPU_L1B, GPU_L2B, leaf) \
      + gpu_map(heap_pa, GPU_DATA_VA + GPU_PAGE, GPU_BUFFER, GPU_L1B, GPU_L2B, leaf) \
      + gpu_map(heap_pa, STATE_BASE, GPU_BUFFER, GPU_L1C, GPU_L2C, leaf) \
      + fill_l2(heap_pa, GPU_L2A, {0}, leaf) + fill_l2(heap_pa, GPU_L2B, {0, 1}, leaf)


UBLOCK = 0x3f00     # output-page offset of the uniform block the preamble loads
XD_DATA_HEAP = 0x3800000             # xdtest's larger buffers: heap pages from here,
XD_DATA_VA = GPU_DATA_VA + 2 * GPU_PAGE   # mapped from here (after stream, output)

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def sections_of(d):
    """{(segname, sectname): bytes} of a Mach-O (a GPU object from g10-compile.py)."""
    ncmds = struct.unpack_from("<I", d, 16)[0]
    off, out = 32, {}
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", d, off)
        if cmd == 0x19:
            for j in range(struct.unpack_from("<I", d, off + 64)[0]):
                so = off + 72 + 80 * j
                sect = d[so:so + 16].rstrip(b"\0").decode()
                seg = d[so + 16:so + 32].rstrip(b"\0").decode()
                _, sz, fo = struct.unpack_from("<QQI", d, so + 32)
                out[(seg, sect)] = d[fo:fo + sz]
        off += size
    return out

# The phone's framebuffer (/proc/iomem): XRGB2101010, 1125 x 2346 visible,
# stride 4544 bytes = 1136 pixels (the reserved range is 4544 * 2346 bytes;
# simpledrm's 4500 is wrong and shears every row by 11 pixels).
# The display scans out the whole panel, 1125 x 2436 from 0x8b1624000 (m1n1:
# "fb init: 1125x2436 (30) [s=1136] @0x8b1624000"); m1n1 hides the notch by
# handing Linux only rows 90.. ("Hiding notch, 1125x2436 -> 1125x2346 (+90)").
# XD_FB=full (default) renders into the whole scanout buffer, including the
# areas left and right of the notch; XD_FB=linux into Linux's part. Both end
# at 0x8b20b2700.
if os.environ.get("XD_FB", "full") == "linux":
    FB_PA, FB_H = 0x8b1687d80, 2346
else:
    FB_PA, FB_H = 0x8b1624000, 2436
FB_W = 1136                           # stride in pixels: one thread each
FB_VA = 0x1800000000
FB_L1 = 0x15c000                      # heap offsets of its page tables (free in
FB_L2 = 0x10d000                      # compute jobs): one L1, 1 KiB L2s from here


def job_fb(heap_pa):
    """The first GPU-drawn image: a compiled compute kernel (XD_FB_KERNEL: scripts/host/kernels/<name>.metal, built
    with g10-compile.py) runs one thread per pixel and writes the colour
    straight into the framebuffer, mapped at FB_VA. job_dispatch does the
    rest (state program, CDM stream, microsequence)."""
    name = os.environ.get("XD_FB_KERNEL", "fbpattern")   # fbpattern, fbtriangle
    obj = os.path.join(REPO, ".cache", "frag", "%s.g10p.obj" % name)
    if not os.path.exists(obj):
        sys.exit("ERROR: compile it first: scripts/host/g10-compile.py "
                 "scripts/host/kernels/%s.metal %s -o .cache/frag/%s.g10p" % (name, name, name))
    code = sections_of(open(obj, "rb").read())[("__TEXT", "__text")]
    pa0 = FB_PA & ~(GPU_PAGE - 1)
    rows = int(os.environ.get("XD_FB_ROWS", str(FB_H)), 0)
    os.environ.update({"XD_SHADER": "kernel", "XD_KERNEL": code.hex(),
                       "XD_THREADS": str(FB_W * rows), "XD_GROUP": os.environ.get("XD_GROUP", "375"),
                       "XD_MAIN_CHUNKS": os.environ.get("XD_MAIN_CHUNKS", "3"),
                       "XD_OUT_VA": hex(FB_VA + (FB_PA - pa0))})
    return job_dispatch(heap_pa) + fb_map(heap_pa, FB_L1, rows)


XDTEST = {}


def xdtest_case():
    """The XD_TEST kernel of tools/re/g10test.py (default t_fma), compiled by
    x-droid's compiler (docs/MESA-G10.md; XD_TEST_APPLE=1: Apple's, if it
    has no preamble; XD_TEST_BIN=FILE: that binary), its random inputs as g10test makes them, and the
    output the emulator (tools/re/g10emu.py) computes for that binary."""
    if XDTEST:
        return XDTEST
    sys.path.insert(0, os.path.join(REPO, "tools", "re"))
    import random as _random
    import g10emu
    import g10test
    from g10isa import g10_len
    name = os.environ.get("XD_TEST", "t_fma")
    test = [t for t in g10test.TESTS if t[0] == name]
    if not test:
        sys.exit("ERROR: XD_TEST: no test %r in tools/re/g10test.py" % name)
    name, types, body, opts = test[0]
    if os.environ.get("XD_TEST_APPLE") == "1":
        code = g10test.apple_binary(name, g10test.metal_source(name, types, body))
        if g10emu.main_offset(code, g10_len):
            sys.exit("ERROR: Apple's %s has a preamble (not supported here)" % name)
    elif os.environ.get("XD_TEST_BIN"):     # a binary file (hand-edited variants)
        code = open(os.environ["XD_TEST_BIN"], "rb").read()
    else:
        code = g10test.our_binaries([test[0]])[name]
        if isinstance(code, str):
            sys.exit("ERROR: x-droid's compiler: %s" % code)
    bufs = g10test.gen_inputs(types, opts, _random.Random(name))
    if sum((len(b) + GPU_PAGE - 1) // GPU_PAGE for b in bufs) > 126:
        sys.exit("ERROR: %s: buffers larger than the lab's data window (2 MiB)" % name)
    XDTEST.update(name=name, code=code, bufs=bufs, threads=g10test.N,
                  expect=g10test.run(code, bufs), types=types, opts=opts, g10test=g10test)
    return XDTEST


def job_xdtest(heap_pa):
    """A g10test.py kernel on the GPU (stage 2 of docs/MESA-G10.md): the
    dispatch job with that main program and its buffers in the output page,
    buffer i at +0x1000 * i (its address in uniforms 2i, 2i + 1, which the
    state program loads from UBLOCK), XD_THREADS = 64 in XD_GROUP (64)
    threads per group, XD_MAIN_CHUNKS register chunks (16 = all 128; more than the
    kernel needs only costs occupancy). After the run `try` compares the
    output buffer with the emulator's."""
    case = xdtest_case()
    bufs = case["bufs"]
    out_va = GPU_DATA_VA + GPU_PAGE
    os.environ.update({"XD_SHADER": "kernel", "XD_KERNEL": case["code"].hex(),
                       "XD_THREADS": str(case["threads"]),
                       "XD_GROUP": os.environ.get("XD_GROUP", "64"),
                       "XD_MAIN_CHUNKS": os.environ.get("XD_MAIN_CHUNKS", "16"),
                       "XD_ULD_COUNT": str(2 * len(bufs))})
    lines = job_dispatch(heap_pa)
    if all(len(b) <= 0xf00 for b in bufs) and len(bufs) <= 4:
        # the original layout: every buffer in the output page
        lines += ["heap %#x %s" % (GPU_BUFFER + o, " ".join(["0x0"] * 32))
                  for o in range(0, len(bufs[0]), 128)]
        for i, b in enumerate(bufs[1:], 1):
            lines += poke_blob(GPU_BUFFER + 0x1000 * i, bytes(b))
        vas = [out_va + 0x1000 * i for i in range(len(bufs))]
        XDTEST["out_heap"] = GPU_BUFFER
    else:
        # larger buffers (the register-heavy kernels: up to 40 KiB): pages
        # of their own from heap XD_DATA_HEAP on, mapped at XD_DATA_VA on
        # (the stream's L2 table, after fill_l2's spare pages, which these
        # mappings replace), the output buffer zeroed
        leaf = int(os.environ.get("XD_PTE", "1"), 0)
        vas, cursor = [], 0
        for i, b in enumerate(bufs):
            npages = (len(b) + GPU_PAGE - 1) // GPU_PAGE
            heap_off, va = XD_DATA_HEAP + cursor, XD_DATA_VA + cursor
            for k in range(npages):
                lines += gpu_map(heap_pa, va + k * GPU_PAGE, heap_off + k * GPU_PAGE,
                                 GPU_L1B, GPU_L2B, leaf)
            if i == 0:
                lines += ["heap %#x %s" % (heap_off + o, " ".join(["0x0"] * 32))
                          for o in range(0, len(b), 128)]
                XDTEST["out_heap"] = heap_off
            else:
                lines += poke_blob(heap_off, bytes(b))
            vas.append(va)
            cursor += npages * GPU_PAGE
        assert XD_DATA_VA - GPU_DATA_VA + cursor <= 128 * GPU_PAGE, "buffers past the L2 table"
    ublock = struct.pack("<%dQ" % len(vas), *vas)
    return lines + poke_blob(GPU_BUFFER + UBLOCK, ublock)


def xdtest_check():
    """Read the output buffer back and compare it with the emulator's."""
    case = xdtest_case()
    n = len(case["bufs"][0])
    at = case.get("out_heap", GPU_BUFFER)
    _, out = run("dd if=%s/heap bs=4096 skip=%d count=%d 2>/dev/null | head -c %d | od -An -v -tx1"
                 % (DBG, at // 4096, (n + 4095) // 4096, n), timeout=600, quiet=True)
    got = bytes(int(x, 16) for x in out.split())[:n]
    g = case["g10test"]
    # hw_ulp: the GPU's rcp/rsqrt/log2/exp2 are within 2 ulp of the exact
    # results the emulator computes (Apple's binaries give the same GPU values)
    opts = dict(case["opts"])
    opts["ulp"] = max(opts.get("ulp", 0), opts.get("hw_ulp", 0))
    ok, why = (False, "read %d of %d bytes" % (len(got), n)) if len(got) != n else \
        g.compare(case["types"], opts, case["expect"], got)
    verdict = "MATCHES THE EMULATOR" if ok else "differs: %s" % why.replace("Apple", "emulator") \
        .replace("ours", "GPU")
    print("xdtest %s (%d bytes of code, %d threads): %s" % (
        case["name"], len(case["code"]), case["threads"], verdict))
    say("GPU kernel %s: %s" % (case["name"], "OK" if ok else "DIFFERS"))


def fb_map(heap_pa, l1, rows=FB_H):
    """Map the framebuffer (rows from the top) at FB_VA through the L1 table
    at heap offset l1 and 1 KiB L2 tables from FB_L2. The PA's offset in its
    16 KiB page is kept: the first pixel is at FB_VA + (FB_PA & 0x3fff)."""
    pa0 = FB_PA & ~(GPU_PAGE - 1)
    npages = (FB_PA - pa0 + FB_W * 4 * rows + GPU_PAGE - 1) // GPU_PAGE
    leaf = int(os.environ.get("XD_PTE", "1"), 0)
    i0 = (FB_VA >> 30) & 0x3ff
    w = ["heap %#x %#x" % (HEAP_GPU_ROOT + 4 * i0, (((heap_pa + l1) >> 12) << 4) | 1)]
    for t in range((npages + 127) // 128):
        l2 = FB_L2 + 0x400 * t
        l1e = (heap_pa + l2) | 3
        w.append("heap %#x %#x %#x" % (l1 + 8 * (((FB_VA >> 21) & 0x1ff) + t), l1e & 0xffffffff, l1e >> 32))
        ents = [(pa0 + GPU_PAGE * (128 * t + k)) | leaf for k in range(min(128, npages - 128 * t))]
        w += poke_blob(l2, struct.pack("<%dQ" % len(ents), *ents))
    return w


def program(name, off, out_va):
    """(shader bytes at USC offset off, [(output-page offset, bytes)],
    threads, threadgroup size) for XD_SHADER=name:
    store   the hand-made store (session 12): out[0] = DISPATCH_MAGIC
    uload   preamble loads u0:u1 from out+UBLOCK (= out_va + 0x40) through
            STATE_BASE, waits,
            stores 0xc0de6001 through [u0:u1]: tests the uniform load
    kernel  state program: load u0:u1 = out_va, start Apple's compiled k1
            (or XD_KERNEL hex) at off + 0x200 per thread, stop:
            out[i] = 0x600dc0de + i for XD_THREADS threads (default 1) in
            groups of XD_GROUP (XD_START=jump: session 12's branch, one lane)"""
    uload = g10_uload(0, int(os.environ.get("XD_ULD_COUNT", "2"), 0), 0,
                      int(os.environ.get("XD_ULD_EXTRA", "0"), 0))
    # uniform block at output page +UBLOCK, seen through STATE_BASE
    pre = g10_mov(0, UBLOCK // 4) + g10_mov(1, 0) + uload + G10_WAIT
    if name == "store":
        return shader_store(out_va, DISPATCH_MAGIC), [], 1, 1
    if name == "uload":
        code = (pre + g10_mov(0, 0xc0de6001) + bytes.fromhex("45 01 00 09 00 c0  12 00")
                + G10_STOP)
        return code, [(UBLOCK, struct.pack("<QQ", out_va + 0x40, 0))], 1, 1
    if name == "kernel":
        threads = int(os.environ.get("XD_THREADS", "1"), 0)
        group = int(os.environ.get("XD_GROUP", str(min(threads, 32))), 0)
        main = off + 0x200
        if os.environ.get("XD_START", "word") == "jump":     # session 12: one lane only
            code = pre + g10_jump(main)
        else:
            code = (g10_mov(0, UBLOCK // 4) + g10_mov(1, 0) + uload
                    + g10_launch_main(main, int(os.environ.get("XD_MAIN_CHUNKS", "1"), 0),
                                      int(os.environ.get("XD_MAIN_MODE", "0"), 0))
                    + G10_STOP)
        kern = bytes.fromhex(os.environ["XD_KERNEL"]) if "XD_KERNEL" in os.environ else KERNEL_K1
        code = code + b"\0" * (0x200 - len(code)) + kern
        return code, [(UBLOCK, struct.pack("<QQ", out_va, 0))], threads, group
    sys.exit("ERROR: XD_SHADER must be store, uload or kernel")


def fill_l2(heap_pa, l2, used, leaf):
    """Map the rest of an L2 table's 2 MiB to a zeroed spare page: the
    first dispatch faulted at 0x15_0000_8000 (GPU+0x17044 = VA >> 8),
    past the stream, so the CDM reads ahead."""
    if os.environ.get("XD_FILL", "1") == "0":
        return []
    e = (heap_pa + GPU_SPARE) | leaf
    return ["heap %#x %s" % (l2 + 8 * i, "%#x %#x" % (e & 0xffffffff, e >> 32))
            for i in range(128) if i not in used]


def vdm_base(addr):
    """XD_VDM_FMT=swap (default): word 0 = address bits 39:32, word 1 = bits
    31:0, the split G10's stream tokens use; plain: a normal u64."""
    fmt = os.environ.get("XD_VDM_FMT", "swap")
    return addr if fmt == "plain" else (addr & 0xffffffff) << 32 | addr >> 32


TA_SLOT = int(os.environ.get("XD_TA_SLOT", "1"), 0)
PREEMPT1, PREEMPT2 = 20, 28        # data-window page indices of the two preempt buffers
MTILE_PAGE, VHEAP_PAGE, MTILE_HEAP = 36, 38, 0x1c0000   # PB macro-tile array (32 KiB) + VHEAP
TA_BIG_TPC, TA_BIG_RGN, TA_BIG_PAGES, TA_BIG_HEAP = 40, 48, 8, 0x3800000   # XD_TA_BIG


def pm_slot_block(heap_va, pages, pl_va):
    """The 0x88-byte parameter-buffer slot block (TA command +0x20, put in
    fw table 0x8dd30[cmd+0x18] by the TA handler; 0x170d2 loads it into the
    parameter manager when a data master switches to the slot: +0x1c/+0x20
    -> 0x144a8/ac (TA) or 0x144d8/dc (3D), +0x28, +0x44, +0x58/+0x5c).
    Guessed from iOS's kernel init (0xfffffff006b9fe7c) and M1's buffer
    Info shifted by 4: page list at +0x1c, size +0x24, counts +0x28/+0x44,
    heap base +0x58; cur_id = -1 at +0xc."""
    b = bytearray(0x88)
    struct.pack_into("<i", b, 0xc, -1)
    struct.pack_into("<QII", b, 0x1c, pl_va, 4 * pages, pages)
    # iOS (0xfffffff006b9fe7c): +0x44 = 0xffffffff, +0x58 = 0, +0x28 = pages added
    # +0x44 = index of the last valid page-list entry (the manager pops from
    # it; iOS starts at -1 = empty and raises it as pages are added: with -1
    # it read entry 0x3fffff, with `pages` it read one past the end)
    struct.pack_into("<I", b, 0x44, int(os.environ.get("XD_PM_44", str(pages - 1)), 0))
    struct.pack_into("<Q", b, 0x58, int(os.environ.get("XD_PM_58", "0"), 0))
    # iOS also sets +0x60 = the firmware address of another buffer (fragment
    # retirement 0x3422 compares [[+0x60]] with +0: filled in by the caller,
    # see job_ta), +0x74 = 1, +0x78/+0x7c = two block counts << 5
    struct.pack_into("<III", b, 0x74, 1, pages << 5, pages << 5)
    return bytes(b)


# iOS's one-triangle draw (capture v-draw64all: Metal vmain/fmain, 64x64),
# a Rogue VDM control stream (Mesa csbgen/rogue/vdm.xml) whose PPP_STATE
# blocks point at plain Rogue PPP state words (ppp.xml), as on the A10:
DRAW_VS_PROG, DRAW_FS_PROG, DRAW_VMAIN, DRAW_FMAIN = 0x600, 0x640, 0x700, 0x800
# XD_DRAW_OURS=1: the vertex and fragment mains from x-droid's compiler
# (scripts/host/build-lab-shaders.sh: the GLSL twins of kernels/*.metal),
# everything else as for Apple's; they may be longer, so they sit higher in
# the USC page (free from 0x900 on)
if os.environ.get("XD_DRAW_OURS") == "1":
    DRAW_VMAIN, DRAW_FMAIN = 0x1000, 0x2000


def ours_programs(vmain, fmain):
    """XD_DRAW_OURS=1: x-droid's compiler's vertex and fragment mains for
    the current draw mode instead of Apple's (same state, same data)."""
    if os.environ.get("XD_DRAW_OURS") != "1":
        return vmain, fmain
    if not draw_verts():
        sys.exit("ERROR: XD_DRAW_OURS needs XD_DRAW_VERTS (a vertex buffer)")
    vname, fname = (("vcube", "fcol") if cube_on() else ("vcol", "fcol") if vary_on()
                    else ("vtex", "ftex") if tex_on() else ("vbuf", "fconst"))
    d = os.path.join(REPO, ".cache", "frag", "ours")
    try:
        v = open(os.path.join(d, vname + ".vert.bin"), "rb").read()
        f = open(os.path.join(d, fname + ".frag.bin"), "rb").read()
    except OSError:
        sys.exit("ERROR: compile them first: scripts/host/build-lab-shaders.sh")
    if fmt3d() != "bgra8":
        sys.exit("ERROR: XD_DRAW_OURS: our fragment mains store for bgra8 (XD_3D_FMT)")
    assert len(v) <= DRAW_FMAIN - DRAW_VMAIN and len(f) <= 0x1000
    return v, f
# vmain: positions (-0.5,-0.5) (0.5,-0.5) (0,0.5) from the vertex index
AGC_VMAIN = bytes.fromhex(
    "9200003c1e0f8a022000c000d2000038" "00b81e0bca012080810052060000000016" "0a83000000c2001602c30000c0c1008a09"
    "c2000020 8a01c0000020 520400008 03f0119428001114380010940808101418008 01".replace(" ", ""))


# Step 2: our own geometry. XD_DRAW_VERTS="x,y,x,y,..." (NDC, a triangle
# list) or XD_DRAW_VERTS=1 (DEFAULT_VERTS) draws from a vertex buffer with
# Apple's compiled vertex shader scripts/host/kernels/vbuf.metal `vbuf`
# (position = buffer(0)[vertex_id]; build: g10-compile.py
# scripts/host/kernels/vbuf.metal fmain --vertex vbuf -o .cache/frag/vbuf).
# The compiler's code for iOS's capture shader equals the captured vmain byte
# for byte, and iOS runs the same `vbuf` code (capture v-vbuf64); it reads
# buffer(0)'s address from u0:u1 (c2 moves), which the vertex state program
# loads first (see draw_programs).
VERTS_OFF, VERTS_PTR_OFF = 0x1000, 0x3e8   # in the stream page: float2 vertices, their address


def default_verts():
    """A six-pointed star (two triangles) in the middle and a 200x200 px
    square in the top-left corner (two triangles), in NDC for the render
    size (x scaled so the star is regular on the panel)."""
    W, H = render_size()
    ax = H / W
    r = 0.25                                            # star radius in NDC y
    star = []
    for k0 in (90, 270):
        for k in range(3):
            a = math.radians(k0 + 120 * k)
            star += [r * ax * math.cos(a), r * math.sin(a)]
    x0, y0 = -1 + 2 * 60 / W, 1 - 2 * 60 / H
    x1, y1 = x0 + 2 * 200 / W, y0 - 2 * 200 / H
    square = [x0, y0, x1, y0, x0, y1, x1, y0, x1, y1, x0, y1]
    return star + square


# Step 3: per-vertex colour (XD_DRAW_VARY=1): 6 floats per vertex (x, y,
# r, g, b, a) and Apple's compiled scripts/host/kernels/vcol.metal (vcol /
# fcol: one vec4 varying). The draw state is iOS's for that shader pair,
# word for word (capture v-vary64, `capture --vary`): VDM vertex output
# count 8, varying chunk {0x000c0000, 4, 0}, PDS-state chunk {0xc0,
# 0xffff8002, fragment state program, varying block USC offset, 2},
# OUTPUT_SEL 0x08010000, vertex launch with bit 36 set, fragment launch with
# bit 15 set, and the varying block below (G10's counterpart of the A10's
# DOUTI program) in USC memory.
DRAW_VARYING = 0x680                       # USC offset of the varying block
VARYING_VEC4 = bytes.fromhex("050500000c0000001f010100") * 3   # iOS, one vec4 varying


# Step 3b: a texture (XD_DRAW_TEX=1): x, y, u, v per vertex, Apple's
# compiled scripts/host/kernels/vtex.metal (vtex / ftex: uv varying, sample),
# draw state as iOS's (capture v-tex64, `capture --tex`): VDM vertex outputs
# 6, varying chunk 2, PDS-state {0xc0, 0xffff8212, fs, varying block, 2},
# OUTPUT_SEL 0x06010000, vertex launch bit 36 clear, fragment launch bit 15,
# the uv varying block below, and the fragment state program first loads the
# texture state (op 0x17) and the sampler (op 0x13): both words as iOS's,
# only the address replaced. Texture state = iOS's for its 4x4 RGBA8
# texture: 1b44050a (RGBA8, twiddled, width - 1 at bit 27), 00000600
# (height - 1 at bit 41), {w3:w2} = texel address >> 2, then 0, 0; the
# sampler (nearest, clamp) follows at +0x18: 000e0000 00c00780. Texels are
# twiddled: Morton order with the y bit first (iOS's upload, as Orchard
# found on the A10).
VARYING_VEC2 = bytes.fromhex("030300000c0000001d010100") * 3   # iOS, one vec2 varying
TEX_OFF, TEXSTATE_OFF = 0x2000, 0x3000      # in the stream page: texels, texture state + sampler
TEX_LOAD_STATE = 0x00100017                 # iOS's load words (low bits; address at bit 26)
TEX_LOAD_SAMPLER = 0x18100013


def tex_on():
    return os.environ.get("XD_DRAW_TEX", "0") == "1"


# XD_TEX_PATTERN=vivid (default): 16 clearly different colours, row by row;
# =ios: iOS's capture texture (texel (x, y) = 0x10 (x + 1), 0x20 (y + 1),
# 0x5a, 0xff: exact to read back, but too low in contrast to see blocks).
TEX_VIVID = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0),
             (0, 255, 255), (255, 0, 255), (255, 255, 255), (0, 0, 0),
             (255, 128, 0), (128, 0, 255), (255, 128, 192), (128, 255, 0),
             (0, 0, 128), (0, 128, 128), (128, 128, 128), (128, 64, 0)]


def texel(x, y):
    if os.environ.get("XD_TEX_PATTERN", "vivid") == "ios":
        return (0x10 * (x + 1), 0x20 * (y + 1), 0x5a)
    return TEX_VIVID[4 * y + x]


def tex_texels():
    """4x4 RGBA8 texels (texel(x, y), alpha 0xff), stored in Morton order,
    y bit first, as iOS uploads them."""
    out = bytearray(64)
    for y in range(4):
        for x in range(4):
            i = (y & 1) | (x & 1) << 1 | (y & 2) << 1 | (x & 2) << 2
            out[4 * i:4 * i + 4] = bytes(texel(x, y)) + b"\xff"
    return bytes(out)


def default_tverts():
    """A 900x900 px square in the middle of the render, uv 0..1 (v down)."""
    W, H = render_size()
    hx, hy = 900 / W, 900 / H
    tl, tr, bl, br = (-hx, hy, 0, 0), (hx, hy, 1, 0), (-hx, -hy, 0, 1), (hx, -hy, 1, 1)
    return [c for v in (tl, tr, bl, tr, br, bl) for c in v]


# The rotating cube (XD_DRAW_CUBE=1, frame time XD_CUBE_T): buffer = the 4x4
# MVP matrix (column-major, Metal float4x4) then 36 vertices (x y z, r g b a)
# for scripts/host/kernels/vcube.metal (vcube: o.pos = mvp * pos on the GPU;
# fcol). Same draw state as the per-vertex colour (one vec4 varying); its
# launch takes all 16 register chunks (field 0: the matrix needs more than
# one chunk; iOS counts the exact number, more only costs parallelism).
# Back faces are culled with PPP_CTRL bits 0-1 (XD_PPP_CULL; Orchard: cull
# mode there), so the convex cube needs no depth buffer.
CUBE_FACES = [   # (normal axis, sign, colour); vertices CCW seen from outside
    (0, 1, (1, 0, 0)), (0, -1, (0, 1, 1)), (1, 1, (0, 1, 0)),
    (1, -1, (1, 0, 1)), (2, 1, (0, 0, 1)), (2, -1, (1, 1, 0))]


def cube_on():
    return os.environ.get("XD_DRAW_CUBE", "0") == "1"


def mat_mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def cube_mvp(t):
    """Perspective (Metal clip space, z in 0..w) x view (camera 4.5 units
    back) x model (rotations about y and x by t), row-major."""
    W, H = render_size()
    # x scale: the cube's bounding sphere (radius sqrt 3, 4.5 units away)
    # spans 80 % of the render's width; y scale keeps pixels square
    near, far = 1.0, 10.0
    sx = 0.8 * math.sqrt(4.5 ** 2 - 3) / math.sqrt(3)
    proj = [[sx, 0, 0, 0], [0, sx * W / H, 0, 0],
            [0, 0, far / (near - far), near * far / (near - far)], [0, 0, -1, 0]]
    view = [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, -4.5], [0, 0, 0, 1]]
    xr = float(os.environ.get("XD_CUBE_XRATE", "0.7"))     # 1: periodic in 2 pi (anim --loop)
    cy, sy, cx, sx = math.cos(t), math.sin(t), math.cos(xr * t), math.sin(xr * t)
    ry = [[cy, 0, sy, 0], [0, 1, 0, 0], [-sy, 0, cy, 0], [0, 0, 0, 1]]
    rx = [[1, 0, 0, 0], [0, cx, -sx, 0], [0, sx, cx, 0], [0, 0, 0, 1]]
    return mat_mul(proj, mat_mul(view, mat_mul(ry, rx)))


def cube_tris():
    """36 vertices (x, y, z, colour): two CCW triangles per face."""
    out = []
    for ax, sg, col in CUBE_FACES:
        u, v = [(1, 2), (2, 0), (0, 1)][ax]
        def p(a, b):
            q = [0.0, 0.0, 0.0]
            q[ax], q[u], q[v] = sg, a * sg, b
            return q
        quad = [p(-1, -1), p(1, -1), p(1, 1), p(-1, 1)]
        for i in (0, 1, 2, 0, 2, 3):
            out.append((quad[i], col))
    return out


def cube_data(t):
    m = cube_mvp(t)
    data = [m[r][c] for c in range(4) for r in range(4)]          # column-major
    for pos, col in cube_tris():
        data += list(pos) + list(col) + [1.0]
    return data


def vary_on():
    return os.environ.get("XD_DRAW_VARY", "0") == "1" or cube_on()


def default_cverts():
    """default_verts() with a colour per vertex: the star's up triangle red,
    green, blue, its down triangle cyan, magenta, yellow; the square white,
    orange, violet and dark green at its corners (both triangles share them)."""
    v = default_verts()
    pos = [v[i:i + 2] for i in range(0, len(v), 2)]
    R, G, B, C, M, Y = (1, 0, 0), (0, 1, 0), (0, 0, 1), (0, 1, 1), (1, 0, 1), (1, 1, 0)
    W, O, V, D = (1, 1, 1), (1, 0.5, 0), (0.5, 0, 1), (0, 0.4, 0)
    cols = [R, G, B, C, M, Y, W, O, D, O, V, D]   # square: TL, TR, BL / TR, BR, BL
    return [x for p, c in zip(pos, cols) for x in p + list(c) + [1.0]]


def draw_verts():
    """The vertex data (flat floats: x, y per vertex, or x, y, r, g, b, a
    with XD_DRAW_VARY=1) or None for iOS's built-in triangle."""
    v = os.environ.get("XD_DRAW_VERTS", "")
    if not v:
        return None
    if v == "1":
        if cube_on():
            return cube_data(float(os.environ.get("XD_CUBE_T", "0.6")))
        return default_cverts() if vary_on() else default_tverts() if tex_on() else default_verts()
    return [float(x) for x in v.split(",")]


def ta_draw_stream(W, H, tx, ty):
    """The VDM stream of one draw, word for word as iOS's (only addresses
    and USC offsets are ours): 0x20000160; VDM_STATE0 0x48004000
    (vs_data_addr_present) + {2, vertex state-program word, 4}; seven
    PPP_STATE0/1 pointers: varying words {0, 0}, PDS-state pointers 0/1 =
    the fragment program pair {0xffff8002, word} + 0 0, OUTPUT_SEL
    0x04010000, ISP words, region clip + viewport, W clamp + PPP_CTRL
    0x4a0, ISP depth bias/scissor 0; INDEX_LIST0 0x6e440600 (no index
    buffer, topology 6) {count 3, 0, 0, split 0xaa}; then a PPP terminate
    (02000000, clip right/bottom in tiles) and STREAM_TERMINATE."""
    va0 = GPU_DATA_VA                                   # stream page (GPU_STREAM)
    f = fbits
    vk = float(os.environ.get("XD_DRAW_VP_SCALE", "1"))   # viewport scale (a0, m0 pairs): shrink about the centre
    chunks = [
        [0x000c0000, 4 if vary_on() else 2 if tex_on() else 0, 0],   # VARYING0: f32 linear components
        [0x000000c0, 0xffff8212 if tex_on() else 0xffff8002, DRAW_FS_PROG | 1 << 2]
        + ([DRAW_VARYING, 2] if vary_on() or tex_on() else [0, 0]),
        [0x00020000, 0x08010000 if vary_on() else 0x06010000 if tex_on() else 0x04010000],   # OUTPUT_SEL
        [0x0000001f, 0x00040000, 0x002e0f00, 0x0e000000, 0x002e0f00, 0x0e000000],
        [0x00000c00, 0x80000000 | (tx - 1), ty - 1, f(W / 2), f(W / 2 * vk), f(H / 2), f(-H / 2 * vk), 0, f(1.0)],
        [0x00210000, 0x1e3ce508, 0x000004a0 | int(os.environ.get("XD_PPP_CULL", "0"), 0) & 3],   # PPP_CTRL: cull
        [0x00000020, 0],
    ]
    term = [0x02000000, (tx - 1) << 18 | (ty - 1), 0]
    data = b""
    ptrs = []
    base = 0x400
    for c in chunks + [term]:
        ptrs.append((len(c), va0 + base + len(data)))
        data += struct.pack("<%dI" % len(c), *c)
    pp = lambda n, a: [n << 8 | (a >> 32), a & 0xffffffff]
    words = [0x20000160, 0x48004000, 2, DRAW_VS_PROG | 1 << 2,
             8 if vary_on() else 6 if tex_on() else 4]   # vertex outputs
    for n, a in ptrs[:-1]:
        words += pp(n, a)
    verts = draw_verts()
    count = (36 if cube_on() else len(verts) // (6 if vary_on() else 4 if tex_on() else 2)) if verts else 3
    words += [0x6e440600, count, 0, 0, 0xaa] + pp(*ptrs[-1]) + [0xc0000000]
    s = struct.pack("<%dI" % len(words), *words)
    unif = [float(v) for v in os.environ.get("XD_DRAW_FS_UNIF", "").split(",") if v]
    s = s + b"\0" * (0x3c0 - len(s)) + struct.pack("<%df" % len(unif), *unif)
    s = s + b"\0" * (VERTS_PTR_OFF - len(s)) + struct.pack("<Q", va0 + VERTS_OFF)
    s = s + b"\0" * (0x3f8 - len(s)) + struct.pack("<Q", int(os.environ.get("XD_DRAW_FS_U01", "0"), 0))
    s = s + b"\0" * (base - len(s)) + data
    if verts:
        if VERTS_OFF + 4 * len(verts) > GPU_PAGE or len(s) > VERTS_OFF:
            sys.exit("ERROR: too many vertices for the stream page")
        s = s + b"\0" * (VERTS_OFF - len(s)) + struct.pack("<%df" % len(verts), *verts)
    if tex_on():
        ta = va0 + TEX_OFF
        state = struct.pack("<6I", 0x1b44050a, 0x00000600, (ta >> 2) & 0xffffffff, ta >> 34, 0, 0)
        state += struct.pack("<2I", 0x000e0000, 0x00c00780)            # sampler at +0x18
        s = s + b"\0" * (TEX_OFF - len(s)) + tex_texels()
        s = s + b"\0" * (TEXSTATE_OFF - len(s)) + state
    return s


def draw_programs():
    """USC pieces of the draw: vertex state program (launch vmain, 1
    register chunk, mode 1, as iOS's `1f 00 01 00 d0 00 00 00`), fragment
    state program (iOS's `1f 05 09 00 41 00 00 00`, `58 f3 02 00`, stop) and
    the fragment main (XD_DRAW_FS: default r0 = halves (1.0, 0), r1 = 0,
    tile store f16, stop)."""
    vs = struct.pack("<Q", 0x1001f | 1 << 36 | (DRAW_VMAIN >> 6) << 38) + G10_STOP
    fs = (struct.pack("<Q", 0x9051f | (0x8000 if vary_on() or tex_on() else 0) | 1 << 32 | (DRAW_FMAIN >> 6) << 38)
          + bytes.fromhex(os.environ.get("XD_DRAW_FS58", "58f30200")) + G10_STOP)
    # XD_DRAW_FS_U01=address: the fragment state program first loads u0:u1 =
    # that 64-bit value (a buffer address for compiled shaders that write
    # memory, as Apple's compiler expects buffer(0) there) from stream page
    # +0x3f8 with the 0x17 load (2 dwords). NB: 0x17 fills texture state;
    # uniforms come with 0x03 (the Mesa driver's fragment uniforms, 0027).
    if os.environ.get("XD_DRAW_FS_U01"):
        ua = GPU_DATA_VA + 0x3f8
        fs = struct.pack("<Q", (0x400017 & ((1 << 26) - 1)) | (ua >> 2) << 26) + fs
    # XD_DRAW_FS_UNIF="f0,f1,...": the fragment state program first loads
    # u0.. = those floats (from stream page +0x3c0, at most 14 words; 0x17
    # as first written, though uniforms need 0x03: see XD_DRAW_FS_U01)
    if os.environ.get("XD_DRAW_FS_UNIF"):
        n = len(os.environ["XD_DRAW_FS_UNIF"].split(","))
        ua = GPU_DATA_VA + 0x3c0
        fs = struct.pack("<Q", (0x17 | (n & 0x1f) << 21) | (ua >> 2) << 26) + fs
    fmain = bytes.fromhex(os.environ.get("XD_DRAW_FS", "")) or colour_pixel_shader(
        [float(v) for v in os.environ.get("XD_DRAW_COLOR", "1,0,0,1").split(",")])
    vmain = AGC_VMAIN
    extra = []
    if draw_verts():
        name, src, frag = (("vcube", "vcube.metal", "fcol") if cube_on() else ("vcol", "vcol.metal", "fcol")
                           if vary_on() else ("vtex", "vtex.metal", "ftex")
                           if tex_on() else ("vbuf", "vbuf.metal", "fmain"))
        obj = os.path.join(REPO, ".cache", "frag", "%s.vertex.obj" % name)
        if not os.path.exists(obj):
            sys.exit("ERROR: compile it first: scripts/host/g10-compile.py "
                     "scripts/host/kernels/%s %s --vertex %s -o .cache/frag/%s" % (src, frag, name, name))
        vmain = sections_of(open(obj, "rb").read())[("__TEXT", "__text")]
        if vary_on():
            # Apple's fcol = iterate the colour (51 00 01 80 00 00 10 00), f16
            # pack, tile store, stop; compiled for BGRA8, so its store is the
            # 8-bit one: keep the iterate, take pack + store for the target
            # format as colour_pixel_shader does
            fobj = os.path.join(REPO, ".cache", "frag", "%s.fragment.obj" % name)
            fcode = sections_of(open(fobj, "rb").read())[("__TEXT", "__text")]
            fmain = fcode[:8] + G10_PACK_F16 + bytes.fromhex(PBE_FMT[fmt3d()][1]) + G10_STOP
            extra = [(DRAW_VARYING, VARYING_VEC4)]
        if tex_on():
            # Apple's ftex: pack (split), iterate uv, sample, wait, tile store,
            # stop; compiled for BGRA8: swap its 8-bit store for the target's
            fobj = os.path.join(REPO, ".cache", "frag", "vtex.fragment.obj")
            fcode = sections_of(open(fobj, "rb").read())[("__TEXT", "__text")]
            st8 = bytes.fromhex(PBE_FMT["bgra8"][1])
            assert fcode.count(st8) == 1
            fmain = fcode.replace(st8, bytes.fromhex(PBE_FMT[fmt3d()][1]))
            extra = [(DRAW_VARYING, VARYING_VEC2)]
            sa = GPU_DATA_VA + TEXSTATE_OFF
            fs = struct.pack("<QQ", TEX_LOAD_STATE | (sa >> 2) << 26,
                             TEX_LOAD_SAMPLER | ((sa + 0x18) >> 2) << 26) + fs
        # iOS's vertex state program for this shader (capture v-vbuf64,
        # `capture --vbuf`): `03 00 40 90 ..` = load opcode 0x03, dest u0,
        # count 2, from the qword holding the buffer's address (iOS keeps it
        # just before the viewport chunk), then the launch with the mode
        # bit (36) clear: `1f 00 01 00 c0 00 00 00`, then stop.
        ua = GPU_DATA_VA + VERTS_PTR_OFF                 # u0:u1 = the vertex buffer's address
        # launch bit 36: as iOS per shader (set for vcol and vmain, clear for vbuf and vtex)
        vs = (struct.pack("<QQ", 0x03 | 2 << 21 | (ua >> 2) << 26,
                          (0x1000f if cube_on() else 0x1001f) | (1 << 36 if os.environ.get("XD_VS_BIT36", "1" if vary_on() else "0") == "1" else 0)
                          | (DRAW_VMAIN >> 6) << 38) + G10_STOP)   # vtex, vbuf: clear
    vmain, fmain = ours_programs(vmain, fmain)
    return [(DRAW_VS_PROG, vs), (DRAW_FS_PROG, fs), (DRAW_VMAIN, vmain), (DRAW_FMAIN, fmain)] + extra


def job_ta(heap_pa):
    """A tiler (TA) command, type 0 (0x5b0 bytes), on work ring 0 (data
    master 0, handler 0xc206). The firmware's TA handler takes the context
    state at +0x14, the microsequence at +0x464/+0x468 (first op must be
    0x22, TA start), the context-chain value at +0x560 and two completion
    pointers at +0x584/+0x588 (compute: +0x14, +0x1e8/+0x1ec, +0x284,
    +0x294/+0x298). XD_TA=stub runs op 34 with everything zero except what
    its handler dereferences; the shape grows from the firmware's crashes."""
    ring = 0
    ent = ring_ent(ring)
    idxb = HEAP_PAGES + 0x2000 + 0x40 * ring
    q, status, qstate, cmdring, cmd = (HEAP_SCRATCH + 0x1000 * i for i in range(5))
    ctx = HEAP_SCRATCH + 0x8000
    useq = HEAP_SCRATCH + 0xc000
    stamp = HEAP_SCRATCH + 0xd000
    misc = HEAP_SCRATCH + 0x10000      # counter u64 = 1, zero words, records
    pb = HEAP_SCRATCH + 0x12000        # parameter-buffer description (op 34 +0x10)
    blka, blkb = cmd + 0x3b4, cmd + 0x30
    op34 = [0x22, fw_va(blka), fw_va(blkb),
            fw_va(misc + 0x10),        # +0x0c: -> word (into the launch record)
            fw_va(pb),                 # +0x10: parameter buffer (+0xa0.. addresses, +0xb8 = 0)
            fw_va(misc + 0x100),       # +0x14: launch records, 0x14 bytes per channel
            0x5a5a,                    # +0x18: record value
            0, 0, 0,                   # +0x1c ctx << 8, +0x20, +0x24 ctx index
            TA_SLOT, 0,                # +0x28 slot for 0x177b4(1, x) (loads cmd+0x20), +0x2c (0)
            0, 0, 0,                   # +0x30.. +0x38
            fw_va(misc + 0x10),        # +0x3c: -> word, must be 0
            fw_va(misc + 0x10),        # +0x40
            0, 0, 0,                   # +0x44, +0x48, +0x4c
            0, 0,                      # +0x50: u64 sequence
            fw_va(misc),               # +0x58: -> u64 counter (1)
            0]                         # +0x5c
    assert len(op34) * 4 == 0x60
    # op 35 (TA end, 0x34 bytes, handler 0xe468): +4 PB Info, +0xc op 34's
    # launch records, +0x28 a writable word; it polls GPU+0x14c60 bit 0 and
    # writes TE_PSG (0x14cb0) = 0x40000000. iOS's encoder emits op 0x23
    # right after op 0x22, before the 0x801 wait (XD_TA_ORDER=wait-first: after).
    op35 = [0x23, fw_va(pb), fw_va(misc + 0x10), fw_va(misc + 0x100), 0, 0, 0, 0, 0, 0,
            fw_va(misc + 0x700), 0, 0]
    assert len(op35) * 4 == 0x34
    # op 1 waits for any event bit in (word >> 6); iOS uses 0x801 (bit 5) for
    # the TA, but a probe at 0x23432 showed the GPU raising bit 7 (0x80)
    wait = [int(os.environ.get("XD_TA_WAITWORD", "0x801"), 0)] if os.environ.get("XD_TA_WAIT", "1") != "0" else []
    # iOS (encoder 0xfffffff006b953c8): op 0x22, timestamp, slot 0x170 = wait
    # 0x801, timestamp, op 0x23: TA end comes after "TA done"
    order = os.environ.get("XD_TA_ORDER", "wait-first")
    st = lambda off, v: [0x2000000e, fw_va(stamp + off), v]     # progress stamps
    # SKU op 6: 64-bit register write, word = 6 | 2 << 8 (immediate) | reg << 12.
    # The PPP fetches scissors/depth biases from ISP_SCISSOR_BASE 0x15108 /
    # ISP_DBIAS_BASE 0x15100, which only op 36 sets: with them 0 the tiler
    # faulted at 0x3f00 once the stream had a PPP state.
    wr64 = lambda reg, v: [6 | 2 << 8 | reg << 12, v & 0xffffffff, v >> 32]
    pg = lambda n: GPU_DATA_VA + GPU_PAGE * n
    # per cluster (the faults that remained came from varying clusters:
    # the fault info's upper bits changed): select with GPU+0x11000 = i
    # (op 5, 32-bit write), then write both bases
    wr32 = lambda reg, v: [5 | 2 << 8 | reg << 12, v]
    pre = []
    if os.environ.get("XD_TA_SCISSOR", "1") != "0":
        pre += wr64(0x15108, pg(11)) + wr64(0x15100, pg(12))   # (same in every cluster)
    # TE_TPC (0x14ca8, G14 0x1c0a9): tail-pointer stride per macrotile in
    # words (Asahi: 8 * utiles_per_tile * tiles_per_mtile / 4); op 34 does
    # not set it and it reads its default 8
    tpc_regs = int(os.environ.get("XD_TE_TPC", "-1"), 0)
    if tpc_regs != 0:
        tpm_ = mtile_dims()[0] * mtile_dims()[1]
        pre += wr32(0x14ca8, tpc_regs if tpc_regs > 0 else 8 * tpm_ // 4)
    body = pre + op34 + st(0x10, 0x34343434) + (op35 + st(0x14, 0x35353535) + wait if order == "end-first"
                                          else wait + st(0x18, 0x01010101) + op35 if order == "wait-first"
                                          else wait)
    prog = ([0x2000000e, fw_va(stamp + 0xc), 0x11111111] if os.environ.get("XD_TA_PRESTAMP") else []) \
        + pre + op34 + st(0x10, 0x34343434)
    if os.environ.get("XD_TA_END", "ios") == "ios" and order == "wait-first":
        # iOS's TA program (16.7.16 encoder 0xfffffff006b953c8): op 0x22,
        # wait 0x801, op 0x23, then op 0x18 (0xfffffff006ba9b34: end of
        # program, retires the command). Op 0x23 +0x28/+0x2c = TA command
        # +0x54c/+0x550: the stamp address and value op 0x18 writes (the
        # token sits at +0x550); +0x30 = the address after the op. Replaces
        # the lab's op 43 (XD_TA_END=op43).
        prog += wait + st(0x18, 0x01010101) + st(0, 0x44444444)
        off35 = 4 * len(prog)
        op35_ios = list(op35)
        op35_ios[10:13] = [fw_va(stamp + 4), 0x22222222, fw_va(useq + off35 + 0x34)]
        prog += op35_ios + [0x40000018]
    else:
        prog += body[len(pre) + len(op34) + 3:] \
            + [0x2000000e, fw_va(stamp), 0x44444444] \
            + [0x2b, 0, 0, fw_va(stamp + 4), 0x22222222, 0, 0, 0]
    # --- register blocks (names from Asahi's M1 driver, queue/render.rs;
    # G10 keeps the 0x101xx registers, its tiling engine sits at G14 - 0x7400)
    W, H = render_size()
    TILE = 32
    tx, ty = -(-W // TILE), -(-H // TILE)
    tpm_x = -(-(-(-tx // 4)) // 4) * 4
    tpm_y = -(-(-(-ty // 4)) // 4) * 4
    tpm = tpm_x * tpm_y
    rgn_size = -(-(5 * tpm) // 4) * 4 // 4
    tpc_stride = 8 * tpm // 4
    va = lambda page: GPU_DATA_VA + GPU_PAGE * page
    # XD_TA_BIG=1 (default): the TPC (0x14ca0, iOS size obj +0x138 = 128 x
    # tiles per macrotile) and the region headers (0x14c98, iOS obj +0x10 =
    # 80 x tiles per macrotile) get 128 KiB each (GPU data pages 40-47 /
    # 48-55, heap TA_BIG_HEAP) instead of one 16 KiB page: a full-screen
    # render (12x20-tile macrotiles) needs 30 / 19 KiB.
    TA_BIG = os.environ.get("XD_TA_BIG", "1") != "0"
    TA_PAGES = {"stream": (0, GPU_STREAM), "tilemap": (2, 0x124000), "tpc": (3, 0x128000),
                "heapmeta": (4, 0x12c000), "preempt1": (5, 0x130000), "preempt2": (6, 0x134000),
                "pbheap": (7, 0x138000), "x14c98": (8, 0x13c000), "x14c20": (9, 0x140000),
                "cluster": (10, 0x144000), "scissor": (11, 0x14c000), "dbias": (12, 0x150000),
                "plist": (13, 0x154000)}
    blk_a = [int(os.environ.get("XD_TA_14C88", "0x20000"), 0),  # 0x14c88: iOS constant
                                                        # (0xfffffff00554c270; M1 puts rgn_size here)
             0x88,                                      # 0x10130 unk_4
             int(os.environ.get("XD_PPP_CTRL", "0x202"), 0),  # 0x10120 PPP_CTRL (Mesa: 0x202)
             (W - 1) | (H - 1) << 16,                   # 0x10128 PPP_SCREEN
             (ty - 1) << 12 | (tx - 1),                 # 0x14c78 TE_SCREEN
             3 * tpm_x | 2 * tpm_x << 9 | tpm_x << 18,  # 0x14c68 TE_MTILE1
             3 * tpm_y | 2 * tpm_y << 9 | tpm_y << 18,  # 0x14c70 TE_MTILE2
             tpm]                                       # 0x14c80 TE_MTILE
    # 32x32 utiles | samples code (kernel 3D builder: 1 sample -> 0, 2 -> 1,
    # 4 -> 2, 8 -> 3). The lab had | 1 here, i.e. 2 samples, which made the PBE
    # read every channel at twice its stride (2 samples interleaved).
    utile_config = 0x2000 | 0x8000 | int(os.environ.get("XD_TA_SAMPLES_CODE", "0"), 0)
    blk_b = [0x200,                                     # 0x10140 unk_0
             int(os.environ.get("XD_TA_14820", "0x1e3ce5081e3ce508"), 0),  # 0x14820: iOS constant
             int(os.environ.get("XD_TA_14C98", "0"), 0) if "XD_TA_14C98" in os.environ
             else va(TA_BIG_RGN if TA_BIG else 8),      # 0x14c98 (region headers?)
             va(TA_BIG_TPC if TA_BIG else 3),           # 0x14ca0 TE_TPC_ADDR
             utile_config,                              # 0x10148 utile_config
             0,                                         # 0x10138 PPP_MULTISAMPLECTL
             va(PREEMPT1), va(PREEMPT2),                # 0x10110/0x10118 preempt buffers (128 KiB each)
             int(os.environ.get("XD_TA_14C38", "1"), 0),  # 0x14c38: iOS writes 1 (TA builder
                                                        # 0xfffffff006b95758)
             va(4) | 1 << 63,                           # 0x14c30 tvb_heapmeta (| bit 63, Asahi)
             va(0),                                     # 0x14c20 VDM_CTRL_STREAM_BASE (found: a
                                                        # terminate token there ends the faults)
             int(os.environ.get("XD_TA_CLUSTER", "0"), 0)]  # cluster 0 -> 0x11850 (helper: 0 = none)
    vdm = struct.pack("<I", 0xc0000000) + b"\0" * 28   # VDM stream: terminate (type 6)
    if os.environ.get("XD_VDM_INIT", "1") != "0":
        # Mesa's batch init (agx_batch_init_state): VDM barrier with USC cache
        # invalidate, PPP state update {header: W clamp, occlusion query 2,
        # output unknown, varying word 2; W clamp 1e-10, 0, 0, varying 2 (8 B)},
        # then the terminate. The PPP block sits at stream +0x100.
        ppp_off = int(os.environ.get("XD_PPP_OFF", "0x200"), 0)
        ppp_va = va(0) + ppp_off
        ppp = struct.pack("<IfIIII", 0x16010000, 1e-10, 0, 0, 0, 0)
        vdm = struct.pack("<IIII", 0x20000008, (len(ppp) // 4) << 8 | ppp_va >> 32,
                          ppp_va & 0xffffffff, 0xc0000000) + b"\0" * 64
        vdm = vdm + b"\0" * (ppp_off - len(vdm)) + ppp
    if os.environ.get("XD_TA_DRAW", "0") == "1":
        vdm = ta_draw_stream(W, H, tx, ty)
    elif os.environ.get("XD_TA_CLEAR", "1") == "1":
        # Renders without a draw (XD_TA_CLEAR=0: the batch-init stream above,
        # which leaves every tile but tile 0 unprocessed). The PPP terminate
        # makes the tiler write region headers for every tile, so the 3D
        # pass (tile_config 0x10038 bit 16, process empty tiles) runs the
        # background program on all of them.
        # iOS's clear (capture v-c64all, post-commit): the kernel links the
        # stream head past the template blocks to a VDM barrier, one PPP
        # state block = the PPP terminate (02000000, clip right << 18 |
        # bottom in tiles, 0) and STREAM_TERMINATE.
        term_off = 0x400
        term_va = va(0) + term_off
        vdm = struct.pack("<4I", 0x20000160, 3 << 8 | term_va >> 32, term_va & 0xffffffff, 0xc0000000)
        vdm += b"\0" * (term_off - len(vdm)) + struct.pack("<3I", 0x02000000, (tx - 1) << 18 | (ty - 1), 0)
    # Parameter buffer: G10's PB Info matches M1's buffer manager Info
    # (Asahi fw/buffer.rs: cur_id = -1 at +0xc ...); the three addresses the
    # hardware gets (+0xa0/+0xa8/+0xb0 -> 0x14440/0x14600/0x145f8) taken as
    # block list, block control {total, wptr, unk}, counter (XD_PB_ORDER
    # permutes them). Heap: TA_HEAP_SIZE at TA_HEAP_VA, M1 format: 32 KiB
    # pages, 4 per block, block_list[2i] = page number (VA >> 15).
    blocks = TA_HEAP_SIZE // 0x20000
    blist = struct.pack("<%dI" % (2 * blocks), *[x for i in range(blocks)
                                                 for x in ((TA_HEAP_VA + 0x20000 * i) >> 15, 0)])
    # PB pages: block list in page 7; the macro-tile array (8 bytes per tile
    # entry: it overflowed its 4 KiB at 768 px) gets 32 KiB of its own
    # (MTILE_PAGE, 2 pages) and the VHEAP a page (VHEAP_PAGE); both start
    # zeroed.
    bl_va, bc_va, ct_va = va(7), va(MTILE_PAGE), va(VHEAP_PAGE)
    # the PB +0xa8 page receives the tiler's 8-byte tail pointers (TPC), so
    # it must start zeroed: with {8, 8, 0} there the tiler faulted at 0x3f00
    # about 3 runs in 4. XD_PB_FILL=1 restores the M1-style guesses.
    fill = os.environ.get("XD_PB_FILL", "1")
    order = os.environ.get("XD_PB_ORDER", "lcn")       # l = list, c = control, n = counter
    pages = {"l": bl_va, "c": bc_va, "n": ct_va}
    w_pb = ((poke_blob(0x138000, blist) if fill in ("1", "list") else [])
            + (poke_blob(0x138000 + 0x1000, struct.pack("<3I", blocks, blocks, 0)) if fill == "1" else []))
    pbs = [pages[ch] for ch in order]
    w_pb += poke_blob(MTILE_HEAP, bytes(3 * GPU_PAGE))
    # Parameter-manager page list, as iOS builds it
    # (AGXParameterManagementPhysical vtable slot 0xf0, 0xfffffff006ba17d4):
    # one u32 per 16 KiB page = address >> 12 (the memory object's vt+0x98
    # segment address), 8 entries (32 bytes) per block; slot 0xc8 fills the
    # slot block's +0x1c through the same call. Those are GPU virtual
    # addresses: a physical list pointer faulted at exactly that address
    # (requestor 0x01). So: GPU VA >> 12 per 16 KiB page, all unique.
    # XD_PL_MODE=alias restores the session-13 guess (32 KiB steps, aliased).
    # Entries are PHYSICAL page numbers (the block memory's segment call
    # returns physical addresses), the list pointer a GPU VA: with that the
    # tiler completes every run; GPU VAs in the entries made a PM client
    # (MMU context 2) take random AF faults at PM offset 0x3f80.
    mode = os.environ.get("XD_PL_MODE", "pa-entries")
    if mode in ("va-entries", "pa-entries"):
        npages = TA_HEAP_SIZE // 0x4000
        base = heap_pa + TA_HEAP if mode == "pa-entries" else TA_HEAP_VA
        plist = struct.pack("<%dI" % npages,
                            *[((base + 0x4000 * i) >> 12) & 0xffffffff for i in range(npages)])
        pl_addr = va(13)
    else:
        npages = int(os.environ.get("XD_PM_PAGES", "1024"), 0)
        real = TA_HEAP_SIZE // 0x8000
        plist = struct.pack("<%dI" % npages,
                            *[((TA_HEAP_VA + 0x8000 * (i % real)) >> 12) & 0xffffffff
                              for i in range(npages)])
        pl_addr = va(13)
    w = ([x for off, blob in draw_programs() for x in poke_blob(GPU_SHADER + off, blob)]
         if os.environ.get("XD_TA_DRAW", "0") == "1" else []) \
        + poke_blob(TA_PAGES["plist"][1], plist) \
        + poke_blob(misc + 0x400, pm_slot_block(TA_HEAP_VA, npages, pl_addr)) \
        + ["heap %#x %#x" % (misc + 0x460, fw_va(misc + 0x500))] \
        + poke_blob(blka, struct.pack("<8I", *blk_a)) + poke_blob(blkb, struct.pack("<12Q", *blk_b)) \
        + poke_blob(pb + 0xa0, struct.pack("<3Q", *pbs)) + poke_blob(GPU_STREAM, vdm) + w_pb \
        + (["heap %#x 0xffffffff" % (pb + 0xc)] if os.environ.get("XD_PB_CURID", "1") != "0" else [])
    # PB Info +0xc = cur_id = -1 as iOS (0xfffffff006b9feac) and M1 initialise it
    for name in os.environ.get("XD_TERM_IN", "").split(","):    # terminate token in other pages
        if name:
            w += poke_blob(TA_PAGES[name][1], vdm)
    leaf = int(os.environ.get("XD_PTE", "1"), 0)
    for name, (page, off) in TA_PAGES.items():
        w += gpu_map(heap_pa, va(page), off, GPU_L1B, GPU_L2B, leaf)
    if TA_BIG:
        for i in range(TA_BIG_PAGES):
            w += gpu_map(heap_pa, va(TA_BIG_TPC + i), TA_BIG_HEAP + GPU_PAGE * i, GPU_L1B, GPU_L2B, leaf)
            w += gpu_map(heap_pa, va(TA_BIG_RGN + i), TA_BIG_HEAP + GPU_PAGE * (TA_BIG_PAGES + i),
                         GPU_L1B, GPU_L2B, leaf)
    for i in range(3):                                  # macro-tile array (2 pages) + VHEAP
        w += gpu_map(heap_pa, va(MTILE_PAGE + i), MTILE_HEAP + GPU_PAGE * i, GPU_L1B, GPU_L2B, leaf)
    for i in range(8):                                  # preempt buffers: 2 x 128 KiB
        w += gpu_map(heap_pa, va(PREEMPT1 + i), 0x160000 + GPU_PAGE * i, GPU_L1B, GPU_L2B, leaf)
        w += gpu_map(heap_pa, va(PREEMPT2 + i), 0x180000 + GPU_PAGE * i, GPU_L1B, GPU_L2B, leaf)
    # PTE bit 62 = parameter-manager page (iOS sets it on its kernel regions,
    # protection 0x10): PM clients take an "AF fault" on pages without it,
    # other units (TE0) a "PM protected" fault on pages with it. So: the PM
    # heap and the probe page at VA 0 get it, nothing else.
    pm_leaf = leaf | 1 << 62 if os.environ.get("XD_PM_BIT62", "1") != "0" else leaf
    if os.environ.get("XD_MAP_ZERO", "1") != "0":       # GPU VA 0 -> zeroed page 0x158000 (a PM
        w += gpu_map(heap_pa, 0, 0x158000, 0x15c000, 0x10d000, pm_leaf)  # client touched 0x3f80)
    # the TVB heap: one L2 table (128 x 16 KiB) per 2 MiB, written whole
    for c in range(-(-TA_HEAP_SIZE // 0x200000)):
        va = TA_HEAP_VA + 0x200000 * c
        l2 = GPU_L2D if c == 0 else TA_L2_BASE + 0x400 * (c - 1)
        n = min(128, (TA_HEAP_SIZE - 0x200000 * c) // GPU_PAGE)
        w += gpu_map(heap_pa, va, TA_HEAP + 0x200000 * c, GPU_L1D, l2, pm_leaf)[:2]
        ents = [(heap_pa + TA_HEAP + 0x200000 * c + GPU_PAGE * k) | pm_leaf for k in range(n)]
        w += poke_blob(l2, struct.pack("<%dQ" % n, *ents))
    w += [
        "heap %#x 0x0 %#x 0x1 0x0" % (ent, fw_va(q)),      # entry: data master 0, queue, index 1
        "heap %#x %#x %#x" % (q, fw_va(qstate), fw_va(cmdring)),
        "heap %#x %#x" % (q + 0x08, fw_va(HEAP_SCRATCH + 0x9000)),   # context chain
        "heap %#x %#x" % (q + 0x0c, fw_va(HEAP_SCRATCH + 0x6000)),   # scheduling entries
        "heap %#x 0x0" % (q + 0x20),                       # data master 0
        "heap %#x 0x1" % (q + 0x30),
        "heap %#x 0x1" % (q + 0x38),
        "heap %#x 0x1" % (q + 0x44),
        "heap %#x %#x" % (q + 0x84, fw_va(status)),
        "heap %#x 0x100" % (qstate + 0x50),
        "heap %#x %#x" % (cmdring, fw_va(cmd)),
        "heap %#x 0x0" % cmd,                              # type 0: TA
        "heap %#x %#x" % (cmd + 0x14, fw_va(ctx)),         # context state
        "heap %#x %#x" % (cmd + 0x18, TA_SLOT),            # PM slot index (fw table 0x8dd30)
        "heap %#x %#x" % (cmd + 0x20, fw_va(misc + 0x400)), # 0x88-byte PM slot block; +8 <- cmd+0x18
        "heap %#x %#x" % (cmd + 0x24, fw_va(pb)),          # parameter buffer (TA ready callback 0xc622)
        "heap %#x %#x" % (cmd + 0x28, fw_va(misc + 0x600)), # scene (M1 RunVertex: buffer, scene)
        "heap %#x %#x" % (ctx, fw_va(HEAP_SCRATCH + 0xe000)),
        "heap %#x %#x" % (HEAP_SCRATCH + 0x9004, fw_va(HEAP_SCRATCH + 0xa000)),
        "heap %#x %#x" % (HEAP_SCRATCH + 0x9008, fw_va(HEAP_SCRATCH + 0xf000)),
        "heap %#x %#x" % (HEAP_SCRATCH + 0xa004, fw_va(HEAP_SCRATCH + 0xb000)),
        "heap %#x %#x %#x" % (cmd + 0x464, fw_va(useq), 4 * len(prog)),
        "heap %#x %#x %#x" % (cmd + 0x584, fw_va(misc + 0x200), fw_va(misc + 0x240)),
        # completion record (0x18 bytes, kernel builder stores it at +0x548;
        # compute's is +0x26c): address, -, value, flags. The completion
        # path 0x65f6 crashed writing through its null address once the
        # tiler finished.
        "heap %#x %#x 0x0 0x33000033 0x0" % (cmd + 0x548, fw_va(stamp + 8)),
        "heap %#x 0x1 0x0" % misc,
        "heap %#x 0x1" % (idxb + 0x20),                    # ring 0 producer index
    ] + poke_blob(useq, struct.pack("<%dI" % len(prog), *prog))
    return w + ["heap %#x %s" % (HEAP_SCRATCH, "0x0")][:0]


MARK_3D = 0x3d3d3d3d


# Lab commands held back until the TA has retired (job_ta3d): the firmware
# does not order a TA/3D pair itself (Orchard RENDER.md: "the fragment job
# overtook its geometry job"; their driver makes each fragment job depend
# on the last geometry job). `try` releases them after the TA's retirement
# stamp, then rings the doorbell.
DEFERRED = []
DOORBELL = "send 0x21 0x83000000000000"   # lab session 4: wakes the ring scan


def job_3d(heap_pa, base=0, pb_off=None, slot=None, slot_blk=None, defer=False):
    """A 3D (fragment) command, type 1 (0x900 bytes), on work ring 1 (data
    master 1, handler 0x28fc, case 1 at 0x2960): microsequence +0x14/+0x18
    (first op 0x24, 3D start), context state +0x1c, context-chain value
    +0x8b4, completion pointers +0x8d8/+0x8dc. Program: op 36, op 1 0x201 (3D
    done), stamps, op 43. Register names from Asahi (queue/render.rs).
    The background program (0x15368/70) is a state program that stores
    MARK_3D at GPU_BUFFER; the end-of-tile program (0x15378/80) only stops.
    Shape grows from the firmware's crashes, like job_ta."""
    ring = 1
    S = HEAP_SCRATCH + base                  # scratch area (job_ta3d: TA at 0, 3D at +0x30000)
    ent = ring_ent(ring)
    idxb = HEAP_PAGES + 0x2000 + 0x40 * ring
    q, status, qstate, cmdring, cmd = (S + 0x1000 * i for i in range(5))
    ctx = S + 0x8000
    useq = S + 0xc000
    stamp = S + 0xd000
    misc = S + 0x10000
    pb = pb_off if pb_off is not None else S + 0x12000
    # XD_3D_V2=1: iOS's other 3D path (descriptor +0x750 set): a type-2
    # command (0x630 bytes, handler 0x28fc case 2 at 0x29fe) started by op 38
    # (0x26, handler 0xebba -> 0xf436). Block A at +0x360, block B at +0x18.
    v2 = os.environ.get("XD_3D_V2", "0") == "1"
    blka, blkb = (cmd + 0x360, cmd + 0x18) if v2 else (cmd + 0x3b0, cmd + 0x68)
    W, H = render_size()                                # same render size as job_ta
    TILE = 32
    tx, ty = -(-W // TILE), -(-H // TILE)
    va = lambda page: GPU_DATA_VA + GPU_PAGE * page
    out_va = GPU_DATA_VA + GPU_PAGE          # page 1 = GPU_BUFFER
    bg_off, eot_off = 0x100, 0x300
    mt_x, mt_y = (-(-(-(-tx // 4)) // 4) * 4), (-(-(-(-ty // 4)) // 4) * 4)
    tpm3d = mt_x * mt_y
    rgn3d = -(-(5 * tpm3d) // 4) * 4 // 4                # same rgn_size as the TA
    regs = int(os.environ.get("XD_REGS", "2"), 0)
    prog_word = lambda off: off | (regs & 0xf) << 2
    # Background program as iOS's Metal driver builds it (captured on the
    # phone, docs/GPU.md "Capturing iOS's own render pass"): a state program
    # whose fragment launch word starts a per-pixel main shader, then stops;
    # the pixel shader ends with the pixel-end instruction 09 02 .. f0 ff.
    # XD_3D_BG=direct restores the earlier state program that stores itself.
    bg_main = 0x400
    bg_data = []
    if os.environ.get("XD_3D_BG", "ios") == "fstore":
        # Apple's compiled fragment shader (.cache/frag/fstore.metal: out[0] =
        # 0x3d3d3d3d via `45 11 00 09 00 c0`, address in u0:u1): the state
        # program loads u0:u1 = out_va from STATE_BASE + UBLOCK (as the compute
        # kernels do), then launches the fragment main.
        obj = os.path.join(REPO, ".cache", "frag", "fstore.g10p.fragment.obj")
        code = sections_of(open(obj, "rb").read())[("__TEXT", "__text")]
        bg_pixel = code[0x40:]
        bg = (g10_mov(0, UBLOCK // 4) + g10_mov(1, 0) + g10_uload(0, 2, 0, 0) + G10_WAIT
              + g10_frag_launch(int(os.environ.get("XD_3D_BG_MAIN", hex(bg_main)), 0), 2) + G10_STOP)
        bg_data = [(UBLOCK, struct.pack("<QQ", int(os.environ.get("XD_3D_STORE_VA", hex(out_va)), 0), 0))]
    elif os.environ.get("XD_3D_BG", "ios") == "ios":
        bg = g10_frag_launch(int(os.environ.get("XD_3D_BG_MAIN", hex(bg_main)), 0), 2) + G10_STOP
        bg_pixel = shader_store(out_va, MARK_3D)[:-2] + G10_PIXEL_END + G10_STOP
    else:
        bg, bg_pixel = shader_store(out_va, MARK_3D), b""
    eot = G10_STOP
    hdr = int(os.environ.get("XD_3D_HDR", "0x22" if os.environ.get("XD_3D_BG", "ios") in ("ios", "clear") else "3"), 0)
    eot_hdr = int(os.environ.get("XD_3D_EOT_HDR", str(hdr)), 0)
    # iOS's clear, end to end (v-c64 capture, post-commit record +0x4f0/+0x4f8
    # = end of tile {0xffff8212, 0x74004}, +0x508/+0x510 = background {0x22,
    # 0x74084}; state programs at USC page 0x74000, data block 0x1500094000).
    # The state programs' data loads are 8-byte words: opcode | dest << 9 |
    # count << 21 | (address >> 2) << 26 (0x03 uniforms, 0x17 the image
    # descriptor / texture state, 0x13 sampler state). The clear colour sits
    # only in the end-of-tile block (+0xd0: 2, 1, r, g, b, a). The end-of-tile program loads the image descriptor
    # (+0x00) and that state, starts agc.eot per pixel (`02 00 04 00`, `71 01
    # 00 41 00 74` = emit the tile through the PBE), waits and jumps to a
    # program that only stops. XD_3D_EOT=ios (default) / stop.
    eot_data = []
    eot_mode = os.environ.get("XD_3D_EOT", "ios")
    if eot_mode == "ios":
        D = GPU_DATA_VA + GPU_PAGE * EOT_PAGE           # the data block (heap EOT_HEAP)
        ld = lambda opc, addr: struct.pack("<Q", (opc & ((1 << 26) - 1)) | (addr >> 2) << 26)
        eot_shader, eot_end = 0x500, 0x580
        eot = (ld(0x800017, D) + ld(0x100013, D + 0xc0) + ld(0x800003, D + 0xc8)
               + g10_frag_launch(eot_shader, 3) + G10_WAIT + g10_jump(eot_end))
        # Descriptor address = {w3:w2} << 4 (tripwire w2 = 0x20000, w3 = 5:
        # PBE2 page fault at 0x50_0020_0000). Target: data page PBE_PAGE,
        # pre-filled with XD_3D_PBE_FILL so any store shows.
        pbe_va = GPU_DATA_VA + GPU_PAGE * PBE_PAGE
        pbe_w0, pbe_w5 = int(os.environ.get("XD_3D_PBE_W0", hex(PBE_FMT[fmt3d()][0])), 0), 0
        pbe_fb = os.environ.get("XD_3D_PBE_FB")       # "x,y": store into the framebuffer there
        pbe_pitch = 0
        if pbe_fb:
            # Linear layout 0x02 (as the A10); the row pitch is (bytes / 16) − 1
            # at w3 bit 12 (A10: 64-byte units at bit 111): with 70 << 15
            # the rows landed 8976 = 561 * 16 bytes apart. Dword 5 = 0xc0000000
            # as on the A10.
            fx, fy = (int(v, 0) for v in pbe_fb.split(","))
            pbe_va = FB_VA + (FB_PA & (GPU_PAGE - 1)) + fy * FB_W * 4 + fx * 4
            pbe_w0 = (pbe_w0 & ~0x3f) | int(os.environ.get("XD_3D_PBE_LAYOUT", "0x02"), 0)
            pbe_pitch = (FB_W * 4 // 16 - 1) << int(os.environ.get("XD_3D_PBE_PITCH_BIT", "12"), 0)
            pbe_w5 = int(os.environ.get("XD_3D_PBE_W5", "0xc0000000"), 0)
        if os.environ.get("XD_3D_PBE_LIN"):          # "va,pitch": a linear target anywhere
            lva, lp = (int(v, 0) for v in os.environ["XD_3D_PBE_LIN"].split(","))
            pbe_va = lva
            pbe_w0 = (pbe_w0 & ~0x3f) | 0x02
            pbe_pitch = (lp // 16 - 1) << 12
            pbe_w5 = 0xc0000000
        aw2, aw3 = (int(v, 0) for v in os.environ.get(
            "XD_3D_PBE_ADDR", "%#x,%#x" % ((pbe_va >> 4) & 0xffffffff, (pbe_va >> 36) | pbe_pitch)).split(","))
        rgba = [float(v) for v in os.environ.get("XD_3D_CLEAR", "0.25,0.5,0.75,1.0").split(",")]
        blk = bytearray(0x700)
        # image descriptor size, as AGXMetalA11's PBEStateEncoderGen4<kAGXRevG10>
        # (0x209df51b0) packs it: bits 23-36 = width - 1, bits 37-50 = height - 1
        # (14 bits each), flags from bit 51 (51 = more than one sample, 52..57).
        # The old placement (bits 27 / 41, XD_3D_PBE_DIM=old) put 16x the size
        # into those fields: harmless up to 2048 rows, beyond that the height
        # reached bit 52 and every channel came out at 1/16 (a 16-sample resolve).
        if os.environ.get("XD_3D_PBE_DIM", "enc") == "old":
            pbe_w0 = (pbe_w0 & 0x07ffffff) | ((W - 1) & 0x1f) << 27
            pbe_w1 = (W - 1) >> 5 | (H - 1) << 9
        else:
            pbe_w0 = (pbe_w0 & 0x007fffff) | ((W - 1) & 0x1ff) << 23
            pbe_w1 = ((W - 1) >> 9) & 0x1f | ((H - 1) & 0x3fff) << 5
        struct.pack_into("<6I", blk, 0x00, pbe_w0, pbe_w1, aw2, aw3, 0, pbe_w5)
        struct.pack_into("<IIQ", blk, 0xc0, 0x000e0000, 0x340, D + 0xd0)
        sel = [int(v, 0) for v in os.environ.get("XD_3D_PBE_SEL", "0,1").split(",")]   # byte offset in the tile pixel
        struct.pack_into("<II4f", blk, 0xd0, sel[0], sel[1], *rgba)
        struct.pack_into("<f", blk, 0x158, 1.0)
        struct.pack_into("<f", blk, 0x164, 1.0)
        pf = PBE_FMT[fmt3d()]
        struct.pack_into("<I", blk, 0x238, pf[3])
        struct.pack_into("<I", blk, 0x498, pf[3])
        struct.pack_into("<I", blk, 0x258, 0x81101)
        # background block (post-commit): +0x4c0 a second descriptor, +0x640
        struct.pack_into("<4I", blk, 0x4c0, pf[5], 0x000007e0, 0x50000000, 0x00000201)
        if os.environ.get("XD_3D_BGU"):                 # the clear shader's u2..u5 (8 dwords loaded)
            u = [float(v) for v in os.environ["XD_3D_BGU"].split(",")]
            struct.pack_into("<%df" % len(u), blk, 0x4c8 if len(u) == 4 else 0x4c0, *u)
        struct.pack_into("<QII", blk, 0x640, D + 0x648, 0, int(os.environ.get("XD_3D_BGSTATE", hex(pf[4])), 0))
        struct.pack_into("<II", blk, 0x694, 1, 0x00400081)
        struct.pack_into("<I", blk, 0x6dc, 0xffffffff)
        eot_px = bytes.fromhex(os.environ.get("XD_3D_EOT_PX", AGC_EOT.hex()))
        if os.environ.get("XD_3D_EOT_MARK"):            # a device store before the emit
            st = shader_store(out_va, int(os.environ["XD_3D_EOT_MARK"], 0))[:-2]
            if os.environ.get("XD_3D_FSTORE_FORM", "1") == "1":   # Apple's fragment form 45 11 00 09
                st = st.replace(bytes.fromhex("451100010 0c0".replace(" ", "")), bytes.fromhex("4511000900c0"))
            eot_px = st + AGC_EOT
        eot_data = [(0x500, eot_px), (0x580 if len(eot_px) <= 0x80 else 0x600, G10_STOP)]
        if len(eot_px) > 0x80:
            eot = eot[:-6] + g10_jump(0x600)
        if os.environ.get("XD_3D_BG", "ios") == "clear":
            bg = (ld(0x1000017, D + 0x4c0) + ld(0x600003, D + 0x640)
                  + g10_frag_launch(int(os.environ.get("XD_3D_BG_MAIN", hex(bg_main)), 0), 2) + G10_STOP)
            bg_pixel = bytes.fromhex(os.environ.get("XD_3D_BG_PX", "")) or clear_pixel_shader(rgba)
        eot_hdr = int(os.environ.get("XD_3D_EOT_HDR", "0xffff8212"), 0)
        prog_word = lambda off: off | 1 << 2
    # XD_3D_RT=ios: the render-target words of iOS's 64x64 clear (captured
    # record, slot-0x110 setter: descriptor +0x7b0..+0x7e4 <- x1 +0x70..+0x94):
    # 0x10018 = width | height << 32, 0x16038 = 8, 0x15120 = 8, 0x15128..0x15148 = 0.
    ios_rt = os.environ.get("XD_3D_RT", "") == "ios"
    # Program registers: M1's assignment (0x15368/70 background, 0x15378/80
    # end of tile) is the one that works: with it the background clear fills
    # every pixel the geometry leaves and the triangle reads back exact.
    # XD_3D_PROG_SWAP=1 swaps them as the emulated iOS record suggested
    # (S = record + 0x1e0); that leaves the background stale, so that S
    # alignment is not what the kernel uses for these fields.
    swap = os.environ.get("XD_3D_PROG_SWAP", "0") != "0"
    eot_pair = (eot_hdr, int(os.environ.get("XD_3D_EOT_WORD", "0"), 0) or prog_word(eot_off))
    bg_pair = (hdr, int(os.environ.get("XD_3D_BG_WORD", "0"), 0) or prog_word(bg_off))
    a_pair, b_pair = (bg_pair, eot_pair) if swap else (eot_pair, bg_pair)
    blk_a = [a_pair[0], a_pair[1],                     # 0x15378/0x15380 (G10: background)
             # iOS's render-target geometry (16.7.16 kernel 0xfffffff006b94c88,
             # obj +0xc0..+0xd4 -> desc +0x7d0..+0x7e4): tan 15 deg / W, / H,
             # tan 60 deg / W, / H, 16 W, 16 H (the constants it uses for W = 0
             # are the 16384-pixel values 0x378930a3 / 0x38ddb3d7 / 0x48800000)
             *([8, 0, 0, 0, 0, 0] if ios_rt else
               [fbits(0.267949 / W), fbits(0.267949 / H),        # 0x15120/0x15128
                fbits(1.732051 / W), fbits(1.732051 / H),        # 0x15130/0x15138 (Mesa: isp_merge_upper)
                fbits(16.0 * W), fbits(16.0 * H)]),              # 0x15140/0x15148
             # 0x16038 = obj +0xbc, filled by 0xfffffff006b94c88 with the tiles
             # per macrotile from the tiling setup 0xfffffff006b94f60:
             # mt_x << 16 | mt_y (10 bits each; Asahi's ISP_MTILE_SIZE order)
             8 if ios_rt else int(os.environ.get("XD_3D_16038", "0"), 0) or ((mt_x & 0x3ff) << 16 | (mt_y & 0x3ff)),
             int(os.environ.get("XD_3D_11F70", "0"), 0),  # 0x11f70 (iOS record +0x388 = 4)
             int(os.environ.get("XD_3D_BGDEPTH", "0x3f800000"), 0),  # 0x15300 ISP_BGOBJDEPTH: 1.0f
                                                        # (Orchard's A10: 1.0f with BGOBJVALS 0x300)
             int(os.environ.get("XD_3D_BGVALS", "0x300"), 0),  # 0x15308 ISP_BGOBJVALS (Mesa;
                                                        # power-up 0x100)
             0x1f, 0, 0]                                # 0x15358 = 0x1f, 0x14658, 0x14610 (iOS constants)
    blk_b = [int(os.environ.get("XD_3D_UTILE", "0xa000"), 0),  # 0x10008 utile_config: iOS =
                                                        # 32x32 (0x2000|0x8000) | log2(samples)
             b_pair[0], b_pair[1],                      # 0x15368/0x15370 (G10: end of tile)
             (W | H << 32) if ios_rt else int(os.environ.get("XD_3D_MSCTL", "0x88"), 0),  # 0x10018 (iOS:
                                                        # width | height << 32; M1: PPP_MULTISAMPLECTL 0x88
                                                        # = 1 sample at the pixel centre)
             int(os.environ.get("XD_3D_SCISSOR", "0"), 0) or va(11),   # 0x15108 scissor base
             int(os.environ.get("XD_3D_DBIAS", "0"), 0) or va(12),     # 0x15100 dbias base
             0,                                         # 0x15110
             int(os.environ.get("XD_3D_ISPCTL", "0"), 0),  # 0x15020 isp_ctl: 0 in iOS's clear (Asahi 0xc000)
             int(os.environ.get("XD_3D_15048", "0"), 0),  # 0x15048: 0 in iOS's clear (Asahi: 0x100000)
             0, 0,                                      # 0x15320 zls pixels, 0x15310
             int(os.environ.get("XD_3D_ZLS", "0"), 0),  # 0x15318 zls_ctrl: 0 in iOS's clear
                                                        # (power-up 0x2000000000022000)
             0, 0, 0, 0,                                # 0x15328..0x15340 depth/stencil bases
             int(os.environ.get("XD_3D_16040", "0"), 0) or va(8),   # 0x16040 (tilemap? TA's headers)
             int(os.environ.get("XD_3D_16048", str(rgn3d << 24)), 0),  # 0x16048 = iOS desc+0x7b8 >> 2
                                                        # = M1's ISP_RGN (4 * rgn_size) << 24, >> 2
                                                        # (plain rgn_size: IPP faults at 0x200040)
             int(os.environ.get("XD_3D_TILECFG", "0x10280"), 0),  # 0x10038 tile_config: iOS =
                                                        # 0x200 | 0x80 | desc+0x78d << 16
             int(os.environ.get("XD_3D_CLUSTER", "0"), 0)]  # cluster 0 -> 0x11890 (M1 keeps a
                                                        # helper program address there: 0 = none)
    op36 = [0x24, fw_va(blka), fw_va(blkb),
            fw_va(pb),                                  # +0x0c PB Info (+0xb8 must be 0)
            fw_va(misc + 0x100),                        # +0x10 launch records
            fw_va(cmd + 0x860), fw_va(cmd + 0x864),     # +0x14/+0x18 -> command words (iOS op36
            fw_va(cmd + 0x890),                         # builder 0xfffffff006b91308: offsets from
                                                        # the table at 0xfffffff00554c1d0)
            0x5a5a, fw_va(cmd), 0, 0, 0,                # +0x20 record value, +0x24 the command,
                                                        # +0x28 ctx, +0x2c, +0x30
            slot if slot is not None else int(os.environ.get("XD_3D_SLOT", "0xffffffff"), 0),  # +0x34: 0x177b4(0, x) switches the
                                                        # data master to fw table 0x8dd30[x]; the
                                                        # current value (0xffffffff) skips it
            0, 0, 0, 0,                                 # +0x38 .. +0x44
            fw_va(cmd + 0x748), fw_va(cmd + 0x8c0),     # +0x48/+0x4c -> command +0x748/+0x8c0 (iOS)
            0, int(os.environ.get("XD_3D_54", "0"), 0),  # +0x50, +0x54 (desc +0x791: nonzero ->
                                                        # per-cluster 0x15028 = 3, else 6)
            0, 0, 0, 0,                                 # +0x58 .. +0x64
            0, 0,                                       # +0x68 u64 sequence
            fw_va(misc)]                                # +0x70 -> u64 counter (1)
    assert len(op36) * 4 == 0x74
    st = lambda off, v: [0x2000000e, fw_va(stamp + off), v]
    prog = op36 + st(0x10, 0x36363636) + [0x201] + st(0, 0x44444444)
    if os.environ.get("XD_3D_END", "ios") == "ios":
        # iOS's tail (16.7.16 kernel encoder 0xfffffff006b91308): op 0x25 (3D
        # end, 0x48 bytes) then op 0x18 (end of program, retires the
        # command). Replaces the lab's op 43 (XD_3D_END=op43).
        off25 = 4 * len(prog)
        op25 = [0x25,
                0,                                      # +0x04 command +0x8b4 (chain value)
                fw_va(stamp + 0x14), 0x18181818,        # +0x08/+0x0c command +0x8a0/+0x8a4: the
                                                        # stamp op 0x18 writes when it retires
                fw_va(pb),                              # +0x10 PB Info (desc +0x808)
                fw_va(slot_blk) if slot_blk else 0,     # +0x14 desc +0x800 (PM slot block)
                1,                                      # +0x18
                fw_va(misc + 0x100),                    # +0x1c launch records
                fw_va(cmd + 0x890), fw_va(cmd + 0x860),  # +0x20, +0x24
                0x5a5a,                                 # +0x28 = op 36 +0x20
                fw_va(cmd), 0,                          # +0x2c command, +0x30 its +0xc
                fw_va(cmd + 0x748),                     # +0x34
                0, 0, 0,                                # +0x38 desc +0x792, +0x3c, +0x40
                fw_va(useq + off25 + 0x48)]             # +0x44 address after the op
        assert len(op25) * 4 == 0x48
        prog += op25 + st(0xc, 0x25252525) + [0x40000018]
    else:
        prog += [0x2b, 0, 0, fw_va(stamp + 4), 0x22222222, 0, 0, 0]
    if v2:
        # op 38's block A: 0x15378, 0x15380, 0x15120..0x15148, 0x16038, 0x16030,
        # 0x11f70, 0x15300, 0x15308, 0x15358, 0x14648 (15 words)
        blk_a = blk_a[:9] + [blk_a[8]] + blk_a[9:13] + [int(os.environ.get("XD_3D_14648", "0"), 0)]
        # block B: 0x10008, 0x15368, 0x15370, 0x10018, 0x15108, 0x15100, 0x15110,
        # 0x15020, 0x15320, 0x15310, 0x15318, 0x15328..0x15340, 0x16040, 0x10038,
        # then per cluster 0x11890 (no 0x15048, no 0x16048)
        blk_b = blk_b[:8] + blk_b[9:17] + [blk_b[18], blk_b[19]]
        rgn_word = int(os.environ.get("XD_3D_16048", str(rgn3d << 24)), 0)
        op38 = [0x26, fw_va(blka), fw_va(blkb),
                0,                                      # +0x0c
                fw_va(misc + 0x100),                    # +0x10 launch records
                0x5a5a,                                 # +0x14 value for the record
                0, 0, 0,                                # +0x18 ctx << 8, +0x1c, +0x20 ctx index
                0, 0, 0,                                # +0x24 skip flag, +0x28, +0x2c
                fw_va(cmd + 0x4a0),                     # +0x30 -> word that must be 0
                fw_va(cmd + 0x5dc),                     # +0x34
                0,                                      # +0x38
                0, 0,                                   # +0x3c u64 sequence
                fw_va(misc)]                            # +0x44 -> u64 counter (1)
        assert len(op38) * 4 == 0x48
        pre = [6 | 2 << 8 | 0x16048 << 12, rgn_word & 0xffffffff, rgn_word >> 32] \
            if os.environ.get("XD_3D_V2_RGN", "1") != "0" else []
        prog = pre + op38 + st(0x10, 0x38383838) + [0x201] + st(0, 0x44444444) \
            + [0x2b, 0, 0, fw_va(stamp + 4), 0x22222222, 0, 0, 0]
    # XD_3D_RGN_FILL=0xb0: the 3D pass reads its own macro-tile array (heap
    # RGN_HEAP, GPU data page RGN_PAGE): the tiler's 16 entries (40 bytes of
    # 5-byte region headers each, offsets/indexes as it writes them) pointing
    # at headers {fill, 0, 0, 0, 0} (the tiler marks tile 0 0xb0, empty ones
    # 0x60/0x70).
    rgn_fake = []
    if os.environ.get("XD_3D_RGN_FILL"):
        rva = GPU_DATA_VA + GPU_PAGE * RGN_PAGE
        hdrs = rva + 0x1000
        ents = []
        for k in range(16):
            a = 40 * k
            ents.append(((a & 0xff) | k << 24 | (0x80 << 24 if k == 15 else 0)) | ((hdrs + (a & ~0xff)) >> 8) << 32)
        fills = [int(v, 0) for v in os.environ["XD_3D_RGN_FILL"].split(",")]   # first headers, then the last repeats
        hb = b"".join(bytes([fills[min(i, len(fills) - 1)]]) + b"\0" * 4 for i in range(16 * 8))
        rgn_fake = poke_blob(RGN_HEAP, struct.pack("<16Q", *ents)) \
            + poke_blob(RGN_HEAP + 0x1000, hb) \
            + gpu_map(heap_pa, rva, RGN_HEAP, GPU_L1B, GPU_L2B, int(os.environ.get("XD_PTE", "1"), 0))
        blk_b[blk_b.index(int(os.environ.get("XD_3D_16040", "0"), 0) or va(8))] = rva
    # further clusters (the firmware reads one u64 per cluster after cluster 0):
    # XD_3D_CLUSTERS="v1,v2"
    blk_b += [int(v, 0) for v in os.environ.get("XD_3D_CLUSTERS", "").split(",") if v]
    w = poke_blob(blka, struct.pack("<15I", *blk_a)) \
        + poke_blob(blkb, struct.pack("<%dQ" % len(blk_b), *blk_b)) \
        + poke_blob(GPU_SHADER + bg_off, bg) + poke_blob(GPU_SHADER + eot_off, eot) \
        + (poke_blob(GPU_SHADER + bg_main, bg_pixel) if bg_pixel else []) \
        + [x for off, blob in eot_data for x in poke_blob(GPU_SHADER + off, blob)] \
        + (poke_blob(EOT_HEAP, bytes(blk)) + gpu_map(heap_pa, GPU_DATA_VA + GPU_PAGE * EOT_PAGE, EOT_HEAP,
                                                     GPU_L1B, GPU_L2B, int(os.environ.get("XD_PTE", "1"), 0))
           if eot_mode == "ios" else []) \
        + (fb_map(heap_pa, FB3D_L1) if eot_mode == "ios" and os.environ.get("XD_3D_PBE_FB") else []) \
        + rgn_fake \
        + (poke_blob(PBE_HEAP, bytes([int(os.environ.get("XD_3D_PBE_FILL", "0xa5"), 0)]) * GPU_PAGE)
           + gpu_map(heap_pa, GPU_DATA_VA + GPU_PAGE * PBE_PAGE, PBE_HEAP, GPU_L1B, GPU_L2B,
                     int(os.environ.get("XD_PTE", "1"), 0))
           if eot_mode == "ios" else []) \
        + [x for off, blob in bg_data for x in poke_blob(GPU_BUFFER + off, blob)]
    # XD_3D_FAKE_TILES=0x60 (or another flag byte): fill the tilemap page with
    # 5-byte region headers {0, 0, 0, 0, flags} before the 3D pass (a 3D-only
    # run; with ta3d the tiler overwrites them), to see whether the 3D pass
    # stalls on reading tile contents.
    fake = os.environ.get("XD_3D_FAKE_TILES")
    if fake:
        w += poke_blob(0x13c000, (b"\0\0\0\0" + bytes([int(fake, 0)])) * (0x800 // 5))
    leaf = int(os.environ.get("XD_PTE", "1"), 0)
    # XD_3D_MAP200=N: map N zeroed pages at GPU VA 0x200000 (the IPP reads
    # there with the iOS region stride 0x16048 = rgn_size; Orchard's A10
    # fragment job likewise needed a page at a low VA).
    for i in range(int(os.environ.get("XD_3D_MAP200", "0"), 0)):
        w += gpu_map(heap_pa, 0x200000 + GPU_PAGE * i, GPU_SPARE, 0x15c000, 0x10d400, leaf)
    # XD_3D_LOWMAP=N: map GPU VA 2 MiB .. N MiB (2 MiB steps) to the zeroed
    # spare page through L2 tables at heap 0x1a0000 (L1 0x15c000, shared with
    # the TA's VA-0 page).
    lowmap = int(os.environ.get("XD_3D_LOWMAP", "0"), 0)
    for t in range(1, lowmap // 2):
        l2 = 0x1a0000 + 0x400 * t
        l1e = (heap_pa + l2) | 3
        w.append("heap %#x %#x %#x" % (0x15c000 + 8 * t, l1e & 0xffffffff, l1e >> 32))
        e = (heap_pa + GPU_SPARE) | leaf
        n = int(os.environ.get("XD_3D_LOWMAP_PAGES", "2"), 0)   # first pages of each 2 MiB
        w += poke_blob(l2, struct.pack("<%dQ" % n, *([e] * n)))
    if lowmap:
        r = (((heap_pa + 0x15c000) >> 12) << 4) | 1
        w.append("heap %#x %#x" % (HEAP_GPU_ROOT, r))
    w += gpu_map(heap_pa, USC_BASE, GPU_SHADER, GPU_L1A, GPU_L2A, leaf)
    if bg_data:                                  # uniform block seen through STATE_BASE
        w += gpu_map(heap_pa, STATE_BASE, GPU_BUFFER, GPU_L1C, GPU_L2C, leaf)
    for page, off in ((1, GPU_BUFFER), (8, 0x13c000), (10, 0x144000), (11, 0x124000), (12, 0x128000)):
        w += gpu_map(heap_pa, va(page), off, GPU_L1B, GPU_L2B, leaf)
    w += [
        # entry: data master 1, queue, index 1, scheduler slot (+0x0c):
        # the TA uses slot 0; sharing it makes the two commands complete in
        # strict order (fw 0x13814), which big renders break.
        "heap %#x 0x1 %#x 0x1 %#x" % (ent, fw_va(q), int(os.environ.get("XD_3D_SCHED_SLOT", "0"), 0)),
        "heap %#x %#x %#x" % (q, fw_va(qstate), fw_va(cmdring)),
        "heap %#x %#x" % (q + 0x08, fw_va(S + 0x9000)),
        "heap %#x %#x" % (q + 0x0c, fw_va(S + 0x6000)),
        "heap %#x 0x1" % (q + 0x20),                       # data master 1
        "heap %#x 0x1" % (q + 0x30),
        "heap %#x 0x1" % (q + 0x38),
        "heap %#x 0x1" % (q + 0x44),
        "heap %#x %#x" % (q + 0x84, fw_va(status)),
        "heap %#x 0x100" % (qstate + 0x50),
        "heap %#x %#x" % (cmdring, fw_va(cmd)),
        "heap %#x %#x" % (cmd, 2 if v2 else 1),            # type 1 (op 36) or 2 (op 38)
        "heap %#x %#x" % (cmd + (0x10 if v2 else 0x1c), fw_va(ctx)),   # context state (0x74 bytes)
        "heap %#x %#x" % (ctx, fw_va(S + 0xe000)),
        "heap %#x %#x" % (S + 0x9004, fw_va(S + 0xa000)),
        "heap %#x %#x" % (S + 0x9008, fw_va(S + 0xf000)),
        "heap %#x %#x" % (S + 0xa004, fw_va(S + 0xb000)),
        # microsequence, completion pointers, completion record (0x18 bytes
        # before the chain value): type 1 +0x14, +0x8d8, +0x89c; type 2 +0x498,
        # +0x608, +0x5b8
        "heap %#x %#x %#x" % (cmd + (0x498 if v2 else 0x14), fw_va(useq), 4 * len(prog)),
        "heap %#x %#x %#x" % (cmd + (0x608 if v2 else 0x8d8), fw_va(misc + 0x200), fw_va(misc + 0x240)),
        # completion record {stamp address, 0, token}: token bits 8-14 pick
        # the scheduling entry. The TA's token is 0x33000033 (entry 0); the 3D
        # command gets its own entry (XD_3D_TOKEN) so the two need not
        # complete in order.
        "heap %#x %#x 0x0 %#x 0x0" % (cmd + (0x5b8 if v2 else 0x89c), fw_va(stamp + 8),
                                      int(os.environ.get("XD_3D_TOKEN", "0x33000133"), 0)),
        "heap %#x 0x1 0x0" % misc,
    ] + poke_blob(useq, struct.pack("<%dI" % len(prog), *prog))
    producer = "heap %#x 0x1" % (idxb + 0x20)              # ring 1 producer index
    if defer:
        DEFERRED.append(producer)
    else:
        w.append(producer)
    return w


def job_ta3d(heap_pa):
    """job_ta on ring 0 (it registers PM slot TA_SLOT and writes its region
    headers) plus job_3d on ring 1 using that slot and parameter buffer,
    the way iOS's 3D pass borrows its TA's slot (op 36 +0x34).

    What makes the 3D pass complete (2026-11-21): 0x16040 = the parameter
    manager's macro-tile array (PB +0xa8, which the tiler fills), 0x16048 =
    rgn_size (iOS: descriptor +0x7b8 >> 2), PB pages start zeroed. The 3D
    command's +0x20/+0x24 (PM slot block, PB Info) are read when it retires
    (as on the A10, Orchard's notes), and PB +0xbc must point to a block."""
    pb = HEAP_SCRATCH + 0x12000
    mtile = GPU_DATA_VA + GPU_PAGE * MTILE_PAGE      # PB +0xa8 page (bc_va in job_ta)
    os.environ.setdefault("XD_PB_FILL", "0")
    os.environ.setdefault("XD_3D_16040", hex(mtile))
    # 0x16048 = rgn_size: 5-byte region headers of one macrotile, in words
    # (20 up to 16 tiles a side, then the macrotiles grow, Orchard)
    os.environ.setdefault("XD_3D_16048", str(rgn_words()))
    cmd3d = HEAP_SCRATCH + 0x30000 + 0x4000
    defer = os.environ.get("XD_3D_AFTER_TA", "1") != "0"
    return job_ta(heap_pa) + job_3d(heap_pa, base=0x30000, pb_off=pb, slot=TA_SLOT, defer=defer,
                                    slot_blk=HEAP_SCRATCH + 0x10400) + [
        "heap %#x %#x %#x" % (cmd3d + 0x20, fw_va(HEAP_SCRATCH + 0x10400), fw_va(pb)),
        "heap %#x %#x" % (pb + 0xbc, fw_va(pb + 0x800)),
    ]


# Animation: frames after the first without restarting the firmware
# (`anim`, after `try --job ta3d` with XD_DRAW_CUBE=1). The submission
# protocol (docs/GPU.md "Lab session 5" and Orchard's driver notes): a new
# command for a queue = its pointer at cmdring[k], a work-ring entry k whose
# +0x08 is the queue's new write index k + 1, the ring's producer index
# k + 1, the doorbell. Per command the token's scheduling entry (bits 8-14)
# advances by one (TA k, 3D k + 1: the 3D queue started at 1). The 3D pass
# goes after the TA's retirement stamp, the next frame after the 3D pass's
# retirement record (Orchard's watermark: the firmware still reads the
# command until then). The parameter-manager state is reset to what frame 0
# started from: zeroed macro-tile array, the slot block, PB cur_id = -1.
ANIM_TA_DONE = HEAP_SCRATCH + 0xd004            # op 0x18 stores 0x22222222
ANIM_3D_DONE = HEAP_SCRATCH + 0x30000 + 0xd008  # the 3D record's token


def anim_token(base, entry):
    return (base & ~0x7f00) | (entry % 128) << 8


def anim_frame(k, t):
    """(TA commands, TA wait, 3D commands, 3D wait) for frame k >= 1: lab
    command lines and (heap offset, value) to wait for."""
    misc, pb = HEAP_SCRATCH + 0x10000, HEAP_SCRATCH + 0x12000
    ta = {"ent": ring_ent(0), "idx": HEAP_PAGES + 0x2000, "q": HEAP_SCRATCH,
          "ring": HEAP_SCRATCH + 0x3000, "cmd": HEAP_SCRATCH + 0x4000}
    S = HEAP_SCRATCH + 0x30000
    d3 = {"ent": ring_ent(1), "idx": HEAP_PAGES + 0x2040, "q": S,
          "ring": S + 0x3000, "cmd": S + 0x4000}
    poke = lambda lines: ["poke " + l for l in lines]
    m = cube_mvp(t)
    mat = [m[r][c] for c in range(4) for r in range(4)]
    npages = TA_HEAP_SIZE // 0x4000
    tok_ta = anim_token(0x33000033, k)
    tok_3d = anim_token(int(os.environ.get("XD_3D_TOKEN", "0x33000133"), 0), k + 1)
    ta_cmds = (["zero heap %#x 0x20" % (HEAP_SCRATCH + 0xd000), "zero heap %#x 0x20" % (S + 0xd000),
                "zero heap %#x %#x" % (MTILE_HEAP, 3 * GPU_PAGE)]
               + poke(poke_blob(GPU_STREAM + VERTS_OFF, struct.pack("<16f", *mat)))
               + poke(poke_blob(misc + 0x400, pm_slot_block(TA_HEAP_VA, npages, GPU_DATA_VA + GPU_PAGE * 13)))
               + poke(["heap %#x %#x" % (misc + 0x460, fw_va(misc + 0x500)),
                       "heap %#x 0xffffffff" % (pb + 0xc),
                       "heap %#x %#x" % (ta["cmd"] + 0x550, tok_ta),
                       "heap %#x %#x" % (ta["ring"] + 4 * (k % RING_ENTRIES), fw_va(ta["cmd"])),
                       "heap %#x 0x0 %#x %#x 0x0" % (ta["ent"] + 0x20 * (k % RING_ENTRIES), fw_va(ta["q"]),
                                                     (k + 1) % RING_ENTRIES),
                       "heap %#x %#x" % (ta["idx"] + 0x20, (k + 1) % RING_ENTRIES)])
               + [DOORBELL])
    d3_cmds = (poke(["heap %#x %#x" % (d3["cmd"] + 0x8a4, tok_3d),
                     "heap %#x %#x" % (d3["ring"] + 4 * (k % RING_ENTRIES), fw_va(d3["cmd"])),
                     "heap %#x 0x1 %#x %#x %#x" % (d3["ent"] + 0x20 * (k % RING_ENTRIES), fw_va(d3["q"]),
                                                   (k + 1) % RING_ENTRIES,
                                                   int(os.environ.get("XD_3D_SCHED_SLOT", "0"), 0)),
                     "heap %#x %#x" % (d3["idx"] + 0x20, (k + 1) % RING_ENTRIES)])
               + [DOORBELL])
    return ta_cmds, (ANIM_TA_DONE, 0x22222222), d3_cmds, (ANIM_3D_DONE, tok_3d)


def anim_loop(n, t0, fps):
    """Endless cube animation from a shell script on the phone: one turn of
    n matrices (XD_CUBE_XRATE=1 makes the rotation periodic) read from
    /tmp/cube.mats in a loop, all ring indices wrapped (mod 256; tokens mod
    128), the event ring acknowledged every frame, the sleep adjusted every
    60 frames toward `fps` (logged to /tmp/anim.fps). Stop: kill the script
    (`pkill -f cube.sh`)."""
    if os.environ.get("XD_CUBE_XRATE") != "1":
        sys.exit("ERROR: run frame 0 and the loop with XD_CUBE_XRATE=1 (a periodic rotation)")
    f1 = anim_frame(1, t0)                     # its frame-independent lines are reused below
    mats = []
    for i in range(n):
        m = cube_mvp(t0 + 2 * math.pi * (i + 1) / n)
        mat = [m[r][c] for c in range(4) for r in range(4)]
        mats += ["poke " + l for l in poke_blob(GPU_STREAM + VERTS_OFF, struct.pack("<16f", *mat))]
    misc, pb = HEAP_SCRATCH + 0x10000, HEAP_SCRATCH + 0x12000
    S = HEAP_SCRATCH + 0x30000
    ta_cmd, ta_ring, ta_ent, ta_idx = HEAP_SCRATCH + 0x4000, HEAP_SCRATCH + 0x3000, ring_ent(0), HEAP_PAGES + 0x2000
    d_cmd, d_ring, d_ent, d_idx = S + 0x4000, S + 0x3000, ring_ent(1), HEAP_PAGES + 0x2040
    fixed = [c for c in f1[0] if c.startswith("zero ")] + [
        c for c in f1[0] if c.startswith("poke heap %#x " % (misc + 0x400)) or
        c.startswith("poke heap %#x " % (misc + 0x460)) or c.startswith("poke heap %#x " % (pb + 0xc))]
    q = lambda c: "'%s'" % c
    slot = int(os.environ.get("XD_3D_SCHED_SLOT", "0"), 0)
    lines = [
        "#!/bin/sh",
        "D=%s; H=$D/heap" % DBG,
        "r() { dd if=$H bs=4 skip=$1 count=1 2>/dev/null | od -An -tx4 | tr -d ' '; }",
        "w() { while [ \"$(r $1)\" != $2 ]; do :; done; }",
        "k=1; S=%d; last=$(cut -d' ' -f1 /proc/uptime | tr -d .)" % max(0, int(1e6 / fps) - 4000),
        "while :; do",
        " while read M; do",
        "  e=$((k % 256)); n=$(((k + 1) % 256))",
        "  printf '%%s\\n' %s \"$M\" \"poke heap %#x $((0x33000033 | (k %% 128) << 8))\" "
        "\"poke heap $((%d + 4 * e)) %d\" \"poke heap $((%d + 32 * e)) 0 %d $n 0\" \"poke heap %d $n\" %s > $D/cmd"
        % (" ".join(q(c) for c in fixed), ta_cmd + 0x550, ta_ring, fw_va(ta_cmd), ta_ent, fw_va(HEAP_SCRATCH),
           ta_idx + 0x20, q(DOORBELL)),
        "  w %d 22222222" % (ANIM_TA_DONE // 4),
        "  t3=$((0x33000033 | ((k + 1) % 128) << 8))",
        "  printf '%%s\\n' \"poke heap %#x $t3\" \"poke heap $((%d + 4 * e)) %d\" "
        "\"poke heap $((%d + 32 * e)) 1 %d $n %d\" \"poke heap %d $n\" %s > $D/cmd"
        % (d_cmd + 0x8a4, d_ring, fw_va(d_cmd), d_ent, fw_va(S), slot, d_idx + 0x20, q(DOORBELL)),
        "  w %d $(printf %%08x $t3)" % (ANIM_3D_DONE // 4),
        "  printf 'poke heap %d 0x%%s\\n' $(r %d) > $D/cmd" % (EVENT_IDX, (EVENT_IDX + 0x20) // 4),
        "  usleep $S",
        "  if [ $((k % 60)) -eq 0 ]; then",
        "   now=$(cut -d' ' -f1 /proc/uptime | tr -d .); d=$((now - last)); last=$now",
        "   S=$((S + (100 - d) * 10000 / 60)); [ $S -lt 0 ] && S=0",
        "   echo \"frame $k: $((6000 / d)) fps, sleep $S us\" > /tmp/anim.fps",
        "  fi",
        "  k=$((k + 1))",
        " done < /tmp/cube.mats",
        "done",
    ]
    for name, text in (("cube.mats", "\n".join(mats) + "\n"), ("cube.sh", "\n".join(lines) + "\n")):
        path = os.path.join(REPO, ".cache", name)
        open(path, "w").write(text)
        subprocess.run(["python3", os.path.join(REPO, "scripts", "host", "push-file.py"), path,
                        "/tmp/" + name, "--mode", "755"], check=True)
    run("(setsid /tmp/cube.sh > /tmp/cube.log 2>&1 &)", quiet=True)
    print("endless cube running on the phone (/tmp/anim.fps; stop: pkill -f cube.sh)")


# what to show after a job (region, offset, length)
JOB_DUMPS = {"ta3d": [("heap", HEAP_SCRATCH + 0xd000, 0x20), ("heap", HEAP_SCRATCH + 0x3d000, 0x20),
                      ("heap", GPU_BUFFER, 0x20)],
             "3d": [("heap", HEAP_SCRATCH + 0xd000, 0x20), ("heap", GPU_BUFFER, 0x20),
                    ("heap", HEAP_SCRATCH + 0x10000, 0x300)],
             "ta": [("heap", HEAP_SCRATCH + 0xd000, 0x20), ("heap", HEAP_SCRATCH + 0x10000, 0x300)],
             "xdtest": [("heap", HEAP_SCRATCH + 0xd000, 0x20), ("heap", GPU_BUFFER, 0x40)],
             "dispatch": [("heap", HEAP_SCRATCH + 0xd000, 0x20), ("heap", GPU_BUFFER, 0x20),
                          ("heap", HEAP_PAGES + 0x2000 + 0x40 * 14, 0xc0),
                          ("heap", HEAP_FWRINGS, 0x80), ("heap", HEAP_FWRINGS + 0x1000, 0x80),
                          ("heap", HEAP_FWRINGS + 0x2000, 0x80), ("heap", HEAP_EVENTS, 0x40)]}

JOBS = {"fb": job_fb, "wait0": job_wait0, "compute0": job_compute0, "compute2": job_compute2,
        "dispatch": job_dispatch, "ta": job_ta, "3d": job_3d, "ta3d": job_ta3d,
        "xdtest": job_xdtest}
JOBS.update({"compute-ring%d" % k: (lambda k=k: job_compute_on(k)) for k in range(13)})


def job_lines(name, heap_pa):
    fn = JOBS[name]
    return fn(heap_pa) if fn.__code__.co_varnames[:1] == ("heap_pa",) and fn.__code__.co_argcount else fn()


def say(msg):
    """One status line on the phone's screen (the framebuffer console,
    /dev/tty0), so a person watching the phone sees what the lab is doing.
    XD_SCREEN=0 turns it off."""
    if os.environ.get("XD_SCREEN", "1") == "0":
        return
    msg = re.sub(r"[^ -~]", "?", msg).replace("'", "")[:76]
    console.run("echo '[gpu-lab] %s' > /dev/tty0" % msg, 10, quiet=True)


def run(cmd, timeout=60, quiet=False):
    code, out = console.run(cmd, timeout, quiet=quiet)
    if code is None:
        sys.exit("ERROR: no answer from the phone for: %s" % cmd[:80])
    return code, out


def lab(line):
    code, out = run("echo '%s' > %s/cmd" % (line, DBG), quiet=True)
    if code:
        print(out)
        sys.exit("ERROR: lab command failed (%d): %s" % (code, line[:80]))


def lab_many(lines, chunk=700):
    """Several lab commands per write (the driver takes one per line)."""
    batch = []
    for line in lines + [None]:
        if line is None or (batch and sum(len(b) + 3 for b in batch) + len(line) > chunk):
            if batch:
                args = " ".join("'%s'" % b for b in batch)
                code, out = run("printf '%%s\\n' %s > %s/cmd" % (args, DBG), quiet=True)
                if code:
                    print(out)
                    sys.exit("ERROR: lab commands failed (%d): %s" % (code, batch[0][:80]))
            batch = []
        if line is not None:
            batch.append(line)


def ensure_debugfs():
    run("[ -d %s ] || mount -t debugfs none /sys/kernel/debug" % DBG, quiet=True)
    code, _ = run("[ -d %s ]" % DBG, quiet=True)
    if code:
        sys.exit("ERROR: %s missing: is the 0003 kernel booted with xdroid_gfx_kf.enable=1?" % DBG)


def info():
    _, out = run("cat %s/info" % DBG, quiet=True)
    vals = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2:
            vals[parts[0]] = parts[1]
    return out, vals


def show_log(n):
    run("dmesg | grep -E 'gfx-kf|RTKit' | tail -n %d" % n)


def dump_lines(heap_off, length=0x20):
    _, out = run("dd if=%s/heap bs=4096 skip=%d count=1 2>/dev/null | head -c %d | od -An -tx1"
                 % (DBG, heap_off // 4096, (heap_off % 4096) + length), quiet=True)
    return out.split("\n")


def dump(region, off, length):
    name = {"win": "window", "heap": "heap"}[region]
    blk = 4096
    first, last = off // blk, (off + length + blk - 1) // blk
    run("dd if=%s/%s bs=%d skip=%d count=%d 2>/dev/null | hexdump -C | sed 's/^/+%#x /'"
        % (DBG, name, blk, first, last - first, first * blk))


def fetch(region, off, length):
    """Raw bytes of the window or heap, through hexdump (about 6 KiB/s)."""
    name = {"win": "window", "heap": "heap"}[region]
    if off % 4096 or length % 4096:
        sys.exit("ERROR: fetch takes 4 KiB-aligned offsets and lengths")
    _, out = run("dd if=%s/%s bs=4096 skip=%d count=%d 2>/dev/null | hexdump -v -e '4/4 \"%%08x \" \"\\n\"'"
                 % (DBG, name, off // 4096, length // 4096), timeout=900, quiet=True)
    words = [int(w, 16) for line in out.split("\n") for w in line.split() if len(w) == 8]
    if len(words) != length // 4:
        sys.exit("ERROR: fetch got %d of %d words" % (len(words), length // 4))
    return struct.pack("<%dI" % len(words), *words)


FW_IMAGE = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))), "firmware", "apple", "gfx-t8015.bin")


def rebind():
    """Fresh start: unbind the lab driver (the GFX domain powers down) and
    bind it again (probe boots the firmware, Fender state from the module
    parameter). The only reset that always works: after a failed boot RTKit
    still thinks the firmware runs, and restart's shutdown request to the
    stopped coprocessor poisons the next boot."""
    dev, drv = "204d20000.gfx-kf", "/sys/bus/platform/drivers/xdroid-gfx-kf"
    # Power the GPU core down through the firmware first: cutting the domain
    # with the core on (Fender state 1) wedged the Fender until a phone
    # reboot (lab session 6). Fails harmlessly if the firmware is dead.
    run("echo 'fender 0' > %s/cmd" % DBG, quiet=True)
    run("echo %s > %s/unbind" % (dev, drv), quiet=True)
    code, _ = run("echo %s > %s/bind" % (dev, drv), timeout=60, quiet=True)
    if code:
        sys.exit("ERROR: rebinding the lab driver failed")
    ensure_debugfs()


def restart_retry(tries=3):
    """Restart the firmware. A crashed coprocessor needs a GFX domain power
    cycle first. A live one must not get one: restart would send its
    shutdown request to a dead coprocessor, the request stays in the mailbox
    and the next boot acknowledges it (RTKit sees AP state 0x10 and fails)."""
    for attempt in range(tries):
        _, out = run("cat %s/info" % DBG, quiet=True)
        if "running" not in out or attempt:
            reset_domain()
        code, _ = run("echo restart > %s/cmd" % DBG, timeout=60, quiet=True)
        if code == 0:
            return
    sys.exit("ERROR: firmware restart failed %d times" % tries)


def reset_domain():
    """Power-cycle the GFX domain: the only reset that revives a crashed coprocessor."""
    run("gfx-power off >/dev/null && gfx-power on >/dev/null", quiet=True)


def crash_words(log):
    words = {}
    for m in re.finditer(r"crashlog: ([0-9a-f]{8}): ((?:[0-9a-f]{8} ){4})", log):
        for i, w in enumerate(m.group(2).split()):
            words[int(m.group(1), 16) + 4 * i] = int(w, 16)
    return words


def crash_summary(log):
    """Registers ('Cgra') and call stack ('Cstc') of a firmware crash, as text."""
    words = crash_words(log)
    regs = [o for o, w in words.items() if w == 0x43726741]
    stack = [o for o, w in words.items() if w == 0x43637374]
    out = []
    if regs:
        r = [words.get(regs[0] + 0x18 + 4 * i, 0) for i in range(17)]
        out.append(" ".join("r%d=%#x" % (i, r[i]) for i in range(13)))
        out.append("sp=%#x lr=%#x pc=%#x cpsr=%#x" % (r[13], r[14], r[15], r[16]))
    if stack:
        n = words.get(stack[0] + 0xc, 0) // 8
        out.append("stack: " + " ".join("%#x" % words.get(stack[0] + 0x18 + 8 * i, 0)
                                          for i in range(min(n, 12))))
    return "\n".join(out) or "no register section"


def crash_pc(log):
    """PC from the crash log's register section ('Cgra'): header, 8 bytes, r0..r15."""
    words = {}
    for m in re.finditer(r"crashlog: ([0-9a-f]{8}): ((?:[0-9a-f]{8} ){4})", log):
        for i, w in enumerate(m.group(2).split()):
            words[int(m.group(1), 16) + 4 * i] = int(w, 16)
    hdr = [o for o, w in words.items() if w == 0x43726741]
    return words.get(hdr[0] + 0x18 + 4 * 15) if hdr else None


def write_layout(extra=()):
    """layout_g10p() (and extra 'heap|win OFF VALUE...' pokes) into fresh buffers."""
    _, vals = info()
    win_pa, heap_pa = int(vals["window"], 0), int(vals["heap"], 0)
    m = layout_g10p(win_pa, heap_pa)
    lab("zero win %#x %#x" % (WIN_INIT, 0x100000 - WIN_INIT))
    lab("zero heap 0 %#x" % HEAP_SIZE)
    pokes = [re.sub(r"VA\+(0x[0-9a-fA-F]+)", lambda x: "%#x" % fw_va(int(x.group(1), 16)), p)
             for p in extra]
    pokes = [re.sub(r"HEAP\+(0x[0-9a-fA-F]+)", lambda x: "%#x" % (heap_pa + int(x.group(1), 16)), p)
             for p in pokes]
    lab_many(m.commands() + ["poke " + p for p in pokes])
    return win_pa, heap_pa


def probe(addr, settle, send=False, job=None):
    """Undefined instruction (Thumb udf #0x5a) at addr; did the firmware reach it?"""
    img = open(FW_IMAGE, "rb").read()
    word_off = addr & ~3
    word = struct.unpack_from("<I", img, word_off)[0]
    shift = 16 if addr & 2 else 0
    patched = (word & ~(0xffff << shift)) | (0xde5a << shift)
    rebind()
    lab_many(["fwpoke %#x %#x" % (word_off, patched)])
    if send:
        write_layout(job_lines(job, int(info()[1]["heap"], 0)) if job else ())
    mark = "gpu-lab-mark-%08x" % (addr ^ int.from_bytes(os.urandom(4), "little"))
    run("echo %s > /dev/kmsg" % mark, quiet=True)
    run("echo restart > %s/cmd" % DBG, timeout=60, quiet=True)   # fails if it crashed early
    run("echo 'fender 1' > %s/cmd" % DBG, quiet=True)   # restart leaves the core off
    if send:
        _, vals = info()
        lab_many(["send 0x20 %#x" % (MSG_INIT | (int(vals["window"], 0) + WIN_INIT))])
    run("sleep %d" % settle, quiet=True)
    _, out = run("dmesg | sed -n '/%s/,$p' | grep -E 'gfx-kf|RTKit'" % mark, quiet=True)
    lab_many(["fwreset"])
    crashed = "firmware crashed" in out
    pc = crash_pc(out)
    if crashed:
        print("    crash PC %s" % ("%#x" % pc if pc is not None else "unknown (no register section)"))
        crashed = pc == addr
    failed = "failed" in out.lower()
    print("%#07x: %s" % (addr, "REACHED (firmware crashed)" if crashed else
                         "restart failed (reached before the handshake?)" if failed else
                         "not reached"))
    for line in out.splitlines():
        if any(k in line.lower() for k in ("crash", "pc", "exception", "far", "lr", "fail")):
            print("    " + line.split("] ", 1)[-1])
    return crashed


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="what", required=True)
    sub.add_parser("info")
    sub.add_parser("restart")
    sub.add_parser("rebind")
    f = sub.add_parser("fender")
    f.add_argument("state", type=int)
    i = sub.add_parser("init")
    i.add_argument("--no-send", action="store_true")
    d = sub.add_parser("dump")
    d.add_argument("region", choices=["win", "heap"])
    d.add_argument("off", type=lambda x: int(x, 0))
    d.add_argument("length", type=lambda x: int(x, 0))
    fe = sub.add_parser("fetch")
    fe.add_argument("region", choices=["win", "heap"])
    fe.add_argument("off", type=lambda x: int(x, 0))
    fe.add_argument("length", type=lambda x: int(x, 0))
    fe.add_argument("file")
    pr = sub.add_parser("probe")
    pr.add_argument("addr", nargs="+", type=lambda x: int(x, 0))
    pr.add_argument("--settle", type=int, default=2)
    pr.add_argument("--send", action="store_true",
                    help="write the layout and send the init message after the restart")
    pr.add_argument("--job", choices=sorted(JOBS), help="with --send: queue this job too")
    t = sub.add_parser("try")
    t.add_argument("--settle", type=int, default=3)
    t.add_argument("--then", action="append", default=[],
                   help="lab command after the init message (repeatable), e.g. "
                        "'send 0x21 0x83000000000000'; HEAP+OFF and WIN+OFF expand to "
                        "physical addresses, VA+OFF to the heap's firmware VA")
    t.add_argument("--job", choices=sorted(JOBS), help="queue a known job (see job_*)")
    t.add_argument("--poke", action="append", default=[],
                   help="extra 'heap OFF VALUE' or 'win OFF VALUE' words before init")
    gd = sub.add_parser("golden", help="write the init layout's window and heap images (for the C port's test)")
    gd.add_argument("outdir")
    gd.add_argument("--win-pa", type=lambda v: int(v, 0), default=0x80c100000)
    gd.add_argument("--heap-pa", type=lambda v: int(v, 0), default=0x80c400000)
    gd.add_argument("--job", choices=sorted(JOBS), help="also write the job's words (job.words, deferred.words)")
    gd.add_argument("--anim-frames", default="", help="also write anim_frame K's lab commands (frame-K.cmds), e.g. 1,300")
    an = sub.add_parser("anim", help="more cube frames without a firmware restart (after try --job ta3d)")
    an.add_argument("--frames", type=int, default=2, help="frames after frame 0")
    an.add_argument("--t0", type=float, default=0.6, help="frame 0's XD_CUBE_T")
    an.add_argument("--dt", type=float, default=0.05, help="rotation per frame (radians)")
    an.add_argument("--fps", type=float, default=0, help="--phone: pace to this rate (0: as fast as possible)")
    an.add_argument("--loop", type=int, default=0, metavar="N",
                    help="endless loop on the phone, N frames per turn (needs XD_CUBE_XRATE=1 for frame 0 too)")
    an.add_argument("--phone", action="store_true",
                    help="run the frames from a shell script on the phone instead of from here")
    lg = sub.add_parser("log")
    lg.add_argument("-n", type=int, default=30)
    c = sub.add_parser("cmd")
    c.add_argument("line")
    args = ap.parse_args()

    if args.what != "golden":                  # golden runs on the Mac only
        ensure_debugfs()
    if args.what == "info":
        print(info()[0])
    elif args.what == "restart":
        restart_retry()
    elif args.what == "rebind":
        rebind()
        print(info()[0])
        show_log(8)
    elif args.what == "fender":
        lab("fender %d" % args.state)
        show_log(3)
    elif args.what == "init":
        _, vals = info()
        win_pa, heap_pa = int(vals["window"], 0), int(vals["heap"], 0)
        m = layout_g10p(win_pa, heap_pa)
        lab("zero win %#x %#x" % (WIN_INIT, 0x100000 - WIN_INIT))
        lab("zero heap 0 %#x" % HEAP_SIZE)
        lab_many(m.commands())
        print("wrote %d words" % sum(len(w) for w in m.words.values()))
        if not args.no_send:
            lab("send 0x20 %#x" % (MSG_INIT | (win_pa + WIN_INIT)))
            run("sleep 1", quiet=True)
            show_log(15)
            print("firmware's copy of the init page:")
            dump("win", WIN_FW_INIT_COPY & ~0xf, 0xa0)
    elif args.what == "dump":
        dump(args.region, args.off, args.length)
    elif args.what == "fetch":
        with open(args.file, "wb") as f:
            f.write(fetch(args.region, args.off, args.length))
    elif args.what == "golden":
        # what write_layout() leaves in the window (from WIN_INIT) and the heap
        # (up to HEAP_MAPPED) after zeroing, for given physical addresses
        m = layout_g10p(args.win_pa, args.heap_pa)
        win, heap = bytearray(0x100000), bytearray(HEAP_MAPPED)
        for region, buf in (("win", win), ("heap", heap)):
            for off, val in m.words[region].items():
                struct.pack_into("<I", buf, off, val)
        os.makedirs(args.outdir, exist_ok=True)
        open(os.path.join(args.outdir, "win.bin"), "wb").write(bytes(win[WIN_INIT:]))
        open(os.path.join(args.outdir, "heap.bin"), "wb").write(bytes(heap))
        open(os.path.join(args.outdir, "pa.txt"), "w").write("%#x %#x\n" % (args.win_pa, args.heap_pa))
        if args.job:
            def words(lines):
                out = {}
                for line in lines:
                    f = line.split()
                    assert f[0] == "heap", line
                    base = int(f[1], 0)
                    for i, v in enumerate(f[2:]):
                        out[base + 4 * i] = int(v, 0)
                return out
            DEFERRED.clear()
            job = words(job_lines(args.job, args.heap_pa))
            deferred = words(DEFERRED)
            for name, ws in (("job.words", job), ("deferred.words", deferred)):
                open(os.path.join(args.outdir, name), "w").write(
                    "".join("%#x %#x\n" % (o, ws[o]) for o in sorted(ws)))
            print("golden job %s: %d words (+%d deferred), heap offsets %#x..%#x" % (
                args.job, len(job), len(deferred), min(job), max(job)))
        for k in (int(v) for v in args.anim_frames.split(",") if v):
            ta_c, _, d_c, _ = anim_frame(k, 0.6 + 2 * math.pi * k / 360)
            open(os.path.join(args.outdir, "frame-%d.cmds" % k), "w").write(
                "".join(c + "\n" for c in ta_c + d_c if not c.startswith("send ")))
        print("golden layout: %d window words, %d heap words -> %s" % (
            len(m.words["win"]), len(m.words["heap"]), args.outdir))
    elif args.what == "anim" and args.loop:
        anim_loop(args.loop, args.t0, args.fps or 60)
    elif args.what == "anim":
        frames = [anim_frame(k, args.t0 + args.dt * k) for k in range(1, args.frames + 1)]
        if not args.phone:
            for k, (ta_c, ta_w, d_c, d_w) in enumerate(frames, 1):
                for cmds, (off, val), what in ((ta_c, ta_w, "TA"), (d_c, d_w, "3D")):
                    lab_many(cmds)
                    for _ in range(40):
                        _, out = run("dd if=%s/heap bs=4 skip=%d count=1 2>/dev/null | od -An -tx4"
                                     % (DBG, off // 4), quiet=True)
                        if out.split() and int(out.split()[-1], 16) == val:
                            break
                    else:
                        sys.exit("frame %d: %s did not finish (%#x != %#x)" % (k, what, off, val))
                    # acknowledge the firmware's completion events (Orchard: with the
                    # event ring full the firmware stops taking work)
                    _, out = run("dd if=%s/heap bs=4 skip=%d count=1 2>/dev/null | od -An -tx4"
                                 % (DBG, (EVENT_IDX + 0x20) // 4), quiet=True)
                    lab_many(["poke heap %#x 0x%s" % (EVENT_IDX, out.split()[-1])])
                print("frame %d done" % k)
        else:
            # one shell script: per frame the lab commands, then busy-wait on the stamps
            lines = ["#!/bin/sh", "D=%s; H=$D/heap" % DBG,
                     "r() { dd if=$H bs=4 skip=$1 count=1 2>/dev/null | od -An -tx4 | tr -d ' '; }",
                     "w() { while [ \"$(r $1)\" != $2 ]; do :; done; }",
                     "t0=$(cut -d' ' -f1 /proc/uptime)"]
            q = lambda c: "'%s'" % c
            for ta_c, ta_w, d_c, d_w in frames:
                lines.append("printf '%%s\\n' %s > $D/cmd" % " ".join(q(c) for c in ta_c))
                lines.append("w %d %08x" % (ta_w[0] // 4, ta_w[1]))
                lines.append("printf '%%s\\n' %s > $D/cmd" % " ".join(q(c) for c in d_c))
                lines.append("w %d %08x" % (d_w[0] // 4, d_w[1]))
                lines.append("printf 'poke heap %#x 0x%%s\\n' $(r %d) > $D/cmd" % (EVENT_IDX, (EVENT_IDX + 0x20) // 4))
                if args.fps:
                    lines.append("usleep %d" % max(0, int(1e6 / args.fps) - 3000))   # the frame itself: ~3 ms
            lines.append("echo frames %d from $t0 to $(cut -d' ' -f1 /proc/uptime)" % len(frames))
            path = os.path.join(REPO, ".cache", "anim.sh")
            open(path, "w").write("\n".join(lines) + "\n")
            subprocess.run(["python3", os.path.join(REPO, "scripts", "host", "push-file.py"), path,
                            "/tmp/anim.sh", "--mode", "755"], check=True)
            run("/tmp/anim.sh", timeout=3600)
    elif args.what == "try":
        say("try %s: resetting the GPU coprocessor" % (args.job or "(layout only)"))
        rebind()
        _, vals = info()
        if int(vals.get("fender", "0"), 0) & 0x1f != 1:   # probe already powered it
            code, _ = run("echo 'fender 1' > %s/cmd" % DBG, quiet=True)
            if code:
                print("(GPU core power-up failed: Fender %s; going on without it)" % vals.get("fender"))
        if args.job:
            args.poke = job_lines(args.job, int(vals["heap"], 0)) + args.poke
        say("writing init data and %d job words" % len(args.poke))
        win_pa, heap_pa = write_layout(args.poke)
        say("booting firmware with our init data, running the job")
        mark = "gpu-lab-try-%08x" % int.from_bytes(os.urandom(4), "little")
        run("echo %s > /dev/kmsg" % mark, quiet=True)
        lab("send 0x20 %#x" % (MSG_INIT | (win_pa + WIN_INIT)))
        run("sleep 1", quiet=True)
        for line in args.then:
            line = re.sub(r"HEAP\+(0x[0-9a-fA-F]+)", lambda x: "%#x" % (heap_pa + int(x.group(1), 16)), line)
            line = re.sub(r"WIN\+(0x[0-9a-fA-F]+)", lambda x: "%#x" % (win_pa + int(x.group(1), 16)), line)
            line = re.sub(r"VA\+(0x[0-9a-fA-F]+)", lambda x: "%#x" % fw_va(int(x.group(1), 16)), line)
            code, _ = run("echo '%s' > %s/cmd" % (line, DBG), quiet=True)
            if code:
                print("(%s failed: firmware already crashed?)" % line)
        if DEFERRED:
            # 3D after the TA: wait for the TA's retirement stamp (op 0x18
            # writes 0x22222222 to TA stamp + 4), then queue ring 1.
            ta_done = HEAP_SCRATCH + 0xd004
            for _ in range(20):
                _, out = run("dd if=%s/heap bs=4 skip=%d count=1 2>/dev/null | od -An -tx4"
                             % (DBG, ta_done // 4), quiet=True)
                if out.split() and int(out.split()[0], 16) == 0x22222222:
                    break
                run("sleep 0.25", quiet=True)
            else:
                print("(TA did not retire: 3D not queued)")
                DEFERRED.clear()
            if DEFERRED:
                say("TA retired; queueing the 3D pass")
                lab_many(["poke " + d for d in DEFERRED] + [DOORBELL])
        run("sleep %d" % args.settle, quiet=True)
        _, out = run("dmesg | sed -n '/%s/,$p' | grep -E 'gfx-kf|RTKit'" % mark, quiet=True)
        if "firmware crashed" in out:
            print("firmware crashed:")
            print(crash_summary(out))
            pc = crash_pc(out)
            say("firmware crashed (pc %s)" % ("%#x" % pc if pc is not None else "?"))
        else:
            print("no crash; messages:")
            for line in out.splitlines():
                if "crashlog" not in line and "send endpoint" not in line:
                    print("  " + line.split("] ", 1)[-1])
        extra = [("heap", int(o, 0), int(n, 0)) for o, n in
                 (d.split(":") for d in os.environ.get("XD_DUMP", "").split(",") if d)]
        for region, off, length in JOB_DUMPS.get(args.job, []) + extra:
            print("%s %#x:" % (region, off))
            dump(region, off, length)
        if args.job == "dispatch" and os.environ.get("XD_SHADER") == "kernel" \
                and "XD_KERNEL" not in os.environ:
            n = int(os.environ.get("XD_THREADS", "1"), 0)
            _, out = run("dd if=%s/heap bs=4096 skip=%d count=4 2>/dev/null | od -An -v -tx4 | head -n %d"
                         % (DBG, GPU_BUFFER // 4096, (n + 3) // 4), timeout=300, quiet=True)
            got = [int(w, 16) for w in out.split()][:n]
            bad = [i for i, w in enumerate(got) if w != (0x600dc0de + i) & 0xffffffff]
            verdict = "ALL CORRECT" if not bad and len(got) == n else "first bad: %s" % bad[:8]
            print("compiled kernel: %d threads, %d correct, %s" % (
                n, n - len(bad) - (n - len(got)), verdict))
            say("GPU kernel, %d threads: %s" % (n, verdict))
        if args.job == "xdtest":
            xdtest_check()
        if args.job in ("3d", "ta3d"):
            _, out = run("[ -x /tmp/peek ] && { /tmp/peek 0x204017018; /tmp/peek 0x204017040 2; "
                         "/tmp/peek 0x204010a08; /tmp/peek 0x204015030; }", quiet=True)
            print("MMU fault (pending, info, VA>>8), events 0x10a08:")
            print(out)
            mark = "".join(dump_lines(GPU_BUFFER, 4)).split()[:4]
            ran = mark == ["3d"] * 4
            say("3D pass: %s" % ("BACKGROUND PROGRAM RAN" if ran else "no background-program store"))
            print("background program marker: %s" % ("WRITTEN" if ran else "not written (%s)" % " ".join(mark)))
        if args.job == "ta":
            _, out = run("[ -x /tmp/peek ] && { /tmp/peek 0x204017018; /tmp/peek 0x204017040 2; "
                         "/tmp/peek 0x204010a08; /tmp/peek 0x204014c28 2; }", quiet=True)
            print("MMU fault (pending, info, VA>>8), events 0x10a08, VDM read pointer:")
            print(out)
            done = "44 44 44 44" in "".join(dump_lines(HEAP_SCRATCH + 0xd000))
            say("tiler: %s" % ("TA DONE" if done else "no TA-done event yet"))
        if args.job == "dispatch":
            _, out = run("[ -x /tmp/peek ] && { /tmp/peek 0x204017018; /tmp/peek 0x204017028; "
                         "/tmp/peek 0x204017040 2; } || echo 'no /tmp/peek (push-file.py "
                         "tools/peek/peek /tmp/peek)'", quiet=True)
            print("MMU fault registers (pending, status, info, VA >> 8):")
            print(out)
            _, out = run("dd if=%s/heap bs=4096 skip=%d count=1 2>/dev/null | head -c 4 | od -An -tx4"
                         % (DBG, GPU_BUFFER // 4096), quiet=True)
            got = out.strip()
            print("GPU output word: %s -> %s" % (got, "SHADER RAN" if got == "%08x" % DISPATCH_MAGIC
                                                  else "not written"))
    elif args.what == "probe":
        for a in args.addr:
            probe(a, args.settle, args.send, args.job)
    elif args.what == "log":
        show_log(args.n)
    elif args.what == "cmd":
        lab(args.line)
        show_log(5)


if __name__ == "__main__":
    main()
