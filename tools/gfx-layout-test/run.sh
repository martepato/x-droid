#!/bin/sh
# Check kernel/gfx/xdroid-gfx-layout.c against the lab's golden init layout.
set -e
cd "$(dirname "$0")/../.."
# the canonical full-panel clear (the kernel self-test's job)
XD_TA_HEAP=0x400000 XD_TA_HEAP_SIZE=0x3000000 XD_SIZE=1125x2436 XD_3D_FMT=bgr10a2 \
  XD_3D_CLEAR=0.6,0.2,1,1 XD_3D_BG=clear XD_3D_PBE_FB=0,0 \
  python3 scripts/host/gpu-lab.py golden .cache/gfx-golden --job ta3d >/dev/null
# the cube's frame 0 (periodic rotation, as the kernel's animation)
XD_TA_HEAP=0x400000 XD_TA_HEAP_SIZE=0x3000000 XD_SIZE=1125x2436 XD_3D_FMT=bgr10a2 \
  XD_3D_CLEAR=0.1,0.1,0.15,1 XD_3D_BG=clear XD_3D_PBE_FB=0,0 XD_TA_DRAW=1 XD_DRAW_VERTS=1 \
  XD_DRAW_CUBE=1 XD_PPP_CULL=1 XD_CUBE_XRATE=1 XD_CUBE_T=0.6 \
  python3 scripts/host/gpu-lab.py golden .cache/gfx-golden-cube --job ta3d --anim-frames 1,300 >/dev/null
# the compute command (the dispatch job's, as every xdtest kernel ran)
python3 scripts/host/gpu-lab.py golden .cache/gfx-golden-compute --job dispatch >/dev/null
cc -std=c99 -Wall -Wextra -Werror -o .cache/gfx-layout-test tools/gfx-layout-test/test.c \
  kernel/gfx/xdroid-gfx-layout.c kernel/gfx/xdroid-gfx-render.c -lm
.cache/gfx-layout-test .cache/gfx-golden
