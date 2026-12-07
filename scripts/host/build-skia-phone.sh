#!/bin/bash
# Build Skia's DM test runner for the phone (aarch64 musl, EGL surfaceless,
# GLES through x-droid's Mesa) and package it with its resources:
#
#   scripts/host/build-skia-phone.sh       -> .cache/skia/skia-dm.tar.gz
#
# Needs Mesa's GL stack built first (scripts/host/build-mesa-phone.sh gl: DM
# links against its libEGL and libGLESv2) and the musl cross compilers
# (.cache/musl-sysroot). On the phone, unpack into /tmp/gl/skia and run
# tools/skia/dm-run.sh there; compare with tools/skia/dm-compare.py
# (docs/MESA-G10.md, "Skia").
#
# Skia is chrome/m138. Only the libraries DM needs for the GMs are fetched
# (zlib, libpng, expat, libwebp, libjpeg-turbo, wuffs, at the revisions
# m138's DEPS names); fonts, PDF, SVG, Skottie, text shaping, Vulkan,
# Graphite and perfetto are left out. tools/skia/skia-musl.patch keeps
# glibc's backtrace() out of the crash handler.
set -euo pipefail
cd "$(dirname "$0")/../.."
REPO=$PWD
W=.cache/skia
SRC=$W/src
MESA=$REPO/.cache/mesa-lineage
CC=$REPO/.cache/musl-sysroot/cc-aarch64-musl-dyn
CXX=$REPO/.cache/musl-sysroot/c++-aarch64-musl-dyn
log() { printf '\n==> %s\n' "$*"; }

for t in "$CC" "$CXX" /opt/homebrew/opt/llvm/bin/llvm-ar /opt/homebrew/bin/ninja \
         "$MESA/build-gl/src/egl/libEGL.so.1.0.0"; do
  [ -e "$t" ] || { echo "missing $t (build-mesa-phone.sh gl, the musl sysroot, brew install llvm ninja)" >&2; exit 1; }
done

if [ ! -f "$SRC/DEPS" ]; then
  log "Skia chrome/m138"
  mkdir -p "$W"
  curl -sfL https://codeload.github.com/google/skia/tar.gz/refs/heads/chrome/m138 -o "$W/skia.tar.gz"
  rm -rf "$SRC" && mkdir -p "$SRC"
  tar xzf "$W/skia.tar.gz" -C "$SRC" --strip-components=1
  patch -d "$SRC" -p1 < tools/skia/skia-musl.patch
fi

# third_party/externals/NAME from googlesource's +archive tarballs
ext() {
  local name=$1 url=$2
  [ -n "$(ls -A "$SRC/third_party/externals/$name" 2>/dev/null)" ] && return
  log "external $name"
  mkdir -p "$SRC/third_party/externals/$name"
  curl -sfL "$url" | tar xz -C "$SRC/third_party/externals/$name"
}
G=https://chromium.googlesource.com
ext zlib "$G/chromium/src/third_party/zlib/+archive/646b7f569718921d7d4b5b8e22572ff6c76f2596.tar.gz"
ext libpng https://skia.googlesource.com/third_party/libpng.git/+archive/ed217e3e601d8e462f7fd1e04bed43ac42212429.tar.gz
ext expat "$G/external/github.com/libexpat/libexpat.git/+archive/8e49998f003d693213b538ef765814c7d21abada.tar.gz"
ext libwebp "$G/webm/libwebp.git/+archive/845d5476a866141ba35ac133f856fa62f0b7445f.tar.gz"
ext libjpeg-turbo "$G/chromium/deps/libjpeg_turbo.git/+archive/e14cbfaa85529d47f9f55b0f104a579c1061f9ad.tar.gz"
ext wuffs https://skia.googlesource.com/external/github.com/google/wuffs-mirror-release-c.git/+archive/e3f919ccfe3ef542cfc983a82146070258fb57f8.tar.gz

[ -x "$SRC/bin/gn" ] || (cd "$SRC" && python3 bin/fetch-gn)

log "gn args (out/phone)"
mkdir -p "$SRC/out/phone"
cat > "$SRC/out/phone/args.gn" <<EOF
target_os = "linux"
target_cpu = "arm64"
cc = "$CC"
cxx = "$CXX"
ar = "/opt/homebrew/opt/llvm/bin/llvm-ar"
is_debug = false
is_official_build = false
skia_enable_tools = true
skia_use_gl = true
skia_use_egl = true
skia_use_x11 = false
skia_use_vulkan = false
skia_use_dawn = false
skia_enable_graphite = false
skia_use_freetype = false
skia_use_fontconfig = false
skia_enable_fontmgr_empty = true
skia_use_harfbuzz = false
skia_use_icu = false
skia_use_expat = false
skia_use_libjpeg_turbo_decode = true
skia_use_libjpeg_turbo_encode = true
skia_use_libwebp_decode = true
skia_use_libwebp_encode = true
skia_use_wuffs = true
skia_use_zlib = true
skia_use_system_zlib = false
skia_use_libpng_decode = true
skia_use_libpng_encode = true
skia_use_system_libpng = false
skia_enable_pdf = false
skia_enable_skottie = false
skia_enable_svg = false
skia_use_piex = false
skia_use_dng_sdk = false
skia_use_lua = false
skia_enable_skshaper = false
skia_enable_skparagraph = false
skia_enable_skunicode = false
skia_use_perfetto = false
extra_cflags = [ "-I$MESA/src/include", "-Wno-error" ]
extra_ldflags = [ "-L$MESA/build-gl/src/egl", "-L$MESA/build-gl/src/mesa/glapi/es2api" ]
EOF
(cd "$SRC" && bin/gn gen out/phone >/dev/null)

log "dm"
/opt/homebrew/bin/ninja -C "$SRC/out/phone" dm

log "package"
rm -rf "$W/pkg" && mkdir -p "$W/pkg"
/opt/homebrew/opt/llvm/bin/llvm-strip -o "$W/pkg/dm" "$SRC/out/phone/dm"
cp -R "$SRC/resources" "$W/pkg/"
cp tools/skia/dm-run.sh "$W/pkg/"
tar czf "$W/skia-dm.tar.gz" -C "$W/pkg" .
ls -la "$W/skia-dm.tar.gz"
