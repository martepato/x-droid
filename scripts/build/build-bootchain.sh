#!/usr/bin/env bash
# Builds the phase 1 boot chain for the iPhone X (A1901 / D221AP):
#   m1n1 (Hoolock iDevice fork) + Hoolock kernel + t8015 device trees
#   + test ramdisk, concatenated into one payload that pongoOS can boot.
#
# Runs on Linux only (Debian/Ubuntu, x86_64 or arm64). The work directory must
# be on a case-sensitive filesystem, so it must NOT live inside a macOS folder.
# Run as root once with STEP_DEPS=1: it installs the apt packages and Rust
# (through rustup). Without it the script checks for them and lists what is
# missing.

set -euo pipefail

# Checked before anything else so that macOS gets a clear answer.
if [ "$(uname -s)" != "Linux" ]; then
  echo "ERROR: this script only runs on the Linux build machine." >&2
  echo "       On the Mac, copy the out/ folder over from there and use scripts/host/boot.sh." >&2
  exit 1
fi

# ----------------------------------------------------------------------------
# Settings
# ----------------------------------------------------------------------------
WORK_DIR="${WORK_DIR:-$HOME/iphone-droid-work}"   # sources and build trees
JOBS="$(nproc)"

STEP_DEPS="${STEP_DEPS:-0}"   # 1 = apt-get install build dependencies (needs root)
# Each step can also be switched from the environment, e.g.
#   STEP_FETCH=0 STEP_M1N1=0 STEP_KERNEL=0 STEP_INITRAMFS=0 scripts/build/build-bootchain.sh
# re-runs only the payload step from what is already in out/.
STEP_FETCH="${STEP_FETCH:-1}"   # clone/update sources at the pinned commits
STEP_M1N1="${STEP_M1N1:-1}"
STEP_KERNEL="${STEP_KERNEL:-1}"
STEP_INITRAMFS="${STEP_INITRAMFS:-1}"
STEP_PAYLOAD="${STEP_PAYLOAD:-1}"

BOARD="d221"                                   # apple,d221 = iPhone X (GSM)
DTB_GLOB="t8015-*.dtb"                         # m1n1 picks the matching one
# Kernel command line. The last console= becomes /dev/console, so userspace
# output lands on the serial line (DCSD cable); kernel messages go to both.
# Can be set from the environment, e.g. with pd_ignore_unused added for the
# GPU experiments (docs/GPU.md).
BOOTARGS="${BOOTARGS-earlycon console=tty0 console=ttySAC0,115200 loglevel=7}"
# ----------------------------------------------------------------------------

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="$REPO_DIR/out"
SRC_DIR="$WORK_DIR/src"
KBUILD_DIR="$WORK_DIR/build/linux"
# shellcheck source=../../pins.env
. "$REPO_DIR/pins.env"
# shellcheck source=common.sh
. "$REPO_DIR/scripts/build/common.sh"

log() { printf '\n==> %s\n' "$*"; }
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

[ "$(uname -s)" = "Linux" ] || die "this script builds on Linux only"
mkdir -p "$WORK_DIR" "$SRC_DIR" "$OUT_DIR"

# Refuse a case-insensitive work dir: the kernel tree has names differing by case.
touch "$WORK_DIR/.CaseTest" && [ ! -e "$WORK_DIR/.casetest" ] \
  || die "$WORK_DIR is case-insensitive; pick a native Linux path"
rm -f "$WORK_DIR/.CaseTest"

# Check out exactly one commit of a repo, shallow.
fetch_at() { # <name> <repo> <commit> [recursive]
  local dir="$SRC_DIR/$1" repo="$2" commit="$3" recursive="${4:-}"
  if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" = "$commit" ]; then
    echo "$1 already at $commit"
    return
  fi
  mkdir -p "$dir"
  git -C "$dir" init -q
  git -C "$dir" remote remove origin 2>/dev/null || true
  git -C "$dir" remote add origin "$repo"
  # Retried: a large fetch now and then arrives damaged or is cut off.
  local try
  for try in 1 2 3; do
    git -C "$dir" fetch -q --depth 1 origin "$commit" && break
    [ "$try" = 3 ] && die "cannot fetch $commit from $repo"
    echo "fetch failed, retrying ($try/3)"
    sleep $(( try * 5 ))
  done
  git -C "$dir" checkout -q --detach FETCH_HEAD
  if [ -n "$recursive" ]; then
    git -C "$dir" submodule update -q --init --recursive --depth 1
  fi
  echo "$1 checked out at $commit"
}

