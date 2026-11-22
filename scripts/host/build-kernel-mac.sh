#!/bin/bash
# Build the phase 1 kernel (Image.gz + device trees) on the Mac, without the
# Linux build machine, from the same pins, patches and config fragments as
# scripts/build/build-bootchain.sh. Then put it on the phone with
# scripts/host/kexec.sh (or scripts/host/boot.sh).
#
#   scripts/host/build-kernel-mac.sh
#
# Needs Homebrew's LLVM, lld, GNU make, GNU sed and OpenSSL (brew install llvm
# lld make gnu-sed openssl@3). Uses:
#
#   .cache/kbuild.sparseimage    a case-sensitive APFS image (the kernel tree
#                                has files that differ only in case), mounted
#                                at /Volumes/xdroid-kbuild; source in linux/,
#                                build in out/
#   .cache/kbuild-src/           the pinned kernel tarball and Hoolock's
#                                config_16k
#   .cache/kbuild-mac/           shims for the kernel's Linux-only host
#                                pieces: glibc's elf.h, byteswap.h, endian.h,
#                                features.h, mac-compat.h; a cp wrapper (GNU
#                                -T)
#
# Writes out/Image.gz, out/dtbs/t8015-*.dtb and out/kernel.config, as the
# build machine does. The toolchain differs (Homebrew clang instead of the
# build machine's): the merged config is otherwise identical.
set -euo pipefail
cd "$(dirname "$0")/../.."
REPO=$PWD
. ./pins.env
BOARD=${BOARD:-d221}

LLVM_BIN=${LLVM_BIN:-/opt/homebrew/opt/llvm/bin}
LLD_BIN=${LLD_BIN:-/opt/homebrew/opt/lld/bin}	# Homebrew ships lld on its own
GNUMAKE_DIR=${GNUMAKE_DIR:-/opt/homebrew/opt/make/libexec/gnubin}
GNUSED_DIR=${GNUSED_DIR:-/opt/homebrew/opt/gnu-sed/libexec/gnubin}	# sed -i, \+, \x00
for t in "$LLVM_BIN/clang" "$LLD_BIN/ld.lld" "$GNUMAKE_DIR/make" "$GNUSED_DIR/sed"; do
  [ -x "$t" ] || { echo "ERROR: $t missing (brew install llvm lld make gnu-sed)" >&2; exit 1; }
done

VOL=/Volumes/xdroid-kbuild
IMG=.cache/kbuild.sparseimage
SRC=.cache/kbuild-src
SHIM=$REPO/.cache/kbuild-mac
log() { printf '\n==> %s\n' "$*"; }

log "Case-sensitive build volume"
if [ ! -d "$VOL" ]; then
  [ -f "$IMG" ] || hdiutil create -size 40g -type SPARSE -fs "Case-sensitive APFS" \
    -volname xdroid-kbuild "$IMG" >/dev/null
  hdiutil attach "$IMG" >/dev/null
fi
echo "$VOL"

log "Pinned sources"
mkdir -p "$SRC"
TARBALL="$SRC/linux-$LINUX_COMMIT.tar.gz"
[ -f "$TARBALL" ] || curl -sSfL -o "$TARBALL" \
  "https://codeload.github.com/HoolockLinux/linux/tar.gz/$LINUX_COMMIT"
[ -f "$SRC/config_16k-$DOCS_COMMIT" ] || curl -sSfL -o "$SRC/config_16k-$DOCS_COMMIT" \
  "https://raw.githubusercontent.com/HoolockLinux/docs/$DOCS_COMMIT/config_16k"

log "Host shims"
mkdir -p "$SHIM/hostinc" "$SHIM/bin"
[ -f "$SHIM/hostinc/elf.h" ] || curl -sSfL -o "$SHIM/hostinc/elf.h" \
  "https://raw.githubusercontent.com/bminor/glibc/glibc-2.40/elf/elf.h"
