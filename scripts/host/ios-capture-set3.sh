#!/bin/bash
# Third capture set (jailbroken iOS up, user space only): pipelines that
# write the fragment's depth, and the visibility test (occlusion queries),
# each next to the plain draw it differs from.
#
#   scripts/host/ios-capture-set3.sh
#
# - z-ref: the depth-tested triangle (interpolated depth 0.25, less, against
#   the clear 0.5); z-hi / z-lo: the same with the fragment writing 0.75 /
#   0.125 ([[depth(any)]]). If iOS tests the shader's depth, z-hi leaves the
#   centre pixel and depth as cleared and z-lo stores 0.125. The render
#   records' PPP words show the state for such pipelines (Mesa 0081: ISPA
#   pass type 5 tested the interpolated depth on the phone).
# - vis-ref: the vertex-buffer triangle; vis: Boolean at 8, Counting at 16,
#   Counting at 24 outside the target, Disabled (capture.m --vis): the
#   printed buffer shows what the hardware writes (adds or sets, 32 or 64
#   bits), the records the ISPCTL words and the result buffer's address
#   (docs/G10-GLES3-FACTS.md, section 4).
#
# - tex-ref / vstex: the 4x4 texture sampled in the fragment stage, then in
#   the vertex stage (setVertexTexture): the vertex state program's loads.
#
# Captures land in .cache/ios-capture/<name> (git-ignored).
set -euo pipefail
cd "$(dirname "$0")/../.."
run() {
  local name=$1; shift
  rm -rf ".cache/ios-capture/$name"
  scripts/host/ios-capture.sh "$name" "$@" 2>&1 |
    grep -E "pixel|depth|visibility|status|dumped|unknown" || true
}
run z-ref 64 64 --draw --depth d32
run z-hi 64 64 --depth d32 --fragdepth 0.75
run z-lo 64 64 --depth d32 --fragdepth 0.125
run vis-ref 64 64 --vbuf
run vis 64 64 --vis
# vertex-stage textures: the vertex state program's texture loads and the
# resource counts (tex-ref: the same texture in the fragment stage)
run tex-ref 64 64 --tex
run vstex 64 64 --vstex
