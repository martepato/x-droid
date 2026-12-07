#!/usr/bin/env python3
"""Fetch iOS's kernelcache and our board's device tree for reverse engineering.

    scripts/host/ios-files.py

Reads only the two members it needs from the iOS IPSW that Orchard's D221
recipe pins (HTTP range requests, about 18 MB instead of 6 GB) and writes,
into .cache/ios/ (git-ignored: Apple's files, never committed):

    kernelcache.macho   the arm64 kernel with all kexts (prelinked)
    adt.bin             DeviceTree.d221ap, decompressed (Apple's device tree)

Decompression (LZFSE) uses macOS's libcompression, or on Linux the lzfse
tool (apt: lzfse); the Android build runs this for the GPU firmware.
Used for the GPU bring-up (docs/GPU.md, "iOS side").
"""

import ctypes
import http.client
import io
import json
import os
import re
import struct
import subprocess
import sys
import urllib.request
import zipfile

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(REPO, ".cache", "ios")
MEMBERS = {
    "kernelcache.release.iphone10b": "kernelcache.macho",
    "Firmware/all_flash/DeviceTree.d221ap.im4p": "adt.bin",
}


def die(msg):
    sys.exit("ERROR: " + msg)


def pins():
    values = {}
    for line in open(os.path.join(REPO, "pins.env")):
        m = re.match(r'^([A-Z0-9_]+)="(.*)"\s*$', line)
        if m:
            values[m.group(1)] = m.group(2)
    return values


class HTTPRange(io.RawIOBase):
    """A remote file zipfile can seek in; reads become range requests."""

    def __init__(self, url):
        self.url, self.pos = url, 0
        with urllib.request.urlopen(urllib.request.Request(url, method="HEAD"), timeout=60) as r:
            self.size = int(r.headers["Content-Length"])

    def seekable(self):
        return True

    def readable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=0):
        self.pos = {0: offset, 1: self.pos + offset, 2: self.size + offset}[whence]
        return self.pos

    def readinto(self, buffer):
        count = min(len(buffer), self.size - self.pos)
        if count <= 0:
            return 0
        req = urllib.request.Request(
            self.url, headers={"Range": "bytes=%d-%d" % (self.pos, self.pos + count - 1)})
        for _ in range(6):     # proxies sometimes cut a range reply short
            try:
                with urllib.request.urlopen(req, timeout=300) as r:
                    data = r.read()
                if len(data) == count:
                    break
            except (OSError, http.client.HTTPException):
                pass
        else:
            raise IOError("range read failed at %d" % self.pos)
        buffer[:len(data)] = data
        self.pos += len(data)
        return len(data)


def lzfse(blob, capacity):
    if sys.platform != "darwin":
        start = blob.find(b"bvx2")
        if start < 0:
            die("no LZFSE payload in the IM4P")
        try:
            out = subprocess.run(["lzfse", "-decode"], input=blob[start:], stdout=subprocess.PIPE,
                                 check=True).stdout
        except (OSError, subprocess.CalledProcessError) as e:
            die("lzfse -decode failed (apt: lzfse): %s" % e)
        if not out:
            die("LZFSE decompression failed")
        return out
    lib = ctypes.CDLL("/usr/lib/libcompression.dylib")
    lib.compression_decode_buffer.restype = ctypes.c_size_t
    lib.compression_decode_buffer.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                              ctypes.c_size_t, ctypes.c_void_p, ctypes.c_int]
    start = blob.find(b"bvx2")
    if start < 0:
        die("no LZFSE payload in the IM4P")
    dst = ctypes.create_string_buffer(capacity)
    n = lib.compression_decode_buffer(dst, capacity, blob[start:], len(blob) - start, None, 0x801)
    if n == 0:
        die("LZFSE decompression failed")
    return dst.raw[:n]


def thin(macho):
    """The kernelcache payload is a fat file with one arm64 slice."""
    if macho[:4] == b"\xca\xfe\xba\xbe":
        _, _, off, size, _ = struct.unpack_from(">5I", macho, 8)
        return macho[off:off + size]
    return macho


def main():
    pin = pins()
    url = "https://raw.githubusercontent.com/OrchardLinux/orchard/%s/devices/d221/firmware.json" % pin["ORCHARD_COMMIT"]
    with urllib.request.urlopen(url, timeout=60) as r:
        ipsw = json.load(r)["ipsw"]
    print("==> iOS %s (%s) IPSW, reading two members" % (ipsw["version"], ipsw["build"]))
    archive = zipfile.ZipFile(io.BufferedReader(HTTPRange(ipsw["url"]), buffer_size=1 << 20))
    os.makedirs(OUT, exist_ok=True)
    for member, name in MEMBERS.items():
        raw = archive.read(member)
        data = lzfse(raw, 200 << 20)
        if name == "kernelcache.macho":
            data = thin(data)
            if data[:4] != b"\xcf\xfa\xed\xfe":
                die("kernelcache is not an arm64 Mach-O")
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(data)
        print("    %-45s -> .cache/ios/%s (%d bytes)" % (member, name, len(data)))


if __name__ == "__main__":
    main()