# rustup installs into ~/.cargo/bin, which a root or non-login shell often
# does not have on PATH.
[ -d "$HOME/.cargo/bin" ] && PATH="$HOME/.cargo/bin:$PATH"

RUST_TARGET="aarch64-unknown-none-softfloat"   # m1n1's Rust part
CARGO_MIN="1.78"                               # first cargo that reads Cargo.lock v4

# True when cargo is new enough and the bare-metal target is installed.
rust_ok() {
  local v
  v="$(cargo --version 2>/dev/null | awk '{print $2}')" || return 1
  [ -n "$v" ] || return 1
  [ "$(printf '%s\n%s\n' "$CARGO_MIN" "$v" | sort -V | head -n1)" = "$CARGO_MIN" ] || return 1
  [ -d "$(rustc --print sysroot 2>/dev/null)/lib/rustlib/$RUST_TARGET" ]
}

if [ "$STEP_DEPS" = 1 ]; then
  log "Installing build dependencies"
  export DEBIAN_FRONTEND=noninteractive
  apt-get update
  apt-get install -y --no-install-recommends \
    build-essential git curl ca-certificates unzip bc bison flex cpio lz4 \
    libssl-dev libelf-dev libncurses-dev device-tree-compiler \
    gcc-aarch64-linux-gnu python3 kmod
  install_llvm18
  # Rust comes from rustup, not apt: the distribution's cargo is too old for
  # m1n1's lock file (Ubuntu 22.04 ships 1.75) and has no bare-metal target.
  if ! rust_ok; then
    if ! command -v rustup >/dev/null 2>&1; then
      curl --proto '=https' --tlsv1.2 -fsSL https://sh.rustup.rs \
        | sh -s -- -y --profile minimal --default-toolchain stable
      PATH="$HOME/.cargo/bin:$PATH"
    fi
    rustup toolchain install stable --profile minimal
    rustup default stable
    rustup target add "$RUST_TARGET"
  fi
fi

# Fail now with the full list of what is missing, not halfway into a build.
want git "apt: git"
want curl "apt: curl"
want unzip "apt: unzip"
want make "apt: build-essential"
want gcc "apt: build-essential"
if [ "$STEP_M1N1" = 1 ]; then
  [ "$(uname -m)" = aarch64 ] || want aarch64-linux-gnu-gcc "apt: gcc-aarch64-linux-gnu"
  rust_ok || missing="$missing\n  cargo >= $CARGO_MIN with target $RUST_TARGET  (rustup, not apt's cargo)"
fi
if [ "$STEP_KERNEL" = 1 ]; then
  want_llvm
  want bc "apt: bc"
  want bison "apt: bison"
  want flex "apt: flex"
  want python3 "apt: python3"
  want_file /usr/include/openssl/ssl.h "openssl headers  (apt: libssl-dev)"
  want_file /usr/include/libelf.h "libelf headers  (apt: libelf-dev)"
fi
if [ "$STEP_PAYLOAD" = 1 ]; then
  want cpio "apt: cpio"
fi
report_missing

if [ "$STEP_FETCH" = 1 ]; then
  log "Fetching sources at pinned commits"
  fetch_at docs  "$DOCS_REPO"  "$DOCS_COMMIT"
  fetch_at m1n1  "$M1N1_REPO"  "$M1N1_COMMIT" recursive
  fetch_at linux "$LINUX_REPO" "$LINUX_COMMIT"
fi

