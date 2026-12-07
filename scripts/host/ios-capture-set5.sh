#!/bin/bash
# Fifth capture set (jailbroken iOS up, user space only), with set 4 in the
# same session: what else the next steps need from iOS.
#
#   scripts/host/ios-capture-set5.sh
#
# - mrtu4 (4x RGBA32Uint, 64 bytes per pixel), mrtf2 (2x RGBA32Float), mrt8
#   (8x RGBA8): wider tile pixels and eight targets (tile size, tiler and
#   3D registers against set 4's mrt/mrt4).
# - msaa2 (2 samples, against set 4's msaa4), msaa4-d (4 samples with a 4-sample Depth32Float), msaa4-ds (with
#   Depth32Float_Stencil8): multisampled depth and stencil (fbo.msaa).
# - zs-sep: Depth32Float with a separate Stencil8 texture (GL's separate
#   depth and stencil renderbuffers).
# - inst (5 instances from base instance 2) and restart (an indexed strip
#   with 0xffff): the hardware's instancing and primitive restart, which
#   the driver emulates on the CPU (docs/G10-GLES3-FACTS.md section 5).
# - aniso16 (the 4x4 texture with maxAnisotropy 16), astc4 / etc2 / eac
#   (the texture as one compressed block): sampler and image state words
#   for anisotropic filtering and compressed formats.
# Captures land in .cache/ios-capture/<name> (git-ignored).
set -euo pipefail
cd "$(dirname "$0")/../.."
run() {
  local name=$1; shift
  rm -rf ".cache/ios-capture/$name"
  scripts/host/ios-capture.sh "$name" "$@" 2>&1 |
    grep -E "pixel|attachment|multisample|stencil|index|status|dumped|unknown|error" || true
}
run mrtu4 64 64 --mrtu4 --all
run mrtf2 64 64 --mrtf2 --all
run mrt8 64 64 --mrt8 --all
run msaa2 64 64 --msaa 2 --all
run msaa4-d 64 64 --msaa 4 --depth d32 --all
run msaa4-ds 64 64 --msaa 4 --depth d32s8 --all
run zs-sep 64 64 --draw --depth d32 --stencil-sep --all
run inst 64 64 --instanced --all
run restart 64 64 --restart --all
run aniso16 64 64 --tex --aniso 16 --all
for f in astc4 etc2 eac; do run "$f" 64 64 --tex --texfmt "$f" --all; done
