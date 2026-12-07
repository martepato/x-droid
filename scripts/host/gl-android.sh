#!/bin/bash
# Run Mesa's GL stack for the phone (scripts/host/build-mesa-phone.sh gl: musl,
# EGL surfaceless) and a test program under Android, over adb, next to
# SurfaceFlinger and the apps: no reboot, no phase-1 Linux.
#
#   scripts/host/gl-android.sh PROGRAM [ARGS...]
#       e.g. scripts/host/gl-android.sh .cache/mesa-lineage/build-gl/gles-test suite
#   scripts/host/gl-android.sh -- COMMAND...     only push, then run a shell
#       command in the directory (LOADER is set there, see below)
#
# The stack goes to /data/local/tmp/gl (XD_GL_DIR), with musl's dynamic
# loader: Android has no /lib/ld-musl-aarch64.so.1, so programs run as
# "$LOADER ./PROGRAM", LOADER="./ld-musl-aarch64.so.1 --library-path DIR".
# Extra files go along with XD_GL_FILES="a b"; XD_PHONE_ENV="VAR=value ..."
# is put before the command; XD_GL_BUILD picks another build directory
# (.cache/mesa-lineage/build-ref: softpipe). adb is Google's platform-tools
# in .cache (ADB= for another).
set -euo pipefail
cd "$(dirname "$0")/../.."
ADB="${ADB:-.cache/platform-tools-dl/platform-tools/adb}"
B=${XD_GL_BUILD:-.cache/mesa-lineage/build-gl}
D=${XD_GL_DIR:-/data/local/tmp/gl}
R=.cache/musl-sysroot/root
ST=/opt/homebrew/opt/llvm/bin/llvm-strip
[ -x "$ADB" ] || { echo "ERROR: no adb at $ADB" >&2; exit 1; }
S=$(mktemp -d)
trap 'rm -rf "$S"' EXIT

$ST -o "$S/libEGL.so.1" "$B/src/egl/libEGL.so.1.0.0"
$ST -o "$S/libGLESv2.so.2" "$B/src/mesa/glapi/es2api/libGLESv2.so.2.0.0"
# OpenGL ES 1 (build-mesa-phone.sh builds it, as Android's Mesa does)
[ -f "$B/src/mesa/glapi/es1api/libGLESv1_CM.so.1.1.0" ] &&
  $ST -o "$S/libGLESv1_CM.so.1" "$B/src/mesa/glapi/es1api/libGLESv1_CM.so.1.1.0"
$ST -o "$S/libgallium-25.3.3.so" "$B/src/gallium/targets/dri/libgallium-25.3.3.so"
$ST -o "$S/libdrm.so.2" "$B/subprojects/libdrm-2.4.123/libdrm.so.2.123.0"
cp "$R/usr/lib/libc++.so.1.0" "$S/libc++.so.1"
cp "$R/usr/lib/libc++abi.so.1.0" "$S/libc++abi.so.1"
cp "$R/usr/lib/libunwind.so.1.0" "$S/libunwind.so.1"
cp "$R/lib/ld-musl-aarch64.so.1" "$S/"
# dEQP opens libEGL.so and libGLESv2.so by these names
ln -s libEGL.so.1 "$S/libEGL.so"; ln -s libGLESv2.so.2 "$S/libGLESv2.so"
for f in ${XD_GL_FILES:-}; do cp -R "$f" "$S/"; done

cmd=""
if [ "${1:-}" = -- ]; then
  shift; cmd="$*"
elif [ $# -gt 0 ]; then
  prog=$1; shift
  $ST -o "$S/$(basename "$prog")" "$prog" 2>/dev/null || cp "$prog" "$S/"
  cmd="\$LOADER ./$(basename "$prog") $*"
fi

"$ADB" wait-for-device
"$ADB" root >/dev/null; "$ADB" wait-for-device
"$ADB" shell "mkdir -p $D"
"$ADB" push -q "$S/." "$D/"
"$ADB" shell "chmod 755 $D/ld-musl-aarch64.so.1 $D/* 2>/dev/null; true"
[ -n "$cmd" ] || exit 0
# the command as a script, so the phone's shell expands it only when it runs
printf '%s\n' "$cmd" > "$S/run.sh"
"$ADB" push -q "$S/run.sh" "$D/run.sh"
"$ADB" shell "cd $D && export LOADER='./ld-musl-aarch64.so.1 --library-path $D' && ${XD_PHONE_ENV:+export $XD_PHONE_ENV &&} sh ./run.sh 2>&1"
