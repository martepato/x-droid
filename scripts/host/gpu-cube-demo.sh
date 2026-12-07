#!/bin/bash
# The rotating cube on the phone's GPU: frame 0 through the lab (firmware
# boot, init data, TA + 3D), then FRAMES more frames resubmitted without a
# firmware restart from a shell loop on the phone (gpu-lab.py anim --phone).
#
#   scripts/host/gpu-cube-demo.sh loop [FPS]          endless, 60 fps by default
#   scripts/host/gpu-cube-demo.sh [FRAMES [FPS]]       one turn (defaults 120, 30)
#
# Needs Linux on the phone with the console server running. Stop the endless
# loop with: scripts/host/console.py run "pkill -f cube.sh"
set -euo pipefail
cd "$(dirname "$0")/../.."
LOOP=0
if [ "${1:-}" = loop ]; then LOOP=1; shift; FPS=${1:-60}; export XD_CUBE_XRATE=1
else FRAMES=${1:-120}; FPS=${2:-30}; fi
python3 scripts/host/console.py run "pkill -f cube.sh; true" >/dev/null
export XD_PPP_CULL=1 XD_DRAW_CUBE=1 XD_DRAW_VERTS=1 XD_TA_DRAW=1 XD_3D_BG=clear \
       XD_TA_HEAP=0x400000 XD_TA_HEAP_SIZE=0x3000000 XD_SIZE=1125x2436 \
       XD_3D_FMT=bgr10a2 XD_3D_CLEAR=0.1,0.1,0.15,1 XD_3D_PBE_FB=0,0 XD_SCREEN=0
python3 scripts/host/console.py run \
  "echo 0 > /sys/class/vtconsole/vtcon1/bind; dmesg -n 1; mount -t debugfs none /sys/kernel/debug 2>/dev/null; true" >/dev/null
echo "frame 0 (firmware boot and first render, about a minute) ..."
python3 scripts/host/gpu-lab.py try --job ta3d --settle 3 | grep -E "crash|did not" || true
if [ $LOOP = 1 ]; then
  echo "uploading one turn (360 frames); then the cube turns endlessly at $FPS fps"
  exec python3 scripts/host/gpu-lab.py anim --loop 360 --t0 0.6 --fps "$FPS"
fi
echo "uploading $FRAMES frames; the cube turns once ($FPS fps) right after the upload"
python3 scripts/host/gpu-lab.py anim --phone --frames "$FRAMES" --t0 0.6 \
  --dt "$(python3 -c "import math; print(2 * math.pi / $FRAMES)")" --fps "$FPS"
