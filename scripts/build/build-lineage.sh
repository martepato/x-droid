#!/usr/bin/env bash
# Builds LineageOS for the iPhone X (A1901 / D221AP) from the LineageOS
# "snowcastle" device tree plus the patches in this repo:
#
#   LineageOS platform (repo sync)            -> $ANDROID_DIR
#   device/apple/snowcastle @ pinned commit   + android/patches/
#   kernel/apple/HoolockLinux @ ANDROID_LINUX_COMMIT + kernel/android-patches/
#   kernel/apple/HoolockLinux-modules: linux-apfs-rw, kernel/powervr-t8015
#   external/mesa @ MESA_COMMIT + mesa/patches/ (GPU_STACK=xdroid)
#   out/m1n1.bin from build-bootchain.sh      -> bootable payloads in out/android/
#
# Runs on Linux x86_64 only (Ubuntu 22.04/24.04). Needs about 300 GB of free
# disk and 32 GB of RAM; the first run takes several hours. Run
# scripts/build/build-bootchain.sh first: this script reuses its m1n1.bin.
#
# See docs/ANDROID-BUILD.md.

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
ANDROID_DIR="${ANDROID_DIR:-$HOME/android/lineage}"   # platform source and build output
CACHE_DIR="${CACHE_DIR:-$HOME/iphone-droid-work/android-cache}"   # tool downloads
JOBS="${JOBS:-$(nproc)}"
SYNC_JOBS="${SYNC_JOBS:-8}"
SYNC_DEPTH="${SYNC_DEPTH:-1}"        # 1 = shallow clones (saves ~100 GB); 0 = full history

VARIANT="${VARIANT:-userdebug}"
# "apfs": system/vendor images sit as files in an APFS volume, userdata lives
# in RAM, iOS stays intact. "normal": real partitions (phase 6).
PARTITION_SCHEME="${PARTITION_SCHEME:-apfs}"
# With the apfs scheme: where /data lives. "tmpfs" (RAM, snowcastle's
# default) or "apfs_extents": an ext4 image in its own APFS volume, mapped
# through dm-linear by generic_init (mainline/generic patch 0002), with tmpfs
# as the fallback; docs/STORAGE.md. Only the payload's command line differs,
# so scripts/host/payload-test.sh --set-bootarg can switch a built payload.
USERDATA="${USERDATA:-tmpfs}"
# The kernel is built with LLVM 18 from LLVM_PATH (scripts/build/common.sh),
# the toolchain this kernel and config were test-compiled with, instead of
# the clang that ships with the platform source.
# Appended to the kernel command line of the D221 payloads. The last console=
# becomes /dev/console, which puts Android's root console on the DCSD cable.
EXTRA_BOOTARGS="${EXTRA_BOOTARGS-earlycon console=ttySAC0,115200 loglevel=7}"

STEP_DEPS="${STEP_DEPS:-0}"       # 1 = apt-get install build dependencies (needs root)
# Each step can be switched from the environment, e.g.
#   STEP_SYNC=0 scripts/build/build-lineage.sh
# rebuilds without touching the network for the platform source.
STEP_SYNC="${STEP_SYNC:-1}"       # repo init + repo sync
STEP_PATCH="${STEP_PATCH:-1}"     # apply android/patches/ to platform projects
STEP_KERNEL="${STEP_KERNEL:-1}"   # kernel source + Android patches + APFS and GPU modules
STEP_TOOLS="${STEP_TOOLS:-1}"     # firmware tools and m1n1 into the device tree
DISPLAY_STACK="${DISPLAY_STACK:-drm}"  # drm or framebuffer (snowcastle's SNOWCASTLE_DISPLAY)
# angle: ANGLE on SwiftShader (the CPU). xdroid: Mesa's GLES 3.0 on x-droid's
# A11 GPU driver (snowcastle's SNOWCASTLE_GPU, patch 0005; mesa/patches on
# external/mesa; needs DISPLAY_STACK=drm)
GPU_STACK="${GPU_STACK:-angle}"
# The phone's Wi-Fi/Bluetooth module vendor, murata or usi: which NVRAM and
# Bluetooth Patchram go under the names brcmfmac and btbcm load
# (scripts/host/brcm-firmware.py; docs/WIFI.md, open question 1)
export BRCM_MODULE_VENDOR="${BRCM_MODULE_VENDOR:-murata}"
# CPU deep idle (docs/POWER.md): 1 adds the m1n1 variable x-droid.cpuidle=1
# to the payloads, which publishes m1n1's resume table (m1n1 patch 0003);
# with it the kernel's cpuidle-apple powers idle A11 cores down (kernel
# patch 0026). 0 leaves it out: the cores idle in a clock-gated WFI.
CPUIDLE="${CPUIDLE:-1}"
STEP_BUILD="${STEP_BUILD:-1}"     # breakfast + m snow
STEP_COLLECT="${STEP_COLLECT:-1}" # copy results to out/android/, assemble payloads
FORCE="${FORCE:-0}"               # 1 = continue despite too little disk or RAM

