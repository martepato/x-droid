#!/bin/bash
# Build dEQP-GLES2, -GLES3 and -EGL (Khronos VK-GL-CTS, the conformance tests
# Android's CTS runs) for the phone: aarch64 musl, the surfaceless EGL target, against the
# phone build of Mesa's GL stack (scripts/host/build-mesa-phone.sh gl).
#
#   scripts/host/build-deqp-phone.sh
#
# Then run it on the phone (docs/MESA-G10.md "dEQP-GLES2"):
#
#   XD_GL_FILES=.cache/deqp/deqp.tar.gz scripts/host/gles-phone.sh \
#     .cache/mesa-lineage/build-gl/gles-test uniforms
#   python3 scripts/host/console.py run "cd /tmp/gl && tar xzf deqp.tar.gz && \
#     sh deqp-run.sh gles2-main.txt /tmp/dq"
#
# Uses .cache/deqp: the CTS release tarball, the few external sources GLES
# needs (zlib, libpng, a renderdoc header, SPIRV-Tools, SPIRV-Headers,
# glslang: their configure steps are unconditional) at fetch_sources.py's
# pins and checksums, cmake from PyPI in a venv, and tools/deqp's patch
# that leaves the Vulkan and OpenGL CTS modules out, and the one that gives
# the surfaceless target an EGL platform (pbuffers on the surfaceless
# display) for dEQP-EGL. Writes
# .cache/deqp/deqp.tar.gz: the stripped binary, its data, the AOSP
# must-pass list, tools/deqp/deqp-run.sh and crashtrace.so.
set -euo pipefail
cd "$(dirname "$0")/../.."
REPO=$PWD
D=.cache/deqp
TAG=opengl-es-cts-3.2.14.1
LLVM=/opt/homebrew/opt/llvm/bin
log() { echo "==> $*"; }

[ -f .cache/mesa-lineage/build-gl/src/egl/libEGL.so ] ||
  { echo "ERROR: no phone GL build (scripts/host/build-mesa-phone.sh gl)" >&2; exit 1; }
mkdir -p "$D"

if [ ! -d "$D/src" ]; then
  log "VK-GL-CTS $TAG"
  curl -sfL "https://codeload.github.com/KhronosGroup/VK-GL-CTS/tar.gz/refs/tags/$TAG" -o "$D/cts.tar.gz"
  rm -rf "$D/VK-GL-CTS-$TAG"
  tar xzf "$D/cts.tar.gz" -C "$D"
  mv "$D/VK-GL-CTS-$TAG" "$D/src"
  patch -s -d "$D/src" -p1 < tools/deqp/cts-gles-only.patch
fi
# an EGL platform for the surfaceless target (dEQP-EGL), also on a tree
# unpacked before this patch existed
if [ ! -e "$D/src/.xd-surfaceless-egl" ]; then
  patch -s -d "$D/src" -p1 < tools/deqp/cts-surfaceless-egl.patch
  touch "$D/src/.xd-surfaceless-egl"
fi

fetch() {   # name url sha256 [strip]
  local dir="$D/src/external/$1/src"
  [ -e "$dir/.xd-done" ] && return
  log "external: $1"
  local t="$D/.fetch-$1"
  rm -rf "$t"; mkdir -p "$t"
  curl -sfL "$2" -o "$t/a"
  echo "$3  $t/a" | shasum -a 256 -c - >/dev/null || { echo "ERROR: $1: checksum" >&2; exit 1; }
  mkdir -p "$dir"
  if [ "${4:-tar}" = file ]; then cp "$t/a" "$dir/$(basename "$2")"
  else tar xzf "$t/a" -C "$dir" --strip-components=1; fi
  rm -rf "$t"
  touch "$dir/.xd-done"
}
gh() { echo "https://codeload.github.com/KhronosGroup/$1/tar.gz/$2"; }
fetch zlib https://github.com/madler/zlib/releases/download/v1.2.13/zlib-1.2.13.tar.gz \
  b3a24de97a8fdbc835b9833169501030b8977031bcb54b3b3ac13740f846ab30
fetch libpng https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.50.tar.gz \
  71158e53cfdf2877bc99bcab33641d78df3f48e6e0daad030afe9cb8c031aa46
cp "$D/src/external/libpng/src/scripts/pnglibconf.h.prebuilt" "$D/src/external/libpng/src/pnglibconf.h"
fetch renderdoc https://raw.githubusercontent.com/baldurk/renderdoc/v1.1/renderdoc/api/app/renderdoc_app.h \
  e7b5f0aa5b1b0eadc63a1c624c0ca7f5af133aa857d6a4271b0ef3d0bdb6868e file
