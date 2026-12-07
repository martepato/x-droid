"""Reader for AGXMetalA11.bundle/ds.g10p, Apple's precompiled G10 driver shaders.

Container (iPhOmarchy, GPU-WIP/kb/A11-GPU-G10P-ISA.md): 'LPPM', count at
+0x28, data at [+0x20], then 48-byte records {32-byte id, u64 offset (from
the data start), u64 size}. Each record is a Mach-O object for the GPU
(cputype 0x01000013) with __TEXT,__text (the code) and __GPU_* metadata
sections.
"""
import os
import re
import struct

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PATH = os.path.join(REPO, ".cache", "ios", "AGXMetalA11.bundle", "ds.g10p")


def records(path=PATH):
    d = open(path, "rb").read()
    assert d[:4] == b"LPPM"
    data_start, count = struct.unpack_from("<QQ", d, 0x20)
    out = []
    for i in range(count):
        rid = d[0x30 + 48 * i:0x30 + 48 * i + 32]
        off, size = struct.unpack_from("<QQ", d, 0x30 + 48 * i + 32)
        out.append((i, rid, d[data_start + off:data_start + off + size]))
    return out


def sections(obj):
    """{(segname, sectname): bytes} of a GPU Mach-O object."""
    ncmds = struct.unpack_from("<I", obj, 16)[0]
    off, out = 32, {}
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", obj, off)
        if cmd == 0x19:
            nsect = struct.unpack_from("<I", obj, off + 64)[0]
            for j in range(nsect):
                so = off + 72 + 80 * j
                sect = obj[so:so + 16].rstrip(b"\0").decode()
                seg = obj[so + 16:so + 32].rstrip(b"\0").decode()
                addr, sz, fo = struct.unpack_from("<QQI", obj, so + 32)
                out[(seg, sect)] = obj[fo:fo + sz]
        off += size
    return out


def names(obj):
    """Printable strings in the metadata sections (kernel and source names)."""
    secs = sections(obj)
    found = []
    for (seg, sect), blob in secs.items():
        if seg.startswith("__GPU"):
            found += [m.group().decode() for m in re.finditer(rb"[\x20-\x7e]{6,}", blob)]
    return found
