#!/usr/bin/env python3
"""Change the built-in switches ("tunables") of the A11 PMP firmware.

The PMP (power management processor) runs whatever firmware Linux copies into
its SRAM (drivers/soc/apple/pmp_t8015_v1.c), so a patched copy in firmware/
is what the next phase 1 boot runs. Part of the GPU bring-up, docs/GPU.md.

    scripts/host/pmp-patch.py --show
    scripts/host/pmp-patch.py --set DOCK=1
    scripts/host/pmp-patch.py --restore             # back to Apple's original

Table layout, from the firmware's own start-up code (0x01012d50 in our build:
memcpy(dst, tag + 8, size) per switch): entries of {4CC tag stored
byte-reversed, u32 size, value}, the value AFTER its tag. Tags are found by
name, not fixed offsets, so a different build is patched correctly or
refused. --show also says which switches the start-up code loads at all:
setting one it never reads (CLKG in our build) changes nothing.

The first run keeps Apple's original in .cache/pmp/ (git-ignored); every --set
starts from that original, so patches never stack by accident. Apple's
firmware is never committed.
"""

import argparse
import hashlib
import os
import shutil
import struct
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FIRMWARE = os.path.join(REPO, "firmware", "apple", "pmp-t8015.bin")
ORIGINAL = os.path.join(REPO, ".cache", "pmp", "pmp-t8015.orig.bin")

FIRST_TAG = "STKG"
LINK_BASE = 0x01000000                      # where the image runs on the PMP
RESET_VECTOR = bytes.fromhex("180000ea")    # b 0x68, as in every known build
# Apple's defaults in every build seen so far; used to recognise the original.
ORIGINAL_DEFAULTS = {"DOCK": 0, "PWRG": 1}


def die(msg):
    sys.exit("ERROR: " + msg)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def find_table(data):
    """Return {tag: (offset of value, size, loaded by start-up)}."""
    if data[:4] != RESET_VECTOR:
        die("not a raw PMP image (unexpected reset vector)")
    first = data.find(FIRST_TAG[::-1].encode())
    if first < 0 or data.find(FIRST_TAG[::-1].encode(), first + 1) != -1:
        die("tunable table not found exactly once")
    # The start-up code reaches each switch it loads through a pointer to
    # the switch's tag; a switch with no such pointer is never read.
    pointers = {struct.unpack_from("<I", data, o)[0]
                for o in range(0, len(data) - 3, 4)}
    table = {}
    at = first
    while True:
        tag = data[at:at + 4][::-1]
        size = struct.unpack_from("<I", data, at + 4)[0]
        if not all(0x20 < c < 0x7f for c in tag) or size not in (1, 2, 4, 8):
            break
        table[tag.decode()] = (at + 8, size, LINK_BASE + at in pointers)
        at = (at + 8 + size + 3) & ~3
    for tag in ORIGINAL_DEFAULTS:
        if tag not in table or table[tag][1] != 4:
            die(f"table layout differs: no 4-byte {tag}")
    return table


def value(data, entry):
    off, size, _ = entry
    return int.from_bytes(data[off:off + size], "little")


def load_original():
    if not os.path.exists(ORIGINAL):
        if not os.path.exists(FIRMWARE):
            die(f"{FIRMWARE} is missing; it is generated on the phone (generate_firmware)")
        data = open(FIRMWARE, "rb").read()
        table = find_table(data)
        if any(value(data, table[t]) != v for t, v in ORIGINAL_DEFAULTS.items()):
            die(f"{FIRMWARE} does not look like Apple's original "
                "(DOCK/PWRG not at their defaults); put the original there first")
        os.makedirs(os.path.dirname(ORIGINAL), exist_ok=True)
        shutil.copyfile(FIRMWARE, ORIGINAL)
        print(f"kept Apple's original as {os.path.relpath(ORIGINAL, REPO)}")
    return open(ORIGINAL, "rb").read()


def show(data, label, table):
    parts = [f"{t}={value(data, e):#x}{'' if e[2] else '(unused)'}" for t, e in table.items()]
    print(f"{label}: {' '.join(parts)}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--show", action="store_true",
                       help="print the tunables of firmware/ and the original")
    group.add_argument("--set", metavar="TAG=VALUE", action="append",
                       help="write the original with these tunables changed")
    group.add_argument("--restore", action="store_true",
                       help="put Apple's original back into firmware/")
    args = ap.parse_args()

    original = load_original()
    table = find_table(original)

    if args.show:
        show(original, "original ", table)
        if os.path.exists(FIRMWARE):
            current = open(FIRMWARE, "rb").read()
            show(current, "firmware/", table)
            print("firmware/ is " + ("the original" if current == original else "patched")
                  + f" (sha256 {sha256(current)[:16]})")
        return

    if args.restore:
        shutil.copyfile(ORIGINAL, FIRMWARE)
        print("firmware/apple/pmp-t8015.bin is Apple's original again")
        return

    patched = bytearray(original)
    for item in args.set:
        tag, sep, text = item.partition("=")
        tag = tag.strip().upper()
        if not sep or tag not in table:
            die(f"bad --set {item!r}; switches: {', '.join(table)}")
        off, size, loaded = table[tag]
        try:
            number = int(text, 0)
        except ValueError:
            die(f"bad value in {item!r}")
        if not 0 <= number < (1 << (8 * size)):
            die(f"value out of range for the {size}-byte {tag}")
        if not loaded:
            print(f"WARNING: this firmware's start-up code never reads {tag}; "
                  "changing it has no effect")
        patched[off:off + size] = number.to_bytes(size, "little")

    changed = [t for t, e in table.items() if value(patched, e) != value(original, e)]
    open(FIRMWARE, "wb").write(patched)
    show(bytes(patched), "firmware/", table)
    print(f"changed: {', '.join(changed) or 'nothing'} "
          f"(sha256 {sha256(bytes(patched))[:16]})")
    print("Next: scripts/host/build-payload.py --extra pd_ignore_unused, then "
          "CONSOLE=agent scripts/host/boot.sh.")


if __name__ == "__main__":
    main()
