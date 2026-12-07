#!/bin/bash
# Copy the A11 GPU driver from the phase-1 kernel tree into the standalone
# module powervr-t8015 (kernel/powervr-t8015), which builds out of tree
# against other kernels
# (the Android build's, OrchardLinux's): powervr's sources with x-droid's
# Apple A11 variant (drivers/gpu/drm/imagination) and the A11 GPU library
# (drivers/soc/apple/xdroid-gfx-layout/-render), verbatim. The module's own
# differences are under PVR_T8015_MODULE in those sources (its Kbuild
# defines it).
#
#   scripts/host/sync-powervr-t8015.sh [KERNEL_TREE]   (default: the phase-1 tree
#                                                    build-kernel-mac.sh keeps)
set -euo pipefail
cd "$(dirname "$0")/../.."
K=${1:-/Volumes/xdroid-kbuild/linux}
D=kernel/powervr-t8015
[ -f "$K/drivers/gpu/drm/imagination/pvr_apple.c" ] || { echo "no x-droid powervr in $K" >&2; exit 1; }
# the sources: everything of powervr's but its KUnit test, and the library
find "$D" -maxdepth 1 \( -name '*.c' -o -name '*.h' \) -delete
for f in "$K"/drivers/gpu/drm/imagination/*.[ch]; do
  case "$(basename "$f")" in pvr_test.c) continue ;; esac
  cp "$f" "$D/"
done
for f in xdroid-gfx-layout.c xdroid-gfx-layout.h xdroid-gfx-render.c xdroid-gfx-render.h; do
  cp "$K/drivers/soc/apple/$f" "$D/"
done
echo "$(ls "$D"/*.[ch] | wc -l) files from $K into $D"
