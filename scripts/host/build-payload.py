#!/usr/bin/env python3
"""Assemble the phase 1 Linux payload from out/ (macOS or Linux).

    scripts/host/build-payload.py                      # bootargs from out/bootargs.txt
    scripts/host/build-payload.py --extra pd_ignore_unused

Needs only what the last full build left in out/ (m1n1.bin, dtbs/, Image.gz,
initramfs.gz, Pongo.bin), so a change to the GPU tools or to firmware/ does
not need the Linux build machine. Only the kernel and m1n1 do
(scripts/build/build-bootchain.sh, which calls this script for its payload
step too).

Adds to upstream's ramdisk, as a second cpio archive:
  /usr/bin/regread, gfx-power, pvr-test, pvr-cube, pvr-compute
                               compiled from tools/regread (freestanding
                               aarch64; clang + ld.lld, on macOS:
                               brew install lld)
  /usr/bin/gpu-probe           tools/regread/gpu-probe
  /lib/firmware/...            everything in firmware/ except its README

Writes out/m1n1-linux-<board>.bin, out/m1n1-linux-<board>-nofw.bin (upstream
ramdisk only), out/bootargs.txt and out/SHA256SUMS, which boot.sh checks.
"""

import argparse
import glob
import gzip
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(REPO, "out")
TOOLS = os.path.join(REPO, "tools", "regread")
FIRMWARE = os.path.join(REPO, "firmware")
DEFAULT_BOOTARGS = "earlycon console=tty0 console=ttySAC0,115200 loglevel=7"
C_TOOLS = ["regread", "gfx-power", "pvr-test", "pvr-cube", "pvr-compute", "kexec-load", "kms-flip"]
SCRIPTS = ["gpu-probe"]
LD_LLD_CANDIDATES = ["/opt/homebrew/bin/ld.lld", "/opt/homebrew/opt/lld/bin/ld.lld",
                     "/usr/local/bin/ld.lld", "/usr/lib/llvm-18/bin/ld.lld"]


def die(msg):
    sys.exit("ERROR: " + msg)


def find_tool(given, env, name, candidates=()):
    for path in [given, os.environ.get(env), shutil.which(name), *candidates]:
        if path and os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    return None


def compile_tool(clang, ld_lld, name, dest):
    cmd = [clang, "--target=aarch64-linux-gnu", "-ffreestanding", "-nostdlib", "-static",
           "-fno-stack-protector", "-fno-pie", "-O2", "-Wall", "-Werror",
           "-Wno-unused-command-line-argument", f"--ld-path={ld_lld}",
           "-I", os.path.join(TOOLS, "include"),
           "-o", dest, os.path.join(TOOLS, name + ".c")]
    result = subprocess.run(cmd, capture_output=True, text=True)
    # Apple's clang may print harmless cache warnings in sandboxes; only the
    # exit code counts.
    if result.returncode != 0:
        sys.stderr.write(result.stderr)
        die(f"compiling {name} failed")
    with open(dest, "rb") as f:
        if f.read(20)[:4] != b"\x7fELF":
            die(f"{name} is not an ELF file")


class Cpio:
    """newc archive with root ownership and zero timestamps (reproducible)."""

    def __init__(self):
        self.data = bytearray()
        self.ino = 1

    def _entry(self, name, mode, body=b""):
        name_b = name.encode() + b"\0"
        fields = [self.ino, mode, 0, 0, 2 if mode & 0o040000 else 1, 0, len(body),
                  0, 0, 0, 0, len(name_b), 0]
        self.ino += 1
        self.data += b"070701" + b"".join(b"%08x" % v for v in fields)
        self.data += name_b
        self.data += b"\0" * (-len(self.data) % 4)
        self.data += body
        self.data += b"\0" * (-len(self.data) % 4)

    def directory(self, name):
        self._entry(name, 0o040755)

    def file(self, name, body, executable=False):
        self._entry(name, 0o100755 if executable else 0o100644, body)

    def finish(self):
        self._entry("TRAILER!!!", 0)
        return bytes(self.data)


def firmware_files():
    found = []
    for root, dirs, files in os.walk(FIRMWARE):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for f in sorted(files):
            if f.startswith(".") or (root == FIRMWARE and f == "README.md"):
                continue
            found.append(os.path.relpath(os.path.join(root, f), FIRMWARE))
    return found


