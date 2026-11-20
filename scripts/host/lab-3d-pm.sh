#!/bin/bash
# 3D-pass stall probes (Linux on the phone, gfx-kf lab kernel):
# 3D alone over an all-"empty" tilemap (flag bytes 0x60, 0x70), then TA + 3D
# with the parameter-manager context registers dumped afterwards.
set -uo pipefail
cd "$(dirname "$0")/../.."
[ "${XD_SKIP_PEEK:-0}" = 1 ] || python3 scripts/host/push-file.py tools/peek/peek /tmp/peek --mode 755 | tail -1
show() {
  grep -E "^\+0x8d000 00000000|^\+0xbd000 000000[01]0|204017040|204017044|204010a08|marker|crash"
  python3 scripts/host/console.py run "true" > /dev/null 2>&1
  python3 scripts/host/console.py run "/tmp/peek 0x204016068; /tmp/peek 0x2040147a0" 2>&1 | grep 2040
}
for f in 0x60 0x70; do
  echo "== 3d alone, tilemap flags $f"
  XD_3D_FAKE_TILES=$f timeout 700 python3 scripts/host/gpu-lab.py try --job 3d --settle 3 2>&1 | show
done
echo "== ta3d, PM context registers"
timeout 700 python3 scripts/host/gpu-lab.py try --job ta3d --settle 3 2>&1 | show
python3 scripts/host/console.py run "true" > /dev/null 2>&1
python3 scripts/host/console.py run "/tmp/peek 0x2040144a0 0x18; /tmp/peek 0x204014620 4" 2>&1 | grep 2040
