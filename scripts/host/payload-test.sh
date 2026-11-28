#!/bin/bash
# A test copy of the Android boot payload with extra m1n1 variables, from the
# build's own parts in out/android, booted with MODE=android-test:
#
#   scripts/host/payload-test.sh [--m1n1 FILE] [--kernel FILE] [--dtb FILE]
#                                [--append-bootargs "ARGS"] [VAR=VALUE...]
#       e.g. scripts/host/payload-test.sh --m1n1 m1n1.bin x-droid.park=30
#            scripts/host/payload-test.sh --append-bootargs module_blacklist=powervr_t8015
#            scripts/host/payload-test.sh --kernel Image.gz --dtb t8015-d221.dtb
#
# Writes out/android/m1n1-android-$BOARD-test.bin: m1n1 (FILE, default the
# build's out/android/m1n1.bin), the build payload's variable line (the
# kernel's arguments, with ARGS appended), one line per VAR=VALUE, then the
# device trees, kernel and ramdisk, as build-lineage.sh assembles the real
# one. --kernel and --dtb replace the build's kernel (Image.gz) and device
# trees (dtb.img: one or more concatenated .dtb, m1n1 takes the board's) with
# a test build's, e.g. a kernel built on the Mac; its modules still come from
# the build's vendor_dlkm. Its
# checksum goes to out/android/SHA256SUMS.test for boot.sh. The build's
# payload is not touched.
set -euo pipefail
cd "$(dirname "$0")/../.."
BOARD=${BOARD:-d221}
D=out/android
m1n1=$D/m1n1.bin
kernel=$D/kernel
dtb=$D/dtb.img
append=
while :; do
  case "${1:-}" in
    --m1n1) m1n1=$2; shift 2 ;;
    --kernel) kernel=$2; shift 2 ;;
    --dtb) dtb=$2; shift 2 ;;
    --append-bootargs) append=$2; shift 2 ;;
    *) break ;;
  esac
done
[ $# -gt 0 ] || [ -n "$append" ] || [ "$kernel" != "$D/kernel" ] || [ "$dtb" != "$D/dtb.img" ] ||
  { echo "usage: $0 [--m1n1 FILE] [--kernel FILE] [--dtb FILE] [--append-bootargs ARGS] [VAR=VALUE...]" >&2; exit 1; }
for f in "$m1n1" "$D/m1n1-android-$BOARD.bin" "$dtb" "$kernel" "$D/ramdisk.img"; do
  [ -f "$f" ] || { echo "ERROR: no $f" >&2; exit 1; }
done
( cd "$D" && grep " m1n1-android-$BOARD.bin\$" SHA256SUMS | shasum -a 256 -c - >/dev/null ) \
  || { echo "ERROR: $D/m1n1-android-$BOARD.bin does not match $D/SHA256SUMS" >&2; exit 1; }

out=$D/m1n1-android-$BOARD-test.bin
python3 - "$D/m1n1-android-$BOARD.bin" "$m1n1" "$out" "$dtb" "$kernel" "$D/ramdisk.img" \
  "$append" ${@+"$@"} <<'PY'
import sys
payload, m1n1, out, dtb, kernel, ramdisk, append, *extra = sys.argv[1:]
data = open(payload, 'rb').read()
i = data.find(b'chosen.bootargs=')
if i < 0:
    sys.exit("ERROR: no chosen.bootargs line in " + payload)
line = data[i:data.index(b'\n', i) + 1]
if append:
    if '\n' in append:
        sys.exit("ERROR: a line break in --append-bootargs")
    line = line[:-1] + b' ' + append.encode() + b'\n'
with open(out, 'wb') as f:
    f.write(open(m1n1, 'rb').read())
    f.write(line)
    for e in extra:
        if '=' not in e or '\n' in e:
            sys.exit("ERROR: not a VAR=VALUE: " + e)
        f.write(e.encode() + b'\n')
    for p in (dtb, kernel, ramdisk):
        f.write(open(p, 'rb').read())
print("%s: %s + %d variable line(s)" % (out, m1n1, 1 + len(extra)))
PY
( cd "$D" && shasum -a 256 "$(basename "$out")" > SHA256SUMS.test )
echo "boot it: MODE=android-test CONSOLE=agent scripts/host/boot.sh"
