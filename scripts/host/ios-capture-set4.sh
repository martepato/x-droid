#!/bin/bash
# Fourth capture set (jailbroken iOS up, user space only): what ES 3.0
# still lacks on our side. Each capture next to the plain draw it differs
# from (draw-ref).
#
#   scripts/host/ios-capture-set4.sh
#
# - tex-ref / vstex: the 4x4 texture sampled in the fragment stage, then in
#   the vertex stage (setVertexTexture): the vertex state program's texture
#   and sampler loads and its resource counts.
# - f-rgba32ui, f-rg32ui, f-r32ui, f-rgba32si, f-rgba16ui, f-rgba8ui,
#   f-rgba32f: integer and 32-bit float targets (fragment uint4/int4/float4):
#   PBE words, the end-of-tile program, the tile pixel size.
# - mrt (RGBA8, RGBA32Uint, RGBA16Float, R32Float) and mrt4 (4x RGBA8):
#   several targets: the PBE descriptors, the end-of-tile program's 71
#   stores, the draw-buffer words, the 3D registers for the tile pixel size.
# - msaa4: a 4-sample target resolved into the single-sample one: the
#   sample count's state (ISP, PBE, tiler) and the resolve.
# All with --all (every read/write region). Captures land in
# .cache/ios-capture/<name> (git-ignored).
set -euo pipefail
cd "$(dirname "$0")/../.."
run() {
  local name=$1; shift
  rm -rf ".cache/ios-capture/$name"
  scripts/host/ios-capture.sh "$name" "$@" 2>&1 |
    grep -E "pixel|attachment|multisample|status|dumped|unknown" || true
}
run draw-ref 64 64 --draw --all
run tex-ref 64 64 --tex --all
run vstex 64 64 --vstex --all
for f in rgba32ui rg32ui r32ui rgba32si rgba16ui rgba8ui rgba32f; do
  run "f-$f" 64 64 --draw --all --fmt "$f"
done
run mrt 64 64 --mrt --all
run mrt4 64 64 --mrt4 --all
run msaa4 64 64 --msaa 4 --all
