#!/bin/sh
# Run gpu-lab.py try --job ta3d until the tiler pass succeeds (it completes
# about 1 run in 4 for now), then print the 3D pass's outcome.
# Usage: [ENV=...] scripts/host/ta3d-retry.sh [max-tries]
cd "$(dirname "$0")/../.."
n=${1:-8}
i=1
while [ $i -le $n ]; do
  out=$(python3 scripts/host/gpu-lab.py try --job ta3d --settle 3 2>&1)
  ta=$(echo "$out" | grep -E "^\+0x8d000 00000000")
  if echo "$ta" | grep -q " 44 44 44 44"; then
    echo "try $i: tiler done"
    echo "$out" | grep -E "^\+0x(8d|bd)000 000000[01]0|marker|20401704|204010a08|crash|r0=|pc="
    exit 0
  fi
  echo "try $i: tiler did not finish"
  i=$((i + 1))
done
exit 1
