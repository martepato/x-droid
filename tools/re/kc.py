"""iOS kernelcache helpers: kexts, segments, sections, arm64 disassembly."""
import functools
import os
import pickle
import plistlib
import re
import struct

import capstone

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# XD_KC selects another kernelcache (e.g. .cache/ios1611/kernelcache.macho,
# the phone's own iOS 16.1.1); default: the pinned 16.7.16 one.
KC = os.environ.get("XD_KC") or os.path.join(REPO, ".cache", "ios", "kernelcache.macho")
TAG = "" if "XD_KC" not in os.environ else "-" + os.path.basename(os.path.dirname(os.path.abspath(KC)))
data = open(KC, "rb").read()


def segments(base):
    """[(segname, vmaddr, fileoff, filesize, [(sectname, addr, size)])] of the Mach-O at base."""
    ncmds = struct.unpack_from("<I", data, base + 16)[0]
    off, out = base + 32, []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", data, off)
        if cmd == 0x19:
            name = data[off + 8:off + 24].rstrip(b"\0").decode()
            vmaddr, _, fileoff, filesize = struct.unpack_from("<4Q", data, off + 24)
            nsect = struct.unpack_from("<I", data, off + 64)[0]
            sects = [(data[off + 72 + 80 * i:off + 88 + 80 * i].rstrip(b"\0").decode(),
                      *struct.unpack_from("<QQ", data, off + 72 + 80 * i + 32)) for i in range(nsect)]
            out.append((name, vmaddr, fileoff, filesize, sects))
        off += size
    return out


SEGS = segments(0)


def v2f(va):
    for _, vmaddr, fileoff, filesize, _ in SEGS:
        if vmaddr <= va < vmaddr + filesize:
            return fileoff + va - vmaddr
    raise KeyError(hex(va))


def f2v(fo):
    for _, vmaddr, fileoff, filesize, _ in SEGS:
        if fileoff <= fo < fileoff + filesize:
            return vmaddr + fo - fileoff
    return None


def rd(va, n):
    o = v2f(va)
    return data[o:o + n]


def u32(va): return struct.unpack("<I", rd(va, 4))[0]
def u64(va): return struct.unpack("<Q", rd(va, 8))[0]


def cstr(va, n=256):
    b = rd(va, n)
    return b[:b.find(b"\0")].decode("latin1")


@functools.lru_cache()
def kexts():
    info = [s for s in SEGS if s[0] == "__PRELINK_INFO"][0]
    blob = data[info[2]:info[2] + info[3]]
    xml = blob[blob.find(b"<dict>"):blob.rfind(b"</dict>") + 7]
    ids = {}

    def keep(m):
        ids[m.group(3)] = b"<%s%s>%s</%s>" % (m.group(1), m.group(2), m.group(4), m.group(1))
        return ids[m.group(3)]
    xml = re.sub(rb'<(\w+)([^>]*?) ID="(\d+)"[^>]*>(.*?)</\1>', keep, xml, flags=re.S)
    xml = re.sub(rb'<(\w+)[^>]*? IDREF="(\d+)"\s*/>', lambda m: ids[m.group(2)], xml)
    xml = re.sub(rb"<integer[^>]*>", b"<integer>", xml)
    d = plistlib.loads(b'<?xml version="1.0"?><plist version="1.0">' + xml + b"</plist>")
    return {k.get("CFBundleIdentifier"): k for k in d["_PrelinkInfoDictionary"]}


def kext_segs(bundle):
    return segments(v2f(kexts()[bundle]["_PrelinkExecutableLoadAddr"]))


def kext_sect(bundle, seg, sect):
    for name, _, _, _, sects in kext_segs(bundle):
        if name == seg:
            for s, a, sz in sects:
                if s == sect:
                    return a, sz
    raise KeyError((seg, sect))


md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
md.skipdata = True


def dis(va, n=40):
    for i in md.disasm(rd(va, 4 * n), va):
        print("%x  %-8s %s" % (i.address, i.mnemonic, i.op_str))


def kext_insns(bundle):
    """[(addr, mnemonic, op_str)] of a kext's __text, cached in .cache/re/."""
    cache = os.path.join(REPO, ".cache", "re", "kext-%s%s.pkl" % (bundle, TAG))
    if os.path.exists(cache):
        return pickle.load(open(cache, "rb"))
    a, sz = kext_sect(bundle, "__TEXT_EXEC", "__text")
    ins = [(i.address, i.mnemonic, i.op_str) for i in md.disasm(rd(a, sz), a)]
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    pickle.dump(ins, open(cache, "wb"))
    return ins