# git pins (fetch_sources.py): tarballs of those commits, no checksum list upstream
for e in "spirv-tools SPIRV-Tools 65b2ace21293057714b7fa1e87bd764d3dcef305" \
         "spirv-headers SPIRV-Headers babee77020ff82b571d723ce2c0262e2ec0ee3f1" \
         "glslang glslang 7881226269b1596feb604515743f528f02041375"; do
  set -- $e
  dir="$D/src/external/$1/src"
  if [ ! -e "$dir/.xd-done" ]; then
    log "external: $1 @ ${3:0:12}"
    mkdir -p "$dir"
    curl -sfL "$(gh "$2" "$3")" | tar xz -C "$dir" --strip-components=1
    touch "$dir/.xd-done"
  fi
done

if [ ! -x "$D/venv/bin/cmake" ]; then
  log "cmake (PyPI, in $D/venv)"
  /opt/homebrew/bin/python3.12 -m venv "$D/venv"
  "$D/venv/bin/pip" install -q cmake
fi

G=$REPO/.cache/mesa-lineage/build-gl
S=$REPO/.cache/musl-sysroot
mkdir -p "$D/pc"
cat > "$D/toolchain.cmake" <<T
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER $S/cc-aarch64-musl-dyn)
set(CMAKE_CXX_COMPILER $S/c++-aarch64-musl-dyn)
set(CMAKE_SYSROOT $S/root)
set(CMAKE_FIND_ROOT_PATH $S/root $G $REPO/.cache/mesa-lineage/src)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(DE_CPU "DE_CPU_ARM_64")
set(CMAKE_AR $LLVM/llvm-ar CACHE FILEPATH "")
set(CMAKE_RANLIB $LLVM/llvm-ranlib CACHE FILEPATH "")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-L$G/src/egl -L$G/src/mesa/glapi/es2api")
T
cat > "$D/pc/egl.pc" <<T
Name: egl
Description: Mesa EGL (x-droid phone build)
Version: 1.5
Cflags: -I$REPO/.cache/mesa-lineage/src/include
Libs: -L$G/src/egl -lEGL
T

log "configure (surfaceless, GLES only)"
if [ ! -f "$D/build/build.ninja" ]; then
  PKG_CONFIG_LIBDIR=$REPO/$D/pc PKG_CONFIG_SYSROOT_DIR= "$D/venv/bin/cmake" -S "$D/src" -B "$D/build" \
    -G Ninja -DCMAKE_MAKE_PROGRAM=/opt/homebrew/bin/ninja \
    -DCMAKE_TOOLCHAIN_FILE="$REPO/$D/toolchain.cmake" -DDEQP_TARGET=surfaceless \
    -DCMAKE_BUILD_TYPE=Release -DXDROID_GLES_ONLY=ON \
    -DGLES2_LIBRARIES="$G/src/mesa/glapi/es2api/libGLESv2.so" \
    -DGLES2_INCLUDE_PATH="$REPO/.cache/mesa-lineage/src/include" \
    -DGLES3_INCLUDE_PATH="$REPO/.cache/mesa-lineage/src/include" \
    -DPython3_EXECUTABLE="$REPO/$D/venv/bin/python" >/dev/null
fi
log "build deqp-gles2, deqp-gles3, deqp-egl"
/opt/homebrew/bin/ninja -C "$D/build" deqp-gles2 deqp-gles3 deqp-egl | tail -1

log "package"
P=$D/pkg
rm -rf "$P"; mkdir -p "$P"
"$LLVM/llvm-strip" -o "$P/deqp-gles2" "$D/build/modules/gles2/deqp-gles2"
cp -R "$D/build/modules/gles2/gles2" "$P/"
cp "$D/src/external/openglcts/data/gl_cts/data/mustpass/gles/aosp_mustpass/main/gles2-main.txt" "$P/"
# GLES 3 (docs/MESA-G10.md "OpenGL ES 3.0"): the driver offers ES 3.0 itself
# since Mesa 0111, no MESA_GLES_VERSION_OVERRIDE is needed
"$LLVM/llvm-strip" -o "$P/deqp-gles3" "$D/build/modules/gles3/deqp-gles3"
cp -R "$D/build/modules/gles3/gles3" "$P/"
cp "$D/src/external/openglcts/data/gl_cts/data/mustpass/gles/aosp_mustpass/main/gles3-main.txt" "$P/"
# EGL (docs/GPU-DRIVER.md "dEQP-EGL"): its cases make their own displays,
# configs, surfaces and contexts; no data directory
"$LLVM/llvm-strip" -o "$P/deqp-egl" "$D/build/modules/egl/deqp-egl"
cp "$D/src/external/openglcts/data/gl_cts/data/mustpass/egl/aosp_mustpass/main/egl-main.txt" "$P/"
cp tools/deqp/deqp-run.sh "$P/"
"$S/cc-aarch64-musl-dyn" -O1 -g -shared -o "$P/crashtrace.so" tools/deqp/crashtrace.c
tar czf "$D/deqp.tar.gz" -C "$P" .
rm -rf "$P"
ls -la "$D/deqp.tar.gz"
