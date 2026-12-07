#!/bin/bash
# Build x-droid's A11 GPU driver tools on the Mac: LineageOS 23.2's Mesa
# (MESA_COMMIT in pins.env) with mesa/patches, then the compiler's test tool
# xd_compile (docs/MESA-G10.md), and compile the test kernels in mesa/tests.
#
#   scripts/host/build-mesa-mac.sh            build, then compile mesa/tests/*.cl
#
# Needs Homebrew's llvm, spirv-llvm-translator, meson, ninja, pkgconf, and a
# Python >= 3.10 with mako (created here as .cache/mesa-venv from Homebrew's
# python3.12). Tree: .cache/mesa-lineage/src (git, tag "base" = the pin;
# re-created when the patches change), build: .cache/mesa-lineage/build.
# Output: .cache/mesa-lineage/tests/<kernel>.bin, disassembled with
# tools/re/g10dis.py.
set -euo pipefail
cd "$(dirname "$0")/../.."
REPO=$PWD
. ./pins.env

W=.cache/mesa-lineage
SRC=$W/src
LLVM=/opt/homebrew/opt/llvm/bin
SPIRV=/opt/homebrew/opt/spirv-llvm-translator/bin
VENV=.cache/mesa-venv
log() { printf '\n==> %s\n' "$*"; }

for t in "$LLVM/clang" "$SPIRV/llvm-spirv" /opt/homebrew/bin/meson /opt/homebrew/bin/ninja \
         /opt/homebrew/bin/python3.12; do
  [ -x "$t" ] || { echo "missing $t (brew install llvm spirv-llvm-translator meson ninja pkgconf python@3.12)" >&2; exit 1; }
done
if [ ! -x "$VENV/bin/python3" ]; then
  /opt/homebrew/bin/python3.12 -m venv "$VENV"
  "$VENV/bin/pip" install -q mako packaging pyyaml
fi
export PATH="$REPO/$VENV/bin:$LLVM:/opt/homebrew/bin:$PATH"

log "Mesa $MESA_COMMIT with mesa/patches"
STAMP=$(cat mesa/patches/*.patch | shasum -a 256 | cut -c1-16)
if [ "$(cat "$W/.stamp" 2>/dev/null)" != "$MESA_COMMIT $STAMP" ]; then
  if [ ! -d "$SRC/.git" ]; then
    mkdir -p "$W"
    curl -sfL "https://codeload.github.com/${MESA_REPO#https://github.com/}/tar.gz/$MESA_COMMIT" | tar xz -C "$W"
    rm -rf "$SRC"
    mv "$W/android_external_mesa-$MESA_COMMIT" "$SRC"
    git -C "$SRC" -c init.templateDir= init -q
    git -C "$SRC" add -A
    git -C "$SRC" -c user.name=x -c user.email=x@x commit -qm "$MESA_COMMIT"
    git -C "$SRC" tag base
  fi
  git -C "$SRC" reset -q --hard base
  git -C "$SRC" -c user.name=x -c user.email=x@x am -q "$REPO"/mesa/patches/*.patch
  echo "$MESA_COMMIT $STAMP" > "$W/.stamp"
  rm -rf "$W/build"
fi

log "Building xd_compile"
if [ ! -f "$W/build/build.ninja" ]; then
  meson setup "$W/build" "$SRC" -Dtools=xdroid -Dgallium-drivers= -Dvulkan-drivers= \
    -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false \
    -Dgles1=disabled -Dgles2=disabled -Dllvm=disabled -Dvalgrind=disabled \
    -Dlibunwind=disabled -Dbuildtype=debug >/dev/null
fi
ninja -C "$W/build" src/xdroid/compiler/xd_compile >/dev/null

log "Test kernels (mesa/tests/*.cl -> SPIR-V -> A11)"
mkdir -p "$W/tests"
for cl in mesa/tests/*.cl; do
  name=$(basename "$cl" .cl)
  "$LLVM/clang" -cl-std=CL2.0 -target spir64 -O2 -emit-llvm -c -Xclang -finclude-default-header \
    "$cl" -o "$W/tests/$name.bc"
  "$SPIRV/llvm-spirv" "$W/tests/$name.bc" -o "$W/tests/$name.spv"
  # every kernel in the file: kernel void NAME(
  for k in $(sed -n 's/.*kernel void \([A-Za-z0-9_]*\).*/\1/p' "$cl"); do
    "$W/build/src/xdroid/compiler/xd_compile" "$W/tests/$name.spv" "$k" "$W/tests/$k.bin" \
      2> "$W/tests/$k.log" || { echo "$k: FAILED (see $W/tests/$k.log)"; continue; }
  done
done