if [ "$STEP_M1N1" = 1 ]; then
  log "Building m1n1"
  # CHAINLOADING=1 is what the Hoolock pongoOS guide asks for.
  make -C "$SRC_DIR/m1n1" -j"$JOBS" CHAINLOADING=1
  cp "$SRC_DIR/m1n1/build/m1n1.bin" "$OUT_DIR/m1n1.bin"
fi

if [ "$STEP_KERNEL" = 1 ]; then
  log "Configuring kernel"
  mkdir -p "$KBUILD_DIR"
  # LLVM=<dir>/ makes the kernel use exactly this toolchain, whatever "clang"
  # on PATH happens to be.
  kmake() { make -C "$SRC_DIR/linux" O="$KBUILD_DIR" LLVM="$LLVM_PATH/bin/" ARCH=arm64 "$@"; }
  # Upstream example config + our fragment. Written to a temp file first and
  # only swapped in when it differs, so an unchanged config does not trigger a
  # full rebuild.
  ( cd "$SRC_DIR/linux" && KCONFIG_CONFIG="$KBUILD_DIR/.config.new" \
      ARCH=arm64 LLVM="$LLVM_PATH/bin/" scripts/kconfig/merge_config.sh -m -O "$KBUILD_DIR" \
      "$SRC_DIR/docs/config_16k" "$REPO_DIR/kernel/$BOARD.config" >/dev/null )
  kmake -s KCONFIG_CONFIG="$KBUILD_DIR/.config.new" olddefconfig
  if cmp -s "$KBUILD_DIR/.config.new" "$KBUILD_DIR/.config"; then
    rm -f "$KBUILD_DIR/.config.new" "$KBUILD_DIR/.config.new.old"
    echo "kernel config unchanged"
  else
    mv "$KBUILD_DIR/.config.new" "$KBUILD_DIR/.config"
    rm -f "$KBUILD_DIR/.config.new.old"
  fi
  grep -q '^CONFIG_ARM64_16K_PAGES=y' "$KBUILD_DIR/.config" \
    || die "kernel config is not 16K pages; A11 needs 16K"

  log "Building kernel (Image.gz + dtbs)"
  kmake -j"$JOBS" Image.gz dtbs
  cp "$KBUILD_DIR/arch/arm64/boot/Image.gz" "$OUT_DIR/Image.gz"
  mkdir -p "$OUT_DIR/dtbs"
  # shellcheck disable=SC2086
  cp "$KBUILD_DIR"/arch/arm64/boot/dts/apple/$DTB_GLOB "$OUT_DIR/dtbs/"
  cp "$KBUILD_DIR/.config" "$OUT_DIR/kernel.config"
  [ -f "$OUT_DIR/dtbs/t8015-$BOARD.dtb" ] || die "no device tree for $BOARD"
fi

if [ "$STEP_INITRAMFS" = 1 ]; then
  log "Fetching test ramdisk and pongoOS binary"
  if [ ! -f "$OUT_DIR/initramfs.gz" ]; then
    curl -fsSL -o "$WORK_DIR/initramfs.gz.zip" "$INITRAMFS_URL"
    unzip -o -q "$WORK_DIR/initramfs.gz.zip" initramfs.gz -d "$OUT_DIR"
  fi
  got="$(sha256sum "$OUT_DIR/initramfs.gz" | cut -d' ' -f1)"
  [ "$got" = "$INITRAMFS_SHA256" ] \
    || echo "WARNING: initramfs.gz hash $got differs from pin (nightly artifact moved)"
  cp "$SRC_DIR/docs/binaries/Pongo.bin" "$OUT_DIR/Pongo.bin"
  got="$(sha256sum "$OUT_DIR/Pongo.bin" | cut -d' ' -f1)"
  [ "$got" = "$PONGO_SHA256" ] || die "Pongo.bin hash $got does not match pin"
fi

