#!/bin/bash
# A test copy of the Android boot payload with extra m1n1 variables, from the
# build's own parts in out/android, booted with MODE=android-test:
#
#   scripts/host/payload-test.sh [--m1n1 FILE] VAR=VALUE...
#       e.g. scripts/host/payload-test.sh --m1n1 m1n1.bin x-droid.park=30
#
# Writes out/android/m1n1-android-$BOARD-test.bin: m1n1 (FILE, default the
# build's out/android/m1n1.bin), the build payload's variable line (the
# kernel's arguments), one line per VAR=VALUE, then the device trees,
# kernel and ramdisk, as build-lineage.sh assembles the real one. Its
# checksum goes to out/android/SHA256SUMS.test for boot.sh. The build's
# payload is not touched.
set -euo pipefail
cd "$(dirname "$0")/../.."
BOARD=${BOARD:-d221}
D=out/android
m1n1=$D/m1n1.bin
if [ "${1:-}" = --m1n1 ]; then m1n1=$2; shift 2; fi
[ $# -gt 0 ] || { echo "usage: $0 [--m1n1 FILE] VAR=VALUE..." >&2; exit 1; }
for f in "$m1n1" "$D/m1n1-android-$BOARD.bin" "$D/dtb.img" "$D/kernel" "$D/ramdisk.img"; do
  [ -f "$f" ] || { echo "ERROR: no $f" >&2; exit 1; }
done
( cd "$D" && grep " m1n1-android-$BOARD.bin\$" SHA256SUMS | shasum -a 256 -c - >/dev/null ) \
  || { echo "ERROR: $D/m1n1-android-$BOARD.bin does not match $D/SHA256SUMS" >&2; exit 1; }

out=$D/m1n1-android-$BOARD-test.bin
python3 - "$D/m1n1-android-$BOARD.bin" "$m1n1" "$out" "$D/dtb.img" "$D/kernel" "$D/ramdisk.img" "$@" <<'PY'
import sys
payload, m1n1, out, dtb, kernel, ramdisk, *extra = sys.argv[1:]
data = open(payload, 'rb').read()
i = data.find(b'chosen.bootargs=')
if i < 0:
    sys.exit("ERROR: no chosen.bootargs line in " + payload)
line = data[i:data.index(b'\n', i) + 1]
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
