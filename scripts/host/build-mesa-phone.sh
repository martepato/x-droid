#!/bin/bash
# Build x-droid's Mesa (the gallium driver and its test tools) for the phone's
# phase-1 Linux on the Mac: aarch64, statically linked against musl, so the
# binaries run on the test ramdisk (busybox + musl) without any libraries.
#
#   scripts/host/build-mesa-phone.sh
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
# lld, meson, ninja and the Mesa venv (scripts/host/build-mesa-mac.sh).
set -euo pipefail
cd "$(dirname "$0")/../.."
REPO=$PWD
S=$REPO/.cache/musl-sysroot
ALPINE=https://dl-cdn.alpinelinux.org/alpine/v3.24/main/aarch64
PKGS="musl-1.2.6-r3 musl-dev-1.2.6-r3 linux-headers-7.0.0-r1 compiler-rt-22.1.3-r0
libc++-dev-22.1.3-r0 libc++-static-22.1.3-r0 llvm-libunwind-static-22.1.3-r0"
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
case "\$(basename "\$0")" in *++*) CC=$LLVM/clang++; common+=(-stdlib=libc++ -nostdinc++ -isystem "\$R/usr/include/c++/v1") ;; esac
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
ninja -C "$B" src/gallium/drivers/xdroid/xd-cl-run src/gallium/drivers/xdroid/xd-draw >/dev/null
file "$B/src/gallium/drivers/xdroid/xd-cl-run" "$B/src/gallium/drivers/xdroid/xd-draw"
