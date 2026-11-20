#!/bin/bash
# Run the standard set of iOS render-pass captures (user space only) and
# compare their render records.
#
#   scripts/host/ios-capture-set.sh
#
# Captures land in .cache/ios-capture/<name> (git-ignored).
set -euo pipefail
cd "$(dirname "$0")/../.."
run() { local name=$1; shift; rm -rf ".cache/ios-capture/$name"; scripts/host/ios-capture.sh "$name" "$@" 2>&1 | grep -E "pixel|status|dumped" || true; }
run v-c64 64 64
run v-c128x96 128 96
run v-draw64 64 64 --draw
run v-load64 64 64 --load
run v-dc64 64 64 --dontcare
python3 scripts/host/ios-capture-diff.py v-c64 v-c128x96 v-draw64 v-load64 v-dc64
