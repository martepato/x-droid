#!/bin/bash
# Build x-droid's Mesa (the gallium driver and its test tools) for the phone's
# phase-1 Linux on the Mac: aarch64, statically linked against musl, so the
# binaries run on the test ramdisk (busybox + musl) without any libraries.
#
#   scripts/host/build-mesa-phone.sh        the driver's test tools (static)
#   scripts/host/build-mesa-phone.sh gl     Mesa's GL stack (EGL, GLES2, libgallium
#                                           with the driver; shared, musl) and
#                                           tools/gles/gles-test; run them with
#                                           scripts/host/gles-phone.sh
#   scripts/host/build-mesa-phone.sh ref    the same GL stack with softpipe, Mesa's
#                                           software rasterizer, instead of the
#                                           driver (.cache/mesa-lineage/build-ref):
#                                           a reference for Skia's GPU path
#                                           (tools/skia/dm-run.sh REF=1)
#
# Writes xd-cl-run and xd-draw in .cache/mesa-lineage/build-phone/src/gallium/
# drivers/xdroid (scripts/host/pvr-xdtests.py --gallium and
# scripts/host/gpu-draw-check.py send them to the phone).
#
# The sysroot (.cache/musl-sysroot/root) comes from Alpine's aarch64 packages
# (musl, its headers, Linux headers, libc++, compiler-rt), fetched once from
# Alpine's mirror. Homebrew's clang compiles against it through a wrapper
# that hands the linker musl's and compiler-rt's start files explicitly
# (there is no GCC installation for the target). Needs Homebrew's llvm and
# lld, meson, ninja and the Mesa venv (scripts/host/build-mesa-mac.sh); the GL
# build also bison 3 (brew install bison) and fetches libdrm through Mesa's wrap.
set -euo pipefail
cd "$(dirname "$0")/../.."
REPO=$PWD
S=$REPO/.cache/musl-sysroot
ALPINE=https://dl-cdn.alpinelinux.org/alpine/v3.24/main/aarch64
PKGS="musl-1.2.6-r3 musl-dev-1.2.6-r3 linux-headers-7.0.0-r1 compiler-rt-22.1.3-r0
libc++-dev-22.1.3-r0 libc++-static-22.1.3-r0 llvm-libunwind-static-22.1.3-r0
libc++-22.1.3-r0 llvm-libunwind-22.1.3-r0"
LLVM=/opt/homebrew/opt/llvm/bin
LLD=/opt/homebrew/opt/lld/bin/ld.lld
log() { printf '\n==> %s\n' "$*"; }

log "musl sysroot (Alpine v3.24, aarch64)"
mkdir -p "$S/apk" "$S/root"
for p in $PKGS; do
  if [ ! -f "$S/apk/$p.apk" ]; then
    curl -sfL -o "$S/apk/$p.apk.part" "$ALPINE/$p.apk"
    mv "$S/apk/$p.apk.part" "$S/apk/$p.apk"
    tar xzf "$S/apk/$p.apk" -C "$S/root" 2>/dev/null || true
  fi
done
ln -sf libunwind.so.1 "$S/root/usr/lib/libunwind.so"
RT=$S/root/usr/lib/llvm22/lib/clang/22/lib/aarch64-alpine-linux-musl
[ -f "$RT/libclang_rt.builtins-aarch64.a" ] || { echo "ERROR: compiler-rt missing in $RT" >&2; exit 1; }

log "Compiler wrapper and meson cross file"
cat > "$S/cc-aarch64-musl" <<EOF
#!/bin/bash
# clang for aarch64 Linux with musl, static (written by build-mesa-phone.sh)
R="$S/root"
RT="$RT"
CC=$LLVM/clang
common=(--target=aarch64-linux-musl --sysroot="\$R")
case "\$(basename "\$0")" in *++*) CC=$LLVM/clang++; common+=(-nostdinc++ -isystem "\$R/usr/include/c++/v1") ;; esac
link=1
for a in "\$@"; do case "\$a" in -c|-E|-S|-M|-MM) link=0 ;; esac; done
if [ \$link = 0 ]; then
  exec "\$CC" "\${common[@]}" "\$@"
fi
cxx=()
case "\$(basename "\$0")" in *++*) cxx=(-lc++ -lc++abi -lunwind) ;; esac
exec "\$CC" "\${common[@]}" -fuse-ld=lld --ld-path=$LLD -static -nostartfiles -nodefaultlibs \\
  "\$R/usr/lib/crt1.o" "\$R/usr/lib/crti.o" "\$RT/clang_rt.crtbegin-aarch64.o" \\
  "\$@" \\
  -Wl,--start-group "\${cxx[@]}" -lc "\$RT/libclang_rt.builtins-aarch64.a" -Wl,--end-group \\
  "\$RT/clang_rt.crtend-aarch64.o" "\$R/usr/lib/crtn.o"
