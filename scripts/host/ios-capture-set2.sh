#!/bin/bash
# Second capture set (jailbroken iOS up, user space only): the one-triangle
# draw into other render-target formats (PBE image state and fragment
# output packing per format) and at 1024x1024 (macrotiles of 8x8 tiles),
# every read/write region saved (--all).
#
#   scripts/host/ios-capture-set2.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
run() { local name=$1; shift; rm -rf ".cache/ios-capture/$name"; scripts/host/ios-capture.sh "$name" "$@" 2>&1 | grep -E "pixel|status|dumped|unknown" || true; }
for f in rgba8 rgba16f bgr10a2 r8; do run "f-$f" 64 64 --draw --all --fmt "$f"; done
run d1024all 1024 1024 --draw --all