BOARD="d221"
MIN_DISK_GB=300
MIN_RAM_GB=30
# ----------------------------------------------------------------------------

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="$REPO_DIR/out"
DEVICE_DIR="$ANDROID_DIR/device/apple/snowcastle"
KERNEL_DIR="$ANDROID_DIR/kernel/apple/HoolockLinux"
PRODUCT_OUT="$ANDROID_DIR/out/target/product/snowcastle"
# shellcheck source=../../pins.env
. "$REPO_DIR/pins.env"
# shellcheck source=common.sh
. "$REPO_DIR/scripts/build/common.sh"

log()  { printf '\n==> %s\n' "$*"; }
die()  { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
need() { [ "$FORCE" = 1 ] && { echo "WARNING: $* (continuing, FORCE=1)"; return; }; die "$* (FORCE=1 overrides)"; }

[ "$(uname -s)" = "Linux" ] || die "this script builds on Linux only"
[ "$(uname -m)" = "x86_64" ] || die "the Android build tools only run on x86_64"
case "$PARTITION_SCHEME" in apfs|normal) ;; *) die "PARTITION_SCHEME must be apfs or normal" ;; esac
case "$USERDATA" in tmpfs|apfs_extents) ;; *) die "USERDATA must be tmpfs or apfs_extents" ;; esac
case "$GPU_STACK" in angle|xdroid) ;; *) die "GPU_STACK must be angle or xdroid" ;; esac
[ "$GPU_STACK" = angle ] || [ "$DISPLAY_STACK" = drm ] \
  || die "GPU_STACK=xdroid needs DISPLAY_STACK=drm (the GPU renders into its buffers)"
mkdir -p "$ANDROID_DIR" "$CACHE_DIR"

# Check out exactly one commit of a repo, shallow. Leaves a checkout that is
# already at that commit alone.
fetch_at() { # <dir> <repo> <commit> [recursive]
  local dir="$1" repo="$2" commit="$3" recursive="${4:-}"
  if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" = "$commit" ]; then
    echo "$(basename "$dir") already at $commit"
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
  git -C "$dir" checkout -q -f --detach FETCH_HEAD
  if [ -n "$recursive" ]; then
    git -C "$dir" submodule update -q --init --recursive --depth 1
  fi
  echo "$(basename "$dir") checked out at $commit"
}

# A python >= 3.9 that can make a venv, for Mesa (GPU_STACK=xdroid): its meson
# wants that version, and Ubuntu 20.04's python3 is 3.8. Prints nothing if
# there is none.
mesa_host_python() {
  local p
  for p in python3 python3.13 python3.12 python3.11 python3.10 python3.9; do
    if command -v "$p" >/dev/null 2>&1 \
       && "$p" -c 'import sys, venv, ensurepip; sys.exit(sys.version_info < (3, 9))' 2>/dev/null; then
      echo "$p"
      return
    fi
  done
}

