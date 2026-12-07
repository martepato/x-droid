#!/bin/bash
# Compile the GPU lab's render shaders with x-droid's compiler (the GLSL
# twins of scripts/host/kernels/*.metal) into .cache/frag/ours/, for
# `gpu-lab.py try --job ta3d` with XD_DRAW_OURS=1 (scripts/host/gpu-graphics-check.sh).
# Needs glslangValidator and xd_compile (scripts/host/build-mesa-mac.sh).
set -euo pipefail
cd "$(dirname "$0")/../.."
XD=.cache/mesa-lineage/build/src/xdroid/compiler/xd_compile
[ -x "$XD" ] || { echo "ERROR: build xd_compile first (scripts/host/build-mesa-mac.sh)" >&2; exit 1; }
mkdir -p .cache/frag/ours
for f in vbuf.vert vcol.vert vtex.vert vcube.vert vtexcube.vert fconst.frag fcol.frag ftex.frag; do
  name=${f%.*}; stage=${f##*.}
  glslangValidator -V --target-env vulkan1.2 "scripts/host/kernels/$f" -o ".cache/frag/ours/$f.spv" >/dev/null
  "$XD" ".cache/frag/ours/$f.spv" main ".cache/frag/ours/$name.$stage.bin" --stage "$stage" | sed 's/^/  /'
done
