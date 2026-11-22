#!/bin/bash
# The rotating cube on the phone's GPU: frame 0 through the lab (firmware
# boot, init data, TA + 3D), then FRAMES more frames resubmitted without a
# firmware restart from a shell loop on the phone (gpu-lab.py anim --phone).
#
#   scripts/host/gpu-cube-demo.sh [FRAMES [FPS]]     (defaults 120, 30)
#
# Needs Linux on the phone with the console server running and /tmp/peek
# pushed (fb-read.py); at most 120 frames per firmware boot (docs/GPU.md).
set -euo pipefail
cd "$(dirname "$0")/../.."
FRAMES=${1:-120}
FPS=${2:-30}
export XD_PPP_CULL=1 XD_DRAW_CUBE=1 XD_DRAW_VERTS=1 XD_TA_DRAW=1 XD_3D_BG=clear \
       XD_TA_HEAP=0x400000 XD_TA_HEAP_SIZE=0x3000000 XD_SIZE=1125x2436 \
       XD_3D_FMT=bgr10a2 XD_3D_CLEAR=0.1,0.1,0.15,1 XD_3D_PBE_FB=0,0 XD_SCREEN=0
python3 scripts/host/console.py run \
  "echo 0 > /sys/class/vtconsole/vtcon1/bind; dmesg -n 1; mount -t debugfs none /sys/kernel/debug 2>/dev/null; true" >/dev/null
echo "frame 0 (firmware boot and first render, about a minute) ..."
python3 scripts/host/gpu-lab.py try --job ta3d --settle 3 | grep -E "crash|did not" || true
echo "uploading $FRAMES frames; the cube turns once ($FPS fps) right after the upload"
python3 scripts/host/gpu-lab.py anim --phone --frames "$FRAMES" --t0 0.6 \
  --dt "$(python3 -c "import math; print(2 * math.pi / $FRAMES)")" --fps "$FPS"