# Put a git checkout at <base> plus the patches in <patch dir>. A stamp in
# .git records what was applied, so an unchanged series is left alone (no
# touched files, no needless rebuild) and a changed one is re-applied from
# <base>. Commits made by hand on top are dropped when that happens.
apply_series() { # <git dir> <base commit> <patch dir>
  local dir="$1" base="$2" pdir="$3" want have
  local stamp
  stamp="$(git -C "$dir" rev-parse --absolute-git-dir)/x-droid-series"
  want="$base $(cat "$pdir"/*.patch | sha256sum | cut -d' ' -f1)"
  have="$(cat "$stamp" 2>/dev/null || true)"
  if [ "$have" = "$want $(git -C "$dir" rev-parse HEAD)" ]; then
    echo "${dir#"$ANDROID_DIR"/}: patches already applied"
    return
  fi
  [ -z "$(git -C "$dir" status --porcelain --untracked-files=no)" ] \
    || die "$dir has uncommitted changes; commit or discard them first"
  git -C "$dir" checkout -q --detach "$base"
  git -C "$dir" -c user.name="x-droid build" -c user.email="x-droid@localhost" \
    am -q "$pdir"/*.patch \
    || { git -C "$dir" am --abort; die "patches in $pdir do not apply to $dir at $base"; }
  echo "$want $(git -C "$dir" rev-parse HEAD)" > "$stamp"
  echo "${dir#"$ANDROID_DIR"/}: applied $(ls "$pdir"/*.patch | wc -l) patch(es) on ${base:0:12}"
}

# --- 0. dependencies and machine check ----------------------------------------
if [ "$STEP_DEPS" = 1 ]; then
  log "Installing build dependencies"
  export DEBIAN_FRONTEND=noninteractive
  apt-get update
  # LineageOS build requirements plus LLVM 18 for the kernel.
  apt-get install -y --no-install-recommends \
    bc bison build-essential ca-certificates ccache cpio curl flex g++-multilib \
    gcc-multilib git git-lfs gnupg gperf imagemagick kmod libdw-dev libelf-dev \
    libssl-dev libxml2 libxml2-utils lz4 lzop pkg-config pngcrush \
    protobuf-compiler python3 python3-protobuf python-is-python3 rsync \
    schedtool squashfs-tools unzip xsltproc zip zlib1g-dev
  # Mesa (GPU_STACK=xdroid) wants python >= 3.9; Ubuntu 20.04's python3 is 3.8.
  [ -n "$(mesa_host_python)" ] \
    || apt-get install -y --no-install-recommends python3.9 python3.9-venv
  install_llvm18
fi

# Fail now with the full list of what is missing, not hours into a build.
want git "apt: git"
want curl "apt: curl"
want python3 "apt: python3"
if [ "$STEP_SYNC" = 1 ]; then
  want git-lfs "apt: git-lfs"
  # repo refuses to initialise without a git identity.
  [ -n "$(git config user.email 2>/dev/null)" ] && [ -n "$(git config user.name 2>/dev/null)" ] \
    || missing="$missing\n  git identity  (git config --global user.name ... and user.email ...)"
fi
if [ "$STEP_BUILD" = 1 ]; then
  for t in bc bison flex zip unzip rsync cpio lz4 xsltproc depmod; do
    want "$t" "apt, see STEP_DEPS"
  done
  want_file /usr/include/openssl/ssl.h "openssl headers  (apt: libssl-dev)"
  want_file /usr/include/libelf.h "libelf headers  (apt: libelf-dev)"
  want_llvm
  if [ "$GPU_STACK" = xdroid ]; then
    # Mesa's Android makefile writes /usr/bin/pkg-config into meson's cross
    # file, for the .pc files it generates (cutils, log, ...).
    want_file /usr/bin/pkg-config "/usr/bin/pkg-config, for Mesa  (apt: pkg-config)"
    [ -n "$(mesa_host_python)" ] || [ -x "$CACHE_DIR/mesa-python/bin/python3" ] \
      || missing="$missing\n  python >= 3.9 with venv, for Mesa  (apt on Ubuntu 20.04: python3.9 python3.9-venv)"
  fi
  [ "$STEP_TOOLS" != 1 ] || want_file "$OUT_DIR/m1n1.bin" "out/m1n1.bin  (run scripts/build/build-bootchain.sh first)"
  # the GPU firmware's kernelcache is LZFSE-compressed (scripts/host/ios-files.py)
fi
report_missing

if [ "$STEP_SYNC" = 1 ] || [ "$STEP_BUILD" = 1 ]; then
  # RAM and swap together. The Soong analysis step alone peaks well above
  # 16 GB; with too little memory the kernel kills it and the build log only
  # says "Killed". Swap makes it slow instead of impossible.
  ram_gb=$(( $(awk '/^MemTotal:/ {print $2}' /proc/meminfo) / 1024 / 1024 ))
  swap_gb=$(( $(awk '/^SwapTotal:/ {print $2}' /proc/meminfo) / 1024 / 1024 ))
  [ $(( ram_gb + swap_gb )) -ge "$MIN_RAM_GB" ] \
    || need "this machine has ${ram_gb} GB of RAM and ${swap_gb} GB of swap; the Android build needs about 32 GB in total. Add swap, see docs/ANDROID-BUILD.md"
  # Count what an existing checkout already occupies as available.
  free_gb=$(( $(df -Pk "$ANDROID_DIR" | awk 'NR==2 {print $4}') / 1024 / 1024 ))
  used_gb=$(( $(du -sk "$ANDROID_DIR" 2>/dev/null | cut -f1) / 1024 / 1024 ))
  [ $(( free_gb + used_gb )) -ge "$MIN_DISK_GB" ] \
    || need "$ANDROID_DIR has ${free_gb} GB free (+${used_gb} GB used); source and build output need about ${MIN_DISK_GB} GB"
fi

# --- 1. platform source ---------------------------------------------------------
if [ "$STEP_SYNC" = 1 ]; then
  log "Syncing LineageOS $LINEAGE_BRANCH into $ANDROID_DIR"
  if ! command -v repo >/dev/null 2>&1; then
    mkdir -p "$HOME/bin"
    curl -fsSL -o "$HOME/bin/repo" https://storage.googleapis.com/git-repo-downloads/repo
    chmod +x "$HOME/bin/repo"
    export PATH="$HOME/bin:$PATH"
  fi
  cd "$ANDROID_DIR"
  depth=()
  [ "$SYNC_DEPTH" != 0 ] && depth=(--depth="$SYNC_DEPTH")
  repo init -u "$LINEAGE_MANIFEST" -b "$LINEAGE_BRANCH" --git-lfs --no-clone-bundle "${depth[@]}"

  # The device tree is not part of the default manifest. Pinning it here keeps
  # android/patches/ applicable; `breakfast` later adds the trees it depends
  # on (device/mainline/*, kernel/mainline/configs, ...) at their branch heads.
  mkdir -p .repo/local_manifests
  cat > .repo/local_manifests/x-droid.xml <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<manifest>
  <project path="device/apple/snowcastle" name="$SNOWCASTLE_NAME" remote="github" revision="$SNOWCASTLE_COMMIT" />
</manifest>
EOF
  # Projects carrying our patches sit on a detached HEAD; repo moves those to
  # the manifest revision on sync and the patch step re-applies afterwards.
  repo sync -c -j"$SYNC_JOBS" --no-tags --no-clone-bundle --force-sync
fi
command -v repo >/dev/null 2>&1 || export PATH="$HOME/bin:$PATH"

# --- 2. patches to platform projects ------------------------------------------
# android/patches/<project path>/NNNN-*.patch, any depth, each series on the
# commit the manifest asks for, so patches never stack on old ones. Some
# projects (external/minigbm-upstream, ...) only exist once `breakfast` has
# fetched the device's dependencies: "deferred" skips those that are missing
# (the build step applies them after breakfast), "all" requires every one.
apply_android_patches() { # deferred | all
  local pdir path base
  while IFS= read -r pdir; do
    path="${pdir#"$REPO_DIR"/android/patches/}"
    if [ ! -d "$ANDROID_DIR/$path" ]; then
      [ "$1" = deferred ] || die "android/patches/$path has no project at $ANDROID_DIR/$path"
      echo "$path: not checked out yet, patched after breakfast"
      continue
    fi
    base="$(cd "$ANDROID_DIR" && repo forall "$path" -c 'git rev-parse "$REPO_LREV"')"
    [ -n "$base" ] || die "cannot resolve the manifest revision of $path"
    apply_series "$ANDROID_DIR/$path" "$base" "$pdir"
  done < <(find "$REPO_DIR/android/patches" -name '*.patch' -exec dirname {} \; | sort -u)
}
if [ "$STEP_PATCH" = 1 ]; then
  log "Applying android/patches"
  [ -d "$DEVICE_DIR" ] || die "$DEVICE_DIR is missing; run with STEP_SYNC=1 first"
  apply_android_patches deferred
  # x-droid's Mesa (the A11's gallium driver and compiler) is a series on
  # LineageOS's own external/mesa at MESA_COMMIT, the commit it was made on;
  # a shallow sync may not have it (the branch moves on).
  if [ "$GPU_STACK" = xdroid ]; then
    mesa_dir="$ANDROID_DIR/external/mesa"
    git -C "$mesa_dir" rev-parse -q --verify "$MESA_COMMIT^{commit}" >/dev/null \
      || git -C "$mesa_dir" fetch -q --depth 1 "$MESA_REPO" "$MESA_COMMIT" \
      || die "cannot fetch $MESA_COMMIT into external/mesa"
    apply_series "$mesa_dir" "$MESA_COMMIT" "$REPO_DIR/mesa/patches"
  fi
fi

# --- 3. kernel ------------------------------------------------------------------
if [ "$STEP_KERNEL" = 1 ]; then
  log "Preparing kernel source"
  # OrchardLinux's kernel (ANDROID_LINUX_* in pins.env) plus the patches
  # Android needs.
  # Skip the fetch when the checkout is already this commit plus our patches.
  if [ "$(cut -d' ' -f1 "$KERNEL_DIR/.git/x-droid-series" 2>/dev/null || true)" != "$ANDROID_LINUX_COMMIT" ]; then
    # A different kernel base (or a first run, or a fetch that failed half
    # way). Start from an empty directory instead of fetching into the old
    # repository, and do not reuse objects compiled from the old source.
    if [ -e "$KERNEL_DIR/.git" ] && [ -f "$KERNEL_DIR/.git/x-droid-series" ]; then
      [ -z "$(git -C "$KERNEL_DIR" status --porcelain --untracked-files=no 2>/dev/null)" ] \
        || die "$KERNEL_DIR has uncommitted changes; commit or discard them first"
    fi
    rm -rf "$KERNEL_DIR" "$PRODUCT_OUT/obj/KERNEL_OBJ"
    fetch_at "$KERNEL_DIR" "$ANDROID_LINUX_REPO" "$ANDROID_LINUX_COMMIT"
  fi
  apply_series "$KERNEL_DIR" "$ANDROID_LINUX_COMMIT" "$REPO_DIR/kernel/android-patches"

  # Out-of-tree APFS module. The three substitutions are the ones the
  # snowcastle README asks for; they make its Makefile fit the way the
  # LineageOS kernel build calls external modules.
  apfs="$KERNEL_DIR-modules/linux-apfs-rw"
  fetch_at "$apfs" "$APFS_REPO" "$APFS_COMMIT"
  grep -q 'modules_install:' "$apfs/Makefile" \
    || sed -i 's|KERNEL_DIR|KERNEL_SRC|g;s|make |$(MAKE) |g;s|install:|modules_install:|g' "$apfs/Makefile"

  # The A11 GPU driver, the external module powervr-t8015
  # (kernel/powervr-t8015; snowcastle patch 0004 builds and loads it).
  rm -rf "$KERNEL_DIR-modules/powervr-t8015"
  cp -r "$REPO_DIR/kernel/powervr-t8015" "$KERNEL_DIR-modules/powervr-t8015"
fi

# --- 4. firmware tools and m1n1 -------------------------------------------------
if [ "$STEP_TOOLS" = 1 ]; then
  log "Placing firmware tools and m1n1 into the device tree"
  [ -d "$DEVICE_DIR" ] || die "$DEVICE_DIR is missing; run with STEP_SYNC=1 first"
  # All of these paths are git-ignored by the device tree. The tools are
  # compiled into the Android images and run on the phone at boot, where they
  # extract firmware from the phone's own iOS install. Apart from the touch,
  # GPU, Wi-Fi and Bluetooth firmware below, nothing of Apple's is
  # downloaded or packed here.

  fetch_at "$DEVICE_DIR/utilities/hKernelFWExtractor/hKernelFWExtractor" \
    "$HKFWEXTRACTOR_REPO" "$HKFWEXTRACTOR_COMMIT" recursive

  fetch_at "$CACHE_DIR/HoolockLinux-linux-firmware" "$MAKEZ2FW_REPO" "$MAKEZ2FW_COMMIT"
  rm -rf "$DEVICE_DIR/utilities/makez2fw/makez2fw"
  cp -r "$CACHE_DIR/HoolockLinux-linux-firmware/makez2fw" "$DEVICE_DIR/utilities/makez2fw/makez2fw"

  fetch_at "$CACHE_DIR/projectsandcastle" "$HCDPACK_REPO" "$HCDPACK_COMMIT"
  got="$(sha256sum "$CACHE_DIR/projectsandcastle/hcdpack/hcdpack.c" | cut -d' ' -f1)"
  [ "$got" = "$HCDPACK_SHA256" ] || die "hcdpack.c hash $got does not match pin"
  cp "$CACHE_DIR/projectsandcastle/hcdpack/hcdpack.c" "$DEVICE_DIR/utilities/hcdpack/hcdpack.c"

  # The exceptions, all from the IPSW that Orchard's recipe pins (iOS
  # 16.7.16) and put into snowcastle's prebuilts/firmware/ (git-ignored),
  # which goes into the vendor image and the boot ramdisk as
  # /vendor/firmware/ (patch 0006 adds that to the firmware search list).
  # The images then contain Apple's code: never publish them.
  # - The touch firmware is not in any kernelcache (docs/TOUCH.md). It used
  #   to live only in the preboot folder on the phone, and touch went
  #   whenever that folder was lost.
  # - The GPU firmware is, but x-droid's driver is built against 16.7.16's,
  #   and the phone's own iOS (16.1.1 on ours) carries another version.
  ls "$REPO_DIR"/firmware/apple/d221-touch-*.bin >/dev/null 2>&1 \
    || python3 "$REPO_DIR/scripts/host/touch-firmware.py" \
    || die "touch firmware: scripts/host/touch-firmware.py failed"
  rm -rf "$DEVICE_DIR/prebuilts/firmware"
  mkdir -p "$DEVICE_DIR/prebuilts/firmware/apple"
  cp "$REPO_DIR"/firmware/apple/d221-touch-*.bin "$DEVICE_DIR/prebuilts/firmware/apple/"
  gpu_fw="$REPO_DIR/firmware/apple/gfx-t8015.bin"
  if [ "$(sha256sum "$gpu_fw" 2>/dev/null | cut -d' ' -f1)" != "$GPU_FIRMWARE_SHA256" ]; then
    # The kernelcache is LZFSE-compressed: on Linux ios-files.py runs the
    # lzfse tool, which Ubuntu 20.04 does not package. Built from source
    # (plain C, make) into the cache when the host has none.
    if [ "$(uname)" != Darwin ] && ! command -v lzfse >/dev/null 2>&1; then
      fetch_at "$CACHE_DIR/lzfse" "$LZFSE_REPO" "$LZFSE_COMMIT"
      make -C "$CACHE_DIR/lzfse" -j"$(nproc)" >/dev/null || die "lzfse did not build"
      export PATH="$CACHE_DIR/lzfse/build/bin:$PATH"
    fi
    python3 "$REPO_DIR/scripts/host/ios-files.py" \
      && python3 "$REPO_DIR/scripts/host/gpu-firmware.py" \
      || die "GPU firmware: scripts/host/ios-files.py or gpu-firmware.py failed"
  fi
  got="$(sha256sum "$gpu_fw" | cut -d' ' -f1)"
  [ "$got" = "$GPU_FIRMWARE_SHA256" ] || die "GPU firmware hash $got does not match pin"
  cp "$gpu_fw" "$DEVICE_DIR/prebuilts/firmware/apple/gfx-t8015.bin"
  # - The BCM4357B1's Wi-Fi firmware, CLM/TxCap blobs and NVRAMs (from the
  #   AppleBCMWLAN DriverKit extension) and its Bluetooth Patchram (from
  #   /usr/sbin/BlueTool), read from the IPSW's root filesystem image and
  #   checked against the BRCM_* hashes in pins.env (docs/WIFI.md,
  #   docs/BLUETOOTH.md). The script fetches nothing when firmware/brcm/
  #   already has them. BRCM_MODULE_VENDOR (murata, the default, or usi)
  #   picks the NVRAM and Patchram installed under the names brcmfmac and
  #   btbcm load. They go into the vendor image only (snowcastle 0015):
  #   brcmfmac and hci_uart load from vendor_dlkm, after /vendor is up.
  python3 "$REPO_DIR/scripts/host/brcm-firmware.py" \
    || die "Wi-Fi/Bluetooth firmware: scripts/host/brcm-firmware.py failed"
  mkdir -p "$DEVICE_DIR/prebuilts/firmware/brcm"
  cp "$REPO_DIR"/firmware/brcm/brcmfmac4357-pcie.apple,herculesk* \
    "$REPO_DIR"/firmware/brcm/BCM.apple,d221*.hcd "$DEVICE_DIR/prebuilts/firmware/brcm/"

  ipsw_tgz="$CACHE_DIR/$(basename "$IPSW_URL")"
  [ -f "$ipsw_tgz" ] || curl -fsSL -o "$ipsw_tgz" "$IPSW_URL"
  got="$(sha256sum "$ipsw_tgz" | cut -d' ' -f1)"
  [ "$got" = "$IPSW_SHA256" ] || die "$(basename "$ipsw_tgz") hash $got does not match pin"
  tar -xzf "$ipsw_tgz" -C "$DEVICE_DIR/prebuilts/ipsw" ipsw
  chmod 755 "$DEVICE_DIR/prebuilts/ipsw/ipsw"

  [ -f "$OUT_DIR/m1n1.bin" ] \
    || die "out/m1n1.bin is missing; run scripts/build/build-bootchain.sh first"
  cp "$OUT_DIR/m1n1.bin" "$DEVICE_DIR/prebuilts/m1n1.bin"
fi

# --- 5. build -------------------------------------------------------------------
if [ "$STEP_BUILD" = 1 ]; then
  log "Building LineageOS (snowcastle, $VARIANT, $PARTITION_SCHEME scheme, $DISPLAY_STACK display, $GPU_STACK GPU)"
  [ -f "$ANDROID_DIR/build/envsetup.sh" ] || die "no platform source in $ANDROID_DIR"
  export TARGET_KERNEL_CLANG_PATH="$LLVM_PATH"
  export SNOWCASTLE_PARTITION_SCHEME="$PARTITION_SCHEME"
  # minigbm + drm_hwcomposer on x-droid's display driver instead of the
  # framebuffer HALs (snowcastle patch 0003).
  export SNOWCASTLE_DISPLAY="$DISPLAY_STACK"
  # Mesa's GLES on x-droid's A11 GPU driver instead of ANGLE (snowcastle
  # patch 0005).
  export SNOWCASTLE_GPU="$GPU_STACK"
  # LineageOS's dtb.img rule (vendor/lineage/build/tasks/kernel.mk) depends
  # only on dtc and its output directory, not on the kernel's device-tree
  # sources: once built, it is never rebuilt when a kernel patch changes a
  # .dts. Removing it makes the build compile the device trees again (about
  # a minute).
  rm -f "$PRODUCT_OUT/dtb.img"
  if [ "$GPU_STACK" = xdroid ]; then
    # Mesa's meson runs its code generators with the first python3 on the
    # PATH Mesa's Android makefile gives it, prebuilts/mesa-build-dep/bin
    # then /usr/bin, and wants >= 3.9 with mako and PyYAML. A venv with
    # those, put first by a python3 in prebuilts/mesa-build-dep/bin (an
    # untracked file there, like the ninja link below).
    venv="$CACHE_DIR/mesa-python"
    if [ "$(cat "$venv/.x-droid-pins" 2>/dev/null)" != "$MESA_PYTHON_PKGS" ]; then
      log "Python modules for Mesa into $venv"
      rm -rf "$venv"
      "$(mesa_host_python)" -m venv "$venv"
      # shellcheck disable=SC2086  # one word per package
      "$venv/bin/python3" -m pip install -q $MESA_PYTHON_PKGS
      echo "$MESA_PYTHON_PKGS" > "$venv/.x-droid-pins"
    fi
    printf '#!/bin/sh\nexec "%s/bin/python3" "$@"\n' "$venv" \
      > "$ANDROID_DIR/prebuilts/mesa-build-dep/bin/python3"
    chmod +x "$ANDROID_DIR/prebuilts/mesa-build-dep/bin/python3"
    # meson also looks for ninja on that PATH, and the build host need not
    # have one: the platform's own (the one that runs this build) goes there.
    [ -x "$ANDROID_DIR/prebuilts/build-tools/linux-x86/bin/ninja" ] \
      || die "no prebuilts/build-tools/linux-x86/bin/ninja in $ANDROID_DIR"
    ln -sf "$ANDROID_DIR/prebuilts/build-tools/linux-x86/bin/ninja" \
      "$ANDROID_DIR/prebuilts/mesa-build-dep/bin/ninja"
  fi
  (
    cd "$ANDROID_DIR"
    # envsetup.sh and the functions it defines are not written for -e/-u.
    set +eu
    # shellcheck disable=SC1091
    source build/envsetup.sh
    # breakfast also fetches the trees listed in lineage.dependencies.
    breakfast snowcastle "$VARIANT" || exit 1
    # The projects breakfast has just fetched (already patched ones are
    # left alone).
    if [ "$STEP_PATCH" = 1 ]; then
      set -eu
      apply_android_patches all
      set +eu
    fi
    m -j"$JOBS" snow || exit 1
  ) || die "the Android build failed"
fi

# --- 6. results -----------------------------------------------------------------
if [ "$STEP_COLLECT" = 1 ]; then
  log "Collecting results into out/android"
  dst="$OUT_DIR/android"
  mkdir -p "$dst"
  images="system.img vendor.img"
  [ "$PARTITION_SCHEME" = apfs ] && images="$images vendor_dlkm.img"
  for f in $images dtb.img kernel ramdisk.img ramdisk-recovery.img \
           m1n1.bin m1n1-vars-boot.txt m1n1-vars-recovery.txt; do
    [ -f "$PRODUCT_OUT/$f" ] || die "$PRODUCT_OUT/$f is missing; did the build finish?"
    cp "$PRODUCT_OUT/$f" "$dst/$f"
  done

  # The board's device trees must carry the nodes our kernel patches add
  # (kernel/android-patches 0007: the display pipe); a stale dtb.img would
  # boot the new kernel without them.
  python3 - "$dst/dtb.img" "apple,$BOARD" "apple,t8015-display-pipe" <<'PY' \
    || die "dtb.img has no $BOARD device tree with the display-pipe node (stale device trees?)"
import struct, sys
d = open(sys.argv[1], "rb").read()
board, node = sys.argv[2].encode(), sys.argv[3].encode()
i = n = ok = 0
while (j := d.find(b"\xd0\x0d\xfe\xed", i)) >= 0:
    blob = d[j:j + struct.unpack(">I", d[j + 4:j + 8])[0]]
    if board in blob:
        n += 1
        ok += node in blob
    i = j + 4
sys.exit(0 if n and ok == n else 1)
PY

  # Same layout as the device tree's make-m1n1-blobs.sh (m1n1, variables,
  # device trees, kernel, ramdisk), with our extra kernel arguments added.
  # m1n1 picks the device tree whose compatible is "apple,$BOARD".
  # androidboot.x_droid_board (ro.boot.x_droid_board) is always added, even
  # when EXTRA_BOOTARGS is overridden: our snowcastle patches key D221-only
  # settings on it (the CPU split and the DRM node in init.snowcastle.rc).
  # So is powervr_t8015.apple_enable=1: the A11 GPU driver (powervr-t8015.ko)
  # starts the GPU only with it.
  # With the DRM display every graphics buffer is a contiguous buffer of the
  # display driver, from the CMA pool (16 MiB by default; one full-screen
  # buffer is 11 MiB): cma=256M. Free CMA memory stays usable for movable
  # pages.
  cma=""
  [ "$DISPLAY_STACK" = drm ] && cma="cma=256M"
  assemble() { # <vars file> <ramdisk> <output>
    {
      cat "$dst/m1n1.bin"
      printf '%s androidboot.x_droid_board=%s powervr_t8015.apple_enable=1 %s %s\n' \
        "$(tr -d '\n' < "$dst/$1")" "$BOARD" "$cma" "$EXTRA_BOOTARGS" \
        | sed "s/  */ /g; s/ *\$//; s/androidboot\.mount_userdata=[^ ]*/androidboot.mount_userdata=$USERDATA/"
      [ "$CPUIDLE" = 1 ] && printf 'x-droid.cpuidle=1\n'
      cat "$dst/dtb.img" "$dst/kernel" "$dst/$2"
    } > "$dst/$3"
  }
  assemble m1n1-vars-boot.txt     ramdisk.img          "m1n1-android-$BOARD.bin"
  assemble m1n1-vars-recovery.txt ramdisk-recovery.img "m1n1-android-recovery-$BOARD.bin"

  ( cd "$dst" && sha256sum $images "m1n1-android-$BOARD.bin" \
      "m1n1-android-recovery-$BOARD.bin" > SHA256SUMS )
  log "Done"
  ls -l "$dst"
  echo
  echo "Boot payload:  out/android/m1n1-android-$BOARD.bin  (scripts/host/boot.sh, MODE=\"android\")"
  echo "For the phone: $images -> /private/preboot/android/  (docs/ANDROID-BUILD.md)"
fi