if [ "$STEP_PAYLOAD" = 1 ]; then
  log "Assembling payload"
  # m1n1 scans what follows its own image: "name=value\n" variables, device
  # trees (FDT magic), a gzip'd kernel, then a gzip'd initramfs. It reads the
  # board name from Apple's device tree and uses the FDT whose root compatible
  # is "apple,<board>".
  payload="$OUT_DIR/m1n1-linux-$BOARD.bin"

  # Our additions go into a second cpio archive appended to upstream's
  # ramdisk; the kernel unpacks concatenated archives in order, so upstream's
  # stays untouched and ours only adds files:
  # - the GPU bring-up tools (tools/regread: regread, gfx-power, gpu-probe;
  #   docs/GPU.md)
  #   in /usr/bin, always;
  # - optional local firmware: anything under firmware/ (except its README)
  #   in /lib/firmware.
  initramfs="$OUT_DIR/initramfs.gz"
  rm -f "$OUT_DIR/initramfs-fw.gz"
  fw_files="$(cd "$REPO_DIR/firmware" 2>/dev/null && find . -type f ! -name README.md | sort)"
  stage="$(mktemp -d)"
  mkdir -p "$stage/usr/bin" "$stage/lib/firmware"
  # Freestanding static aarch64 binaries: no libc, so no sysroot needed.
  # -static already links a non-PIE executable; -Werror is for code
  # warnings, not for driver flags clang finds redundant.
  for tool in regread gfx-power; do
    "$LLVM_PATH/bin/clang" --target=aarch64-linux-gnu -ffreestanding -nostdlib -static \
      -fno-stack-protector -fno-pie -O2 -Wall -Werror -Wno-unused-command-line-argument \
      --ld-path="$LLVM_PATH/bin/ld.lld" \
      -o "$stage/usr/bin/$tool" "$REPO_DIR/tools/regread/$tool.c"
  done
  cp "$REPO_DIR/tools/regread/gpu-probe" "$stage/usr/bin/gpu-probe"
  if [ -n "$fw_files" ]; then
    ( cd "$REPO_DIR/firmware" && printf '%s\n' "$fw_files" | cpio -pdm --quiet "$stage/lib/firmware" )
  fi
  find "$stage" -type d -exec chmod 755 {} +
  find "$stage" -type f -exec chmod 644 {} +
  chmod 755 "$stage/usr/bin/regread" "$stage/usr/bin/gfx-power" "$stage/usr/bin/gpu-probe"
  ( cd "$stage" && find . -mindepth 1 | sort | cpio -o -H newc -R 0:0 --quiet ) > "$stage.cpio"
  { gzip -dc "$OUT_DIR/initramfs.gz"; cat "$stage.cpio"; } | gzip -9 > "$OUT_DIR/initramfs-fw.gz"
  rm -rf "$stage" "$stage.cpio"
  initramfs="$OUT_DIR/initramfs-fw.gz"
  echo "ramdisk includes regread, gfx-power, gpu-probe"
  [ -n "$fw_files" ] && { echo "ramdisk includes local firmware:"; printf '  %s\n' $fw_files; }

  assemble() { # <initramfs> <output>
    {
      cat "$OUT_DIR/m1n1.bin"
      printf 'chosen.bootargs=%s\n' "$BOOTARGS"
      cat "$OUT_DIR"/dtbs/*.dtb
      cat "$OUT_DIR/Image.gz"
      cat "$1"
    } > "$2"
  }
  assemble "$initramfs" "$payload"
  # With local firmware present, also keep a payload without it as a fallback
  # (boot.sh MODE="linux-nofw").
  nofw="$OUT_DIR/m1n1-linux-$BOARD-nofw.bin"
  rm -f "$nofw"
  [ -n "$fw_files" ] && assemble "$OUT_DIR/initramfs.gz" "$nofw"
  printf '%s\n' "$BOOTARGS" > "$OUT_DIR/bootargs.txt"

  ( cd "$OUT_DIR" && sha256sum Pongo.bin m1n1.bin Image.gz initramfs.gz \
      dtbs/*.dtb m1n1-linux-"$BOARD"*.bin > SHA256SUMS )
  log "Done"
  ls -l "$OUT_DIR"
fi
