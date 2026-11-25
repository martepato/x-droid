#!/bin/bash
# Send Mesa's GL stack for the phone (scripts/host/build-mesa-phone.sh gl) and
# a test program to the phone's /tmp/gl over the USB network, then run it there
# with LD_LIBRARY_PATH=/tmp/gl:
#
#   scripts/host/gles-phone.sh PROGRAM [ARGS...]     e.g. gles-test clear
#
# PROGRAM is a path on the Mac (sent and run as /tmp/gl/<name>); extra files
# go along with XD_GL_FILES="a b". XD_PHONE_ENV="VAR=value ..." is put before
# the command on the phone. XD_GL_DIR picks another directory than /tmp/gl
# (a second stack beside one a long run still uses), XD_GL_BUILD another
# build directory (.cache/mesa-lineage/build-ref: softpipe). Needs the console
# server and the USB network.
set -euo pipefail
cd "$(dirname "$0")/../.."
B=${XD_GL_BUILD:-.cache/mesa-lineage/build-gl}
R=.cache/musl-sysroot/root/usr/lib
ST=/opt/homebrew/opt/llvm/bin/llvm-strip
S=$(mktemp -d)
trap 'rm -rf "$S"; pkill -f "http.server 8646 --bind" 2>/dev/null || true' EXIT
prog=$1; shift
D=${XD_GL_DIR:-/tmp/gl}
$ST -o "$S/libEGL.so.1" $B/src/egl/libEGL.so.1.0.0
$ST -o "$S/libGLESv2.so.2" $B/src/mesa/glapi/es2api/libGLESv2.so.2.0.0
$ST -o "$S/libgallium-25.3.3.so" $B/src/gallium/targets/dri/libgallium-25.3.3.so
$ST -o "$S/libdrm.so.2" $B/subprojects/libdrm-2.4.123/libdrm.so.2.123.0
cp $R/libc++.so.1.0 "$S/libc++.so.1"; cp $R/libc++abi.so.1.0 "$S/libc++abi.so.1"
cp $R/libunwind.so.1.0 "$S/libunwind.so.1"
$ST -o "$S/$(basename "$prog")" "$prog"
for f in ${XD_GL_FILES:-}; do cp "$f" "$S/"; done
files=$(cd "$S" && ls)
(cd "$S" && python3 -m http.server 8646 --bind 172.16.42.2 >/dev/null 2>&1 &)
sleep 1
get=""
for f in $files; do get="$get wget -q -O $f http://172.16.42.2:8646/$f;"; done
python3 scripts/host/console.py run --timeout 300 \
  "mkdir -p $D && cd $D && $get chmod 755 $(basename "$prog"); ${XD_PHONE_ENV:-} LD_LIBRARY_PATH=$D ./$(basename "$prog") $* 2>&1" \
  | grep -v "^console:"
