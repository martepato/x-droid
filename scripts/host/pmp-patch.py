#!/usr/bin/env python3
"""Change the built-in switches ("tunables") of the A11 PMP firmware.

The PMP (power management processor) runs whatever firmware Linux copies into
its SRAM (drivers/soc/apple/pmp_t8015_v1.c), so a patched copy in firmware/
is what the next phase 1 boot runs. Part of the GPU bring-up, docs/GPU.md.

    scripts/host/pmp-patch.py --show
    scripts/host/pmp-patch.py --set CLKG=0          # experiment 1
    scripts/host/pmp-patch.py --restore             # back to Apple's original

The tunables are found by their tags, not by fixed offsets, so a different
firmware build is either patched correctly or refused. The first run keeps
Apple's original in .cache/pmp/ (git-ignored); every --set starts from that
original, so patches never stack by accident. Apple's firmware is never
committed.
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

# Every tag of the table, in the order the firmware stores them. Each entry is
# 12 bytes: u32 size, u32 default value, 4CC stored byte-reversed.
TAGS = ["DBUG", "DART", "DOCK", "PWRG", "CLKG", "NRGD", "NRGS", "PMON",
        "PMUT", "SMPL", "TCAP", "TGPH", "BDID", "PBAT"]
ENTRY = 12
RESET_VECTOR = bytes.fromhex("180000ea")    # b 0x68, as in every known build


def die(msg):
    sys.exit("ERROR: " + msg)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def find_table(data):
    """Return {tag: offset of its u32 value}, or die if the layout differs."""
    if data[:4] != RESET_VECTOR:
        die("not a raw PMP image (unexpected reset vector)")
    first = data.find(TAGS[0][::-1].encode())
    if first < 8 or data.find(TAGS[0][::-1].encode(), first + 1) != -1:
        die("tunable table not found exactly once")
    table = {}
    for i, tag in enumerate(TAGS):
        tag_at = first + i * ENTRY
        if data[tag_at:tag_at + 4] != tag[::-1].encode():
            die(f"table layout differs at {tag} (offset {tag_at:#x})")
        size = struct.unpack_from("<I", data, tag_at - 8)[0]
        if tag in ("BDID", "PBAT"):
            continue  # board values, not switches; never touched
        if size != 4:
            die(f"{tag} has size {size}, expected 4")
        table[tag] = tag_at - 4
    return table


def load_original():
    if not os.path.exists(ORIGINAL):
        if not os.path.exists(FIRMWARE):
            die(f"{FIRMWARE} is missing; it is generated on the phone (generate_firmware)")
        data = open(FIRMWARE, "rb").read()
        table = find_table(data)
        value = lambda tag: struct.unpack_from("<I", data, table[tag])[0]
        if value("CLKG") != 1 or value("PWRG") != 0:
            die(f"{FIRMWARE} does not look like Apple's original "
                "(CLKG/PWRG not at their defaults); put the original there first")
        os.makedirs(os.path.dirname(ORIGINAL), exist_ok=True)
        shutil.copyfile(FIRMWARE, ORIGINAL)
        print(f"kept Apple's original as {os.path.relpath(ORIGINAL, REPO)}")
    return open(ORIGINAL, "rb").read()


def show(data, label):
    table = find_table(data)
    values = " ".join(f"{t}={struct.unpack_from('<I', data, o)[0]:#x}"
                      for t, o in table.items())
    print(f"{label}: {values}")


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

    if args.show:
        show(original, "original ")
        if os.path.exists(FIRMWARE):
            current = open(FIRMWARE, "rb").read()
            show(current, "firmware/")
            print("firmware/ is " + ("the original" if current == original else "patched")
                  + f" (sha256 {sha256(current)[:16]})")
        return

    if args.restore:
        shutil.copyfile(ORIGINAL, FIRMWARE)
        print("firmware/apple/pmp-t8015.bin is Apple's original again")
        return

    table = find_table(original)
    patched = bytearray(original)
    for item in args.set:
        tag, sep, value = item.partition("=")
        tag = tag.strip().upper()
        if not sep or tag not in table:
            die(f"bad --set {item!r}; switches: {', '.join(table)}")
        try:
            number = int(value, 0)
        except ValueError:
            die(f"bad value in {item!r}")
        if not 0 <= number <= 0xffffffff:
            die(f"value out of range in {item!r}")
        struct.pack_into("<I", patched, table[tag], number)

    changed = [t for t, o in table.items() if patched[o:o + 4] != original[o:o + 4]]
    open(FIRMWARE, "wb").write(patched)
    show(bytes(patched), "firmware/")
    print(f"changed: {', '.join(changed) or 'nothing'} "
          f"(sha256 {sha256(bytes(patched))[:16]})")
    print("Next: the payload step of scripts/build/build-bootchain.sh, then boot "
          "MODE=\"linux\" and run gpu-probe on the console.")


if __name__ == "__main__":
    main()
