"""Schema-less FlatBuffer dumper (for the __GPU_* metadata of G10 GPU objects)."""
import struct


def u8(b, o): return b[o]
def u16(b, o): return struct.unpack_from("<H", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def i32(b, o): return struct.unpack_from("<i", b, o)[0]


def table_fields(b, t):
    """[(field index, absolute offset, size until next field or table end)]."""
    vt = t - i32(b, t)
    vlen, tlen = u16(b, vt), u16(b, vt + 2)
    fields = []
    for i in range((vlen - 4) // 2):
        fo = u16(b, vt + 4 + 2 * i)
        if fo:
            fields.append((i, t + fo))
    ends = sorted(set([o for _, o in fields] + [t + tlen]))
    return [(i, o, ends[ends.index(o) + 1] - o) for i, o in fields]


def looks_offset(b, o):
    if o + 4 > len(b):
        return False
    tgt = o + u32(b, o)
    return o < tgt < len(b)


def dump(b, t=None, indent="", depth=0, seen=None):
    seen = seen if seen is not None else set()
    if t is None:
        t = u32(b, 0)
    if t in seen or depth > 6:
        print(indent + "(table %#x again)" % t)
        return
    seen.add(t)
    for i, o, size in table_fields(b, t):
        raw = b[o:o + size]
        line = "%sf%-2d @%#05x: %s" % (indent, i, o, raw.hex(" "))
        if size == 4 and looks_offset(b, o):
            tgt = o + u32(b, o)
            n = u32(b, tgt) if tgt + 4 <= len(b) else 0
            s = b[tgt + 4:tgt + 4 + n] if 0 < n < 256 else b""
            if s and all(32 <= c < 127 for c in s):
                print(line + '  -> "%s"' % s.decode())
                continue
            print(line + "  -> %#x (vector len %d or table)" % (tgt, n))
            try:
                if i32(b, tgt) and abs(i32(b, tgt)) < 0x200:
                    dump(b, tgt, indent + "    ", depth + 1, seen)
            except struct.error:
                pass
        else:
            print(line)
