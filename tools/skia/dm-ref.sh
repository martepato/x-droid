#!/bin/sh
# Skia's GPU (gles) GMs through Mesa's softpipe on the phone: the reference
# for the driver's images. The CPU backend (8888) draws everything its own
# way, so it differs from any GPU in antialiasing, gradients (lookup tables
# on the GPU) and half-precision math; softpipe runs Skia's GPU path, the
# same shaders and draws, rasterized in software:
#
#   sh dm-ref.sh OUTDIR [GL] [REF]     (in the directory with dm and dm-run.sh)
#
# GL is the driver's stack (/tmp/gl, with gles-test), REF the softpipe stack
# (/tmp/glref: scripts/host/build-mesa-phone.sh ref, sent with
# XD_GL_BUILD=.cache/mesa-lineage/build-ref XD_GL_DIR=/tmp/glref
# scripts/host/gles-phone.sh). softpipe's context is held to OpenGL ES 2.0
# like the driver's (it would offer 3.2, whose core features Skia then
# expects), and its extensions beyond the driver's are turned off
# (MESA_EXTENSION_OVERRIDE), so Skia picks the same paths. The
# images land in OUTDIR/gles/gm; compare with
# tools/skia/dm-compare.py DMDIR --cpu ref after moving them to DMDIR/ref.
set -u
OUT=$1
GL=${2:-/tmp/gl}
REF=${3:-/tmp/glref}
ext() {
  env EGL_PLATFORM=surfaceless LD_LIBRARY_PATH="$1" $2 "$GL/gles-test" limits 2>/dev/null |
    sed -n 's/^limits: GL_EXTENSIONS //p' | tr ' ' '\n' | grep . | sort
}
ext "$GL" "" > "$OUT.ours"
ext "$REF" "LIBGL_ALWAYS_SOFTWARE=1 MESA_GLES_VERSION_OVERRIDE=2.0" > "$OUT.ref"
off=$(comm -13 "$OUT.ours" "$OUT.ref" | sed 's/^/-/' | tr '\n' ' ')
rm -f "$OUT.ours" "$OUT.ref"
mkdir -p "$OUT/8888/gm"        # no CPU images: dm-run.sh skips them
LD_LIBRARY_PATH=$REF LIBGL_ALWAYS_SOFTWARE=1 MESA_GLES_VERSION_OVERRIDE=2.0 \
  MESA_EXTENSION_OVERRIDE="$off" sh dm-run.sh "$OUT"