EOF
chmod +x "$S/cc-aarch64-musl"
ln -sf cc-aarch64-musl "$S/c++-aarch64-musl"
# the dynamic variant (Mesa's GL stack: shared libEGL, libGLESv2, libgallium;
# the phone's ramdisk has musl's loader /lib/ld-musl-aarch64.so.1)
cat > "$S/cc-aarch64-musl-dyn" <<EOF
#!/bin/bash
# clang for aarch64 Linux with musl, dynamic (written by build-mesa-phone.sh)
R="$S/root"
RT="$RT"
CC=$LLVM/clang
common=(--target=aarch64-linux-musl --sysroot="\$R" -fPIC)
case "\$(basename "\$0")" in *++*) CC=$LLVM/clang++; common+=(-nostdinc++ -isystem "\$R/usr/include/c++/v1") ;; esac
link=1 shared=0
for a in "\$@"; do case "\$a" in -c|-E|-S|-M|-MM) link=0 ;; -shared) shared=1 ;; esac; done
if [ \$link = 0 ]; then
  exec "\$CC" "\${common[@]}" "\$@"
fi
cxx=()
case "\$(basename "\$0")" in *++*) cxx=(-lc++ -lc++abi -lunwind) ;; esac
start=("\$R/usr/lib/crti.o" "\$RT/clang_rt.crtbegin-aarch64.o")
[ \$shared = 1 ] || start=("\$R/usr/lib/Scrt1.o" "\${start[@]}" -Wl,-dynamic-linker,/lib/ld-musl-aarch64.so.1)
exec "\$CC" "\${common[@]}" -fuse-ld=lld --ld-path=$LLD -nostartfiles -nodefaultlibs \\
  -L"\$R/usr/lib" "\${start[@]}" "\$@" \\
  "\${cxx[@]}" -lc "\$RT/libclang_rt.builtins-aarch64.a" \\
  "\$RT/clang_rt.crtend-aarch64.o" "\$R/usr/lib/crtn.o"
EOF
chmod +x "$S/cc-aarch64-musl-dyn"
ln -sf cc-aarch64-musl-dyn "$S/c++-aarch64-musl-dyn"
cat > "$S/aarch64-musl-dyn.cross" <<EOF
[binaries]
c = '$S/cc-aarch64-musl-dyn'
cpp = '$S/c++-aarch64-musl-dyn'
ar = '$LLVM/llvm-ar'
strip = '$LLVM/llvm-strip'
pkg-config = '/usr/bin/false'

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[properties]
needs_exe_wrapper = true
EOF

cat > "$S/aarch64-musl.cross" <<EOF
[binaries]
c = '$S/cc-aarch64-musl'
cpp = '$S/c++-aarch64-musl'
ar = '$LLVM/llvm-ar'
strip = '$LLVM/llvm-strip'
pkg-config = '/usr/bin/false'

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[properties]
needs_exe_wrapper = true
EOF

log "Mesa (the tree build-mesa-mac.sh keeps in .cache/mesa-lineage/src)"
[ -d .cache/mesa-lineage/src/src/gallium/drivers/xdroid ] || \
  { echo "ERROR: run scripts/host/build-mesa-mac.sh first (it applies mesa/patches)" >&2; exit 1; }
export PATH="$REPO/.cache/mesa/venv/bin:$LLVM:/opt/homebrew/bin:$PATH"
B=.cache/mesa-lineage/build-phone
if [ ! -f "$B/build.ninja" ]; then
  meson setup "$B" .cache/mesa-lineage/src --cross-file "$S/aarch64-musl.cross" \
    -Ddefault_library=static -Dbuildtype=debugoptimized -Dtools=xdroid -Dgallium-drivers=xdroid \
    -Dvulkan-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false \
    -Dgles1=disabled -Dgles2=disabled -Dllvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled \
    -Dzlib=disabled -Dzstd=disabled -Dexpat=disabled -Dxmlconfig=disabled -Dshader-cache=disabled \
    >/dev/null
fi
if [ "${1:-}" = ref ]; then
  log "Mesa's GL stack with softpipe (the reference)"
  export PATH="/opt/homebrew/opt/bison/bin:$PATH"
  R=.cache/mesa-lineage/build-ref
  if [ ! -f "$R/build.ninja" ]; then
    meson setup "$R" .cache/mesa-lineage/src --cross-file "$S/aarch64-musl-dyn.cross" \
      -Dbuildtype=release -Dgallium-drivers=softpipe -Dvulkan-drivers= -Dplatforms= \
      -Degl=enabled -Dgles2=enabled -Dgles1=disabled -Dopengl=true -Dglx=disabled -Dgbm=disabled \
      -Dllvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dzlib=disabled -Dzstd=disabled \
      -Dexpat=disabled -Dxmlconfig=disabled -Dshader-cache=disabled -Dallow-fallback-for=libdrm \
      -Dlibdrm:intel=disabled -Dlibdrm:radeon=disabled -Dlibdrm:amdgpu=disabled \
      -Dlibdrm:nouveau=disabled -Dlibdrm:vmwgfx=disabled -Dlibdrm:tests=false \
      -Dlibdrm:man-pages=disabled -Dlibdrm:valgrind=disabled -Dlibdrm:cairo-tests=disabled >/dev/null
  fi
  ninja -C "$R" >/dev/null
  file "$R/src/gallium/targets/dri/libgallium-25.3.3.so"
  exit 0
