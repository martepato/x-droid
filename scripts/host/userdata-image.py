#!/usr/bin/env python3
"""Android's ext4 userdata image, made on the Mac (docs/STORAGE.md).

    scripts/host/userdata-image.py make [--size-gib 16]
        .cache/userdata/userdata.img (sparse) and userdata.uuid, formatted
        with Android's own mke2fs from platform-tools and its mke2fs.conf
        (what `fastboot format` would use), plus the features Android's
        fs_mgr gives /data (512-byte inodes for project IDs, quota with
        user, group and project quota, metadata_csum). Refuses to overwrite.
    scripts/host/userdata-image.py stream > records
        the non-zero 4 KiB blocks of that image as an XDPATCH1 stream for
        `xd-ios-file patch` on iOS (a few MB instead of 16 GiB over SSH).
    scripts/host/userdata-image.py sha256
        SHA-256 of the whole image, zeros included, to compare with
        `xd-ios-file sha256` on iOS.

The phone side never formats anything: the file iOS writes is the finished
file system. The image and its UUID stay in .cache (git-ignored).
"""

import argparse
import hashlib
import os
import struct
import subprocess
import sys
import uuid

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
D = os.environ.get("XD_USERDATA_DIR", os.path.join(REPO, ".cache", "userdata"))
IMG = os.path.join(D, "userdata.img")
UUID = os.path.join(D, "userdata.uuid")
PT = os.path.join(REPO, ".cache", "platform-tools-dl", "platform-tools")
BS = 4096
CHUNK = 1 << 20


def make(size_gib):
    if os.path.exists(IMG) or os.path.exists(UUID):
        sys.exit(f"ERROR: {IMG} or {UUID} exists; move them away first")
    os.makedirs(D, exist_ok=True)
    u = str(uuid.uuid4())
    size = size_gib << 30
    with open(IMG, "wb") as f:
        f.truncate(size)
    env = dict(os.environ, MKE2FS_CONFIG=os.path.join(PT, "mke2fs.conf"))
    cmd = [os.path.join(PT, "mke2fs"), "-F", "-q", "-t", "ext4", "-b", "4096", "-I", "512",
           "-O", "quota,project,metadata_csum,64bit",
           "-E", "quotatype=usrquota:grpquota:prjquota,lazy_itable_init=1,lazy_journal_init=1,nodiscard",
           "-U", u, "-L", "userdata", IMG, str(size // BS)]
    print(" ".join(cmd))
    subprocess.run(cmd, check=True, env=env)
    e2fsck = "/opt/homebrew/opt/e2fsprogs/sbin/e2fsck"
    if os.path.exists(e2fsck):
        subprocess.run([e2fsck, "-n", "-f", IMG], check=True)
    with open(UUID, "w") as f:
        f.write(u + "\n")
    used = os.stat(IMG).st_blocks * 512
    print(f"{IMG}: {size} bytes, {used} allocated on the Mac; uuid in {UUID}")


def data_ranges(fd, size):
    """(start, end) ranges that may hold data; SEEK_DATA/SEEK_HOLE if possible."""
    if not hasattr(os, "SEEK_DATA"):
        yield 0, size
        return
    pos = 0
    while pos < size:
        try:
            start = os.lseek(fd, pos, os.SEEK_DATA)
        except OSError:
            return
        end = os.lseek(fd, start, os.SEEK_HOLE)
        yield start - start % BS, min(size, end + (-end) % BS)
        pos = end


def stream():
    size = os.path.getsize(IMG)
    out = sys.stdout.buffer
    out.write(b"XDPATCH1" + struct.pack("<Q", size))
    zero = bytes(BS)
    records = nbytes = 0
    fd = os.open(IMG, os.O_RDONLY)
    run_off, run = None, bytearray()

    def flush():
        nonlocal run_off, run, records, nbytes
        if run:
            out.write(struct.pack("<QI", run_off, len(run)) + run)
            records += 1
            nbytes += len(run)
        run_off, run = None, bytearray()

    for start, end in data_ranges(fd, size):
        off = start
        while off < end:
            buf = os.pread(fd, min(CHUNK, end - off), off)
            for i in range(0, len(buf), BS):
                blk = buf[i:i + BS]
                if blk == zero or len(blk) < BS:
                    flush()
                    continue
                if run_off is not None and run_off + len(run) == off + i and len(run) < CHUNK:
                    run += blk
                else:
                    flush()
                    run_off, run = off + i, bytearray(blk)
            off += len(buf)
    flush()
    out.write(struct.pack("<QI", 0xFFFFFFFFFFFFFFFF, 0))
    out.flush()
    os.close(fd)
    print(f"stream: {records} records, {nbytes} bytes of {size}", file=sys.stderr)


def sha256():
    h = hashlib.sha256()
    with open(IMG, "rb") as f:
        while True:
            b = f.read(16 * CHUNK)
            if not b:
                break
            h.update(b)
    print(f"{h.hexdigest()}  {IMG}")


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("make")
    m.add_argument("--size-gib", type=int, default=16)
    sub.add_parser("stream")
    sub.add_parser("sha256")
    a = p.parse_args()
    if a.cmd == "make":
        make(a.size_gib)
    elif a.cmd == "stream":
        stream()
    else:
        sha256()


if __name__ == "__main__":
    main()