: > "$SHIM/hostinc/features.h"
cat > "$SHIM/hostinc/byteswap.h" <<'EOF'
#pragma once
#include <libkern/OSByteOrder.h>
#define bswap_16(x) OSSwapInt16(x)
#define bswap_32(x) OSSwapInt32(x)
#define bswap_64(x) OSSwapInt64(x)
EOF
cat > "$SHIM/hostinc/endian.h" <<'EOF'
#pragma once
#include <machine/endian.h>
#include <libkern/OSByteOrder.h>
#define __BYTE_ORDER BYTE_ORDER
#define __LITTLE_ENDIAN LITTLE_ENDIAN
#define __BIG_ENDIAN BIG_ENDIAN
#define htole16(x) OSSwapHostToLittleInt16(x)
#define htole32(x) OSSwapHostToLittleInt32(x)
#define htole64(x) OSSwapHostToLittleInt64(x)
#define le16toh(x) OSSwapLittleToHostInt16(x)
#define le32toh(x) OSSwapLittleToHostInt32(x)
#define le64toh(x) OSSwapLittleToHostInt64(x)
#define htobe16(x) OSSwapHostToBigInt16(x)
#define htobe32(x) OSSwapHostToBigInt32(x)
#define htobe64(x) OSSwapHostToBigInt64(x)
#define be16toh(x) OSSwapBigToHostInt16(x)
#define be32toh(x) OSSwapBigToHostInt32(x)
#define be64toh(x) OSSwapBigToHostInt64(x)
EOF
cat > "$SHIM/hostinc/mac-compat.h" <<'EOF'
/* Included into every host program: Linux interfaces macOS lacks. */
#pragma once
#ifdef __APPLE__
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#ifndef O_LARGEFILE
#define O_LARGEFILE 0
#endif
/* usr/gen_init_cpio falls back to read/write when this fails */
static inline ssize_t copy_file_range(int fd_in, off_t *off_in, int fd_out, off_t *off_out,
				      size_t len, unsigned int flags)
{
	(void)fd_in; (void)off_in; (void)fd_out; (void)off_out; (void)len; (void)flags;
	errno = ENOSYS;
	return -1;
}
#endif
EOF
cat > "$SHIM/bin/cp" <<'EOF'
#!/bin/bash
# GNU cp's -T (target is a file, not a directory) does not exist on macOS;
# with exactly one source and one target plain cp means the same.
args=()
for a in "$@"; do [ "$a" = "-T" ] || args+=("$a"); done
exec /bin/cp "${args[@]}"
EOF
rm -f "$SHIM/bin/sed"
chmod +x "$SHIM/bin/cp"
export PATH="$SHIM/bin:$LLVM_BIN:$LLD_BIN:$GNUMAKE_DIR:$GNUSED_DIR:$PATH"
OPENSSL=${OPENSSL:-/opt/homebrew/opt/openssl@3}
[ -f "$OPENSSL/include/openssl/bio.h" ] || { echo "ERROR: no OpenSSL headers in $OPENSSL (brew install openssl@3)" >&2; exit 1; }
HOSTCFLAGS="-I$SHIM/hostinc -include $SHIM/hostinc/mac-compat.h -D_UUID_T -D__GETHOSTUUID_H -I$OPENSSL/include"
HOSTLDFLAGS="-L$OPENSSL/lib"

log "Source tree at $LINUX_COMMIT with kernel/phase1-patches"
STAMP=$(cat "$TARBALL" kernel/phase1-patches/*.patch | shasum -a 256 | cut -c1-16)
if [ "$(cat "$VOL/linux/.xdroid-stamp" 2>/dev/null)" != "$STAMP" ]; then
  if [ -d "$VOL/linux/.git" ] && git -C "$VOL/linux" rev-parse -q --verify base >/dev/null; then
    git -C "$VOL/linux" am --abort >/dev/null 2>&1 || true
    git -C "$VOL/linux" reset -q --hard base
  else
    rm -rf "$VOL/linux" && mkdir -p "$VOL/linux"
    tar xzf "$TARBALL" -C "$VOL/linux" --strip-components=1
    git -C "$VOL/linux" -c init.templateDir= init -q
    git -C "$VOL/linux" add -A
    git -C "$VOL/linux" -c user.email=x@x -c user.name=x commit -qm "$LINUX_COMMIT"
    git -C "$VOL/linux" tag base
  fi
  for p in kernel/phase1-patches/*.patch; do
    git -C "$VOL/linux" -c user.email=x@x -c user.name=x am -q "$REPO/$p"
  done
  echo "$STAMP" > "$VOL/linux/.xdroid-stamp"
  echo "patches applied"
else
  echo "unchanged"
fi

log "Config: Hoolock's config_16k + kernel/$BOARD.config"
O="$VOL/out"
mkdir -p "$O"
kmake() {
  make -C "$VOL/linux" O="$O" ARCH=arm64 LLVM=1 HOSTCFLAGS="$HOSTCFLAGS" HOSTLDFLAGS="$HOSTLDFLAGS" "$@"
}
( cd "$VOL/linux" && KCONFIG_CONFIG="$O/.config.new" ARCH=arm64 LLVM=1 \
    scripts/kconfig/merge_config.sh -m -O "$O" "$REPO/$SRC/config_16k-$DOCS_COMMIT" \
    "$REPO/kernel/$BOARD.config" >/dev/null )
kmake -s KCONFIG_CONFIG="$O/.config.new" olddefconfig
if cmp -s "$O/.config.new" "$O/.config"; then
  rm -f "$O/.config.new" "$O/.config.new.old"; echo "unchanged"
else
  mv "$O/.config.new" "$O/.config"; rm -f "$O/.config.new.old"
fi
grep -q '^CONFIG_ARM64_16K_PAGES=y' "$O/.config" || { echo "ERROR: not 16K pages" >&2; exit 1; }

log "Building Image.gz and the device trees"
START=$(date +%s)
kmake -j"$(sysctl -n hw.ncpu)" Image.gz dtbs
echo "built in $(( $(date +%s) - START )) s"

log "Into out/"
cp "$O/arch/arm64/boot/Image.gz" out/Image.gz
mkdir -p out/dtbs
cp "$O"/arch/arm64/boot/dts/apple/t8015-*.dtb out/dtbs/
cp "$O/.config" out/kernel.config
ls -la out/Image.gz out/dtbs/t8015-$BOARD.dtb
echo "next: scripts/host/kexec.sh (or scripts/host/boot.sh for a full boot)"
