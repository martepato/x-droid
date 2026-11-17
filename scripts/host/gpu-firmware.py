#!/usr/bin/env python3
"""Extract the A11 GPU coprocessor firmware from iOS's kernelcache.

    scripts/host/ios-files.py       # once: fetches .cache/ios/kernelcache.macho
    scripts/host/gpu-firmware.py    # writes firmware/apple/gfx-t8015.bin

The firmware of the GPU's coprocessor (gfx-kf) ships inside the kext
com.apple.AGXFirmwareKextG10PRTBuddy as __TEXT,__const: a "\\0Release\\0"
header followed by the raw image, which starts with a 32-bit ARM reset vector.
iOS copies the image to the coprocessor's window at device address 0. Apple's
code: it goes to firmware/ (git-ignored), never into git. docs/GPU.md.
"""

import os
import plistlib
import re
import struct
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
KERNELCACHE = os.path.join(REPO, ".cache", "ios", "kernelcache.macho")
OUT = os.path.join(REPO, "firmware", "apple", "gfx-t8015.bin")
KEXT = "com.apple.AGXFirmwareKextG10PRTBuddy"
HEADER = b"\0Release\0"


def die(msg):
    sys.exit("ERROR: " + msg)


def segments(data, base):
    """[(segname, vmaddr, fileoff, filesize, [(sectname, addr, size)])]"""
    if data[base:base + 4] != b"\xcf\xfa\xed\xfe":
        die("not an arm64 Mach-O at %#x" % base)
    ncmds = struct.unpack_from("<I", data, base + 16)[0]
    off, out = base + 32, []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", data, off)
        if cmd == 0x19:     # LC_SEGMENT_64
            name = data[off + 8:off + 24].rstrip(b"\0").decode()
            vmaddr, _, fileoff, filesize = struct.unpack_from("<4Q", data, off + 24)
            nsect = struct.unpack_from("<I", data, off + 64)[0]
            sects = []
            for i in range(nsect):
                so = off + 72 + 80 * i
                sects.append((data[so:so + 16].rstrip(b"\0").decode(),
                              *struct.unpack_from("<QQ", data, so + 32)))
            out.append((name, vmaddr, fileoff, filesize, sects))
        off += size
    return out


def main():
    if not os.path.exists(KERNELCACHE):
        die("%s is missing; run scripts/host/ios-files.py first" % KERNELCACHE)
    data = open(KERNELCACHE, "rb").read()
    segs = segments(data, 0)

    def v2f(va):
        for _, vmaddr, fileoff, filesize, _ in segs:
            if vmaddr <= va < vmaddr + filesize:
                return fileoff + va - vmaddr
        die("address %#x not in the kernelcache" % va)

    info = [s for s in segs if s[0] == "__PRELINK_INFO"][0]
    blob = data[info[2]:info[2] + info[3]]
    xml = blob[blob.find(b"<dict>"):blob.rfind(b"</dict>") + 7]
    ids = {}

    def keep(m):
        ids[m.group(3)] = b"<%s%s>%s</%s>" % (m.group(1), m.group(2), m.group(4), m.group(1))
        return ids[m.group(3)]
    xml = re.sub(rb'<(\w+)([^>]*?) ID="(\d+)"[^>]*>(.*?)</\1>', keep, xml, flags=re.S)
    xml = re.sub(rb'<(\w+)[^>]*? IDREF="(\d+)"\s*/>', lambda m: ids[m.group(2)], xml)
    xml = re.sub(rb"<integer[^>]*>", b"<integer>", xml)
    kexts = plistlib.loads(b'<?xml version="1.0"?><plist version="1.0">' + xml + b"</plist>")
    entry = [k for k in kexts["_PrelinkInfoDictionary"] if k.get("CFBundleIdentifier") == KEXT]
    if not entry:
        die("%s not in this kernelcache" % KEXT)

    for name, _, _, _, sects in segments(data, v2f(entry[0]["_PrelinkExecutableLoadAddr"])):
        for sname, addr, size in sects:
            if name == "__TEXT" and sname == "__const":
                const = data[v2f(addr):v2f(addr) + size]
                break
    if not const.startswith(HEADER):
        die("unexpected firmware container (no %r header)" % HEADER)
    image = const[len(HEADER):]
    vector = struct.unpack_from("<I", image)[0]
    if vector >> 24 != 0xea:
        die("image does not start with an ARM branch (%#010x)" % vector)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as f:
        f.write(image)
    print("wrote %s (%#x bytes, reset vector %#010x)" % (os.path.relpath(OUT, REPO), len(image), vector))


if __name__ == "__main__":
    main()