def build_overlay(clang, ld_lld):
    cpio = Cpio()
    for d in ["usr", "usr/bin", "lib", "lib/firmware"]:
        cpio.directory(d)
    with tempfile.TemporaryDirectory() as tmp:
        for name in C_TOOLS:
            dest = os.path.join(tmp, name)
            compile_tool(clang, ld_lld, name, dest)
            cpio.file(f"usr/bin/{name}", open(dest, "rb").read(), executable=True)
    for name in SCRIPTS:
        cpio.file(f"usr/bin/{name}", open(os.path.join(TOOLS, name), "rb").read(),
                  executable=True)
    fw = firmware_files()
    made = set()
    for rel in fw:
        parts = rel.split(os.sep)
        for i in range(1, len(parts)):
            d = "lib/firmware/" + "/".join(parts[:i])
            if d not in made:
                cpio.directory(d)
                made.add(d)
        cpio.file("lib/firmware/" + "/".join(parts),
                  open(os.path.join(FIRMWARE, rel), "rb").read())
    return cpio.finish(), fw


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--board", default="d221")
    ap.add_argument("--bootargs", help="kernel command line (default: out/bootargs.txt, "
                    "else the phase 1 default)")
    ap.add_argument("--extra", default="", help="appended to the command line, "
                    "e.g. pd_ignore_unused")
    ap.add_argument("--clang", help="clang to use (default: $CLANG, then PATH)")
    ap.add_argument("--ld-lld", help="ld.lld to use (default: $LD_LLD, PATH, Homebrew)")
    args = ap.parse_args()

    for f in ["m1n1.bin", "Image.gz", "initramfs.gz", "Pongo.bin"]:
        if not os.path.isfile(os.path.join(OUT, f)):
            die(f"out/{f} is missing; it comes from scripts/build/build-bootchain.sh")
    dtbs = sorted(glob.glob(os.path.join(OUT, "dtbs", "*.dtb")))
    if not any(os.path.basename(d) == f"t8015-{args.board}.dtb" for d in dtbs):
        die(f"out/dtbs/t8015-{args.board}.dtb is missing")

    clang = find_tool(args.clang, "CLANG", "clang")
    ld_lld = find_tool(args.ld_lld, "LD_LLD", "ld.lld", LD_LLD_CANDIDATES)
    if not clang:
        die("clang not found (macOS: xcode-select --install)")
    if not ld_lld:
        die("ld.lld not found (macOS: brew install lld)")

    if args.bootargs is not None:
        bootargs = args.bootargs
    elif os.path.isfile(os.path.join(OUT, "bootargs.txt")):
        bootargs = open(os.path.join(OUT, "bootargs.txt")).read().strip()
        # Do not keep accumulating --extra from earlier runs.
        if args.extra:
            bootargs = " ".join(w for w in bootargs.split() if w not in args.extra.split())
    else:
        bootargs = DEFAULT_BOOTARGS
    bootargs = " ".join((bootargs + " " + args.extra).split())

    overlay, fw = build_overlay(clang, ld_lld)
    upstream = gzip.decompress(open(os.path.join(OUT, "initramfs.gz"), "rb").read())
    initramfs = gzip.compress(upstream + overlay, compresslevel=9, mtime=0)
    with open(os.path.join(OUT, "initramfs-fw.gz"), "wb") as f:
        f.write(initramfs)

    head = open(os.path.join(OUT, "m1n1.bin"), "rb").read()
    head += f"chosen.bootargs={bootargs}\n".encode()
    for d in dtbs:
        head += open(d, "rb").read()
    head += open(os.path.join(OUT, "Image.gz"), "rb").read()

    payload = os.path.join(OUT, f"m1n1-linux-{args.board}.bin")
    nofw = os.path.join(OUT, f"m1n1-linux-{args.board}-nofw.bin")
    with open(payload, "wb") as f:
        f.write(head + initramfs)
    with open(nofw, "wb") as f:
        f.write(head + open(os.path.join(OUT, "initramfs.gz"), "rb").read())
    with open(os.path.join(OUT, "bootargs.txt"), "w") as f:
        f.write(bootargs + "\n")

    listed = ["Pongo.bin", "m1n1.bin", "Image.gz", "initramfs.gz"]
    listed += [os.path.relpath(d, OUT) for d in dtbs]
    listed += sorted(os.path.basename(p) for p in
                     glob.glob(os.path.join(OUT, f"m1n1-linux-{args.board}*.bin")))
    with open(os.path.join(OUT, "SHA256SUMS"), "w") as f:
        for rel in listed:
            f.write(f"{sha256(os.path.join(OUT, rel))}  {rel}\n")

    print(f"payload:  out/{os.path.basename(payload)} ({len(head) + len(initramfs)} bytes)")
    print(f"bootargs: {bootargs}")
    print(f"tools:    {', '.join(C_TOOLS + SCRIPTS)}")
    print(f"firmware: {', '.join(fw) or 'none'}")


if __name__ == "__main__":
    main()