fi
if [ "${1:-}" != gl ]; then
  ninja -C "$B" src/gallium/drivers/xdroid/xd-cl-run src/gallium/drivers/xdroid/xd-draw >/dev/null
  file "$B/src/gallium/drivers/xdroid/xd-cl-run" "$B/src/gallium/drivers/xdroid/xd-draw"
  exit 0
fi

log "Mesa's GL stack (EGL surfaceless, GLES2, the xdroid gallium driver; shared)"
export PATH="/opt/homebrew/opt/bison/bin:$PATH"
G=.cache/mesa-lineage/build-gl
# zlib for the shader cache (program binaries: dEQP-GLES3's program_binary
# cases): dEQP's copy when it is there, else Mesa's zlib.wrap downloads it
Z=.cache/mesa-lineage/src/subprojects/zlib-1.3.1
if [ ! -f "$Z/meson.build" ] && [ -f .cache/deqp/src/external/zlib/src/zlib.h ]; then
  mkdir -p "$Z"
  cp .cache/deqp/src/external/zlib/src/*.[ch] "$Z/"
  cat > "$Z/meson.build" <<'ZEOF'
# zlib from dEQP's copy (x-droid: the musl test build's shader cache)
project('zlib', 'c')
zlib = static_library('z',
  'adler32.c', 'compress.c', 'crc32.c', 'deflate.c', 'gzclose.c', 'gzlib.c',
  'gzread.c', 'gzwrite.c', 'infback.c', 'inffast.c', 'inflate.c', 'inftrees.c',
  'trees.c', 'uncompr.c', 'zutil.c',
  c_args : ['-DHAVE_UNISTD_H', '-DHAVE_STDARG_H', '-w'], pic : true)
zlib_dep = declare_dependency(link_with : zlib, include_directories : include_directories('.'))
meson.override_dependency('zlib', zlib_dep)
ZEOF
fi
if [ ! -f "$G/build.ninja" ]; then
  meson setup "$G" .cache/mesa-lineage/src --cross-file "$S/aarch64-musl-dyn.cross" \
    -Dbuildtype=debugoptimized -Dgallium-drivers=xdroid -Dvulkan-drivers= -Dplatforms= \
    -Degl=enabled -Dgles2=enabled -Dgles1=enabled -Dopengl=true -Dglx=disabled -Dgbm=disabled \
    -Dllvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dzlib=enabled -Dzstd=disabled \
    -Dexpat=disabled -Dxmlconfig=disabled -Dshader-cache=enabled -Dallow-fallback-for=libdrm \
    -Dlibdrm:intel=disabled -Dlibdrm:radeon=disabled -Dlibdrm:amdgpu=disabled \
    -Dlibdrm:nouveau=disabled -Dlibdrm:vmwgfx=disabled -Dlibdrm:tests=false \
    -Dlibdrm:man-pages=disabled -Dlibdrm:valgrind=disabled -Dlibdrm:cairo-tests=disabled >/dev/null
elif python3 -c 'import json, sys
sys.exit(not any(o["name"] == "shader-cache" and o["value"] == "disabled"
                 for o in json.load(open(sys.argv[1]))))' "$G/meson-info/intro-buildoptions.json" 2>/dev/null; then
  # a build directory from before the shader cache
  meson configure "$G" -Dzlib=enabled -Dshader-cache=enabled >/dev/null
fi
# OpenGL ES 1 as Android's Mesa builds it (mesa3d_cross.mk leaves gles1 at
# its default, enabled): without it Mesa still offers EGL_OPENGL_ES_BIT
# (st computes an ES 1 version whatever the build) and every ES 1 context
# fails with EGL_BAD_ALLOC (dEQP-EGL create_context, surfaceless_context)
if python3 -c 'import json, sys
sys.exit(not any(o["name"] == "gles1" and o["value"] == "disabled"
                 for o in json.load(open(sys.argv[1]))))' "$G/meson-info/intro-buildoptions.json" 2>/dev/null; then
  meson configure "$G" -Dgles1=enabled >/dev/null
fi
ninja -C "$G" >/dev/null
"$S/cc-aarch64-musl-dyn" -O2 -g -Wall -I.cache/mesa-lineage/src/include -o "$G/gles-test" \
  tools/gles/gles-test.c -L"$G/src/egl" -L"$G/src/mesa/glapi/es2api" -lEGL -lGLESv2 \
  -Wl,-rpath-link,"$G/src/gallium/targets/dri" -Wl,-rpath-link,"$G/subprojects/libdrm-2.4.123"
file "$G/src/gallium/targets/dri/libgallium-25.3.3.so" "$G/gles-test"
