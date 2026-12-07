#!/usr/bin/env python3
"""Fetch iOS's dyld shared cache (user-space frameworks and drivers) for RE.

    scripts/host/ios-dyld.py fetch        # system cryptex dmg -> .cache/ios/ (2.7 GB)
    scripts/host/ios-dyld.py extract      # mount it read-only, copy the dyld cache
    scripts/host/ios-dyld.py fetch-os     # main OS dmg -> .cache/ios/ (4.7 GB)
    scripts/host/ios-dyld.py extract-os   # copy AGXMetalA11.bundle's files (ds.g10p, ...)

The GPU's command buffers, including the SKU programs the GPU firmware
runs, are built by iOS's user-space Metal driver, which lives in the dyld
shared cache of the "Cryptex1,SystemOS" image of the IPSW that Orchard's
D221 recipe pins (the same IPSW scripts/host/ios-files.py reads). Apple's
files: everything stays in .cache/ios/ (git-ignored). macOS only (hdiutil).
docs/GPU.md has the context.
"""

import importlib.util
import io
import json
import os
import plistlib
import shutil
import struct
import subprocess
import sys
import time
import urllib.request
import zlib
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(REPO, ".cache", "ios")
DMG = os.path.join(OUT, "system-cryptex.dmg")
OS_DMG = os.path.join(OUT, "os.dmg")
BUNDLE = "System/Library/Extensions/AGXMetalA11.bundle"
DYLD = os.path.join(OUT, "dyld")

spec = importlib.util.spec_from_file_location("ios_files", os.path.join(HERE, "ios-files.py"))
ios_files = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ios_files)


def die(msg):
    sys.exit("ERROR: " + msg)


def ipsw_url():
    pin = ios_files.pins()
    url = ("https://raw.githubusercontent.com/OrchardLinux/orchard/%s/devices/d221/firmware.json"
           % pin["ORCHARD_COMMIT"])
    with urllib.request.urlopen(url, timeout=60) as r:
        return json.load(r)["ipsw"]["url"]


def fetch(role="Cryptex1,SystemOS", DMG=DMG):
    """Download the member through range requests with retries, inflating
    as it goes (zipfile's own streaming gave up on a network hiccup)."""
    os.makedirs(OUT, exist_ok=True)
    url = ipsw_url()
    remote = ios_files.HTTPRange(url)
    archive = zipfile.ZipFile(io.BufferedReader(remote, buffer_size=1 << 20))
    manifest = plistlib.loads(archive.read("BuildManifest.plist"))
    member = manifest["BuildIdentities"][0]["Manifest"][role]["Info"]["Path"]
    info = archive.getinfo(member)
    size = info.file_size
    if os.path.exists(DMG) and os.path.getsize(DMG) == size:
        print("already there: %s" % DMG)
        return
    if info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
        die("%s: unsupported compression %d" % (member, info.compress_type))
    # data starts after the local header: 30 bytes + name + extra
    hdr = bytearray(30)
    remote.seek(info.header_offset)
    remote.readinto(hdr)
    name_len, extra_len = struct.unpack_from("<HH", hdr, 26)
    start = info.header_offset + 30 + name_len + extra_len
    csize = info.compress_size
    inflate = zlib.decompressobj(-15) if info.compress_type == zipfile.ZIP_DEFLATED else None
    part = DMG + ".part"
    print("==> %s (%.2f GB, %.2f GB in the IPSW) -> %s" % (member, size / 1e9, csize / 1e9, DMG))
    step, pos, done = 64 << 20, 0, 0
    with open(part, "wb") as dst:
        while pos < csize:
            end = min(pos + step, csize) - 1
            for attempt in range(10):
                try:
                    req = urllib.request.Request(url, headers={"Range": "bytes=%d-%d" % (start + pos, start + end)})
                    with urllib.request.urlopen(req, timeout=300) as r:
                        data = r.read()
                    if len(data) != end - pos + 1:
                        raise IOError("short read %d" % len(data))
                    break
                except Exception as e:      # network hiccups: retry this range
                    print("    retry %d: %s" % (attempt + 1, e), flush=True)
                    time.sleep(5)
            else:
                die("download keeps failing at %d" % pos)
            pos += len(data)
            out = inflate.decompress(data) if inflate else data
            dst.write(out)
            done += len(out)
            print("    %5.1f%%" % (100.0 * pos / csize), flush=True)
        if inflate:
            dst.write(inflate.flush())
    if os.path.getsize(part) != size:
        die("got %d bytes, expected %d" % (os.path.getsize(part), size))
    os.replace(part, DMG)


def mount(dmg):
    if not os.path.exists(dmg):
        die("%s is missing: run the fetch first" % dmg)
    out = subprocess.run(["hdiutil", "attach", "-readonly", "-nobrowse", "-plist", dmg],
                         check=True, capture_output=True).stdout
    mounts = [e["mount-point"] for e in plistlib.loads(out)["system-entities"] if "mount-point" in e]
    if not mounts:
        die("hdiutil mounted nothing")
    return mounts[0]


def extract_os():
    root = mount(OS_DMG)
    try:
        dst = os.path.join(OUT, os.path.basename(BUNDLE))
        if os.path.exists(dst):
            shutil.rmtree(dst)
        shutil.copytree(os.path.join(root, BUNDLE), dst, symlinks=True)
        for dirpath, _, files in os.walk(dst):
            for name in sorted(files):
                path = os.path.join(dirpath, name)
                print("    %-60s %10d" % (os.path.relpath(path, OUT), os.path.getsize(path)))
    finally:
        subprocess.run(["hdiutil", "detach", root], check=False, capture_output=True)


def extract():
    mounts = [mount(DMG)]
    try:
        caches = os.path.join(mounts[0], "System", "Library", "Caches", "com.apple.dyld")
        os.makedirs(DYLD, exist_ok=True)
        for name in sorted(os.listdir(caches)):
            shutil.copy2(os.path.join(caches, name), os.path.join(DYLD, name))
            print("    %s" % name)
    finally:
        subprocess.run(["hdiutil", "detach", mounts[0]], check=False, capture_output=True)


if __name__ == "__main__":
    cmds = {"fetch": fetch, "extract": extract, "extract-os": extract_os,
            "fetch-os": lambda: fetch("OS", OS_DMG)}
    if len(sys.argv) != 2 or sys.argv[1] not in cmds:
        die("usage: ios-dyld.py " + " | ".join(cmds))
    cmds[sys.argv[1]]()
