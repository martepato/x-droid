# Building LineageOS for the iPhone X (phase 2)

`scripts/build/build-lineage.sh` builds LineageOS 23.2 (Android 16) from the
LineageOS [snowcastle](https://github.com/LineageOS/android_device_apple_snowcastle)
device tree, our kernel pin and the patches in this repo, and turns the result
into a payload that `scripts/host/boot.sh` can send to the phone.

**Status (2026-12-07):** the build runs end to end and its result is what
the phone boots: LineageOS 23.2 to the launcher, on the DRM display stack,
with touch, brightness, Wi-Fi, thermal protection and CPU deep idle. Built
with `GPU_STACK=xdroid` Android renders with OpenGL ES 3.0 on the A11's GPU
(`docs/MESA-G10.md`, `docs/ANDROID-GPU.md`); built with
`USERDATA=apfs_extents` `/data` survives a reboot (`docs/STORAGE.md`).
For Bluetooth the kernel side comes up at boot and nothing is tested from
Android. No audio, camera or cellular. The first boot to the lock screen
was on 2026-11-15, rendered on the CPU. The table below lists every change the build makes; the dated
paragraphs under [What is verified](#what-is-verified) are the record of
how it got here, and [Known gaps](#known-gaps-2026-12-07) is today's list.

## How D221 fits into snowcastle

snowcastle is one generic build target for every Apple device the Hoolock
kernel supports, not one target per phone. The build contains all Apple device
trees; at boot m1n1 reads the board name from Apple's device tree and picks
`apple,d221`. So "adding D221" does not mean a new lunch target. It means
fixing the places where the generic target does not cover this phone or this
kernel version:

| Change | Where | Why |
| --- | --- | --- |
| Handle `D22`/`D221` in `generate_firmware` | `android/patches/device/apple/snowcastle` | The boot-time firmware script exits with "not supported" for any board it does not list. With the entry, it extracts the PMP firmware (`apple/pmp-t8015.bin`, the file missing in phase 1) from the phone's own kernelcache. |
| Fix the `hKernelFWExtractor` argument order | same patch | The tool takes the output directory first since May 2026; snowcastle still passes it last, which extracts nothing. Affects every device, worth reporting upstream. |
| `RTC_DRV_APPLE_PMIC`, `BACKLIGHT_APPLE_PMIC`, `NVMEM_SIMPLE_MFD` | same patch (`configs/kernel/hoolock-7.2.config`) | Hoolock 7.2 renamed these drivers; snowcastle's config still uses the old names, so the PMIC RTC silently drops out. On A11 that also loses the SPMI PMIC glue driver and the PMIC nvmem driver. |
| Android kernel patches (26 today) | `kernel/android-patches` | The first six: four required by snowcastle (the upstream copy of one no longer applies to 7.2; ours is rebased), two of ours for Orchard's 7.3 tree: one stops the kernel from moving init's property thread into nullfs (boot hung at `wait_for_coldboot_done`), one stops the touch driver from stalling first-stage init. The later ones add the display and GPU glue, Wi-Fi, Bluetooth, thermal zones, suspend and CPU deep idle; the README there has one row per patch. |
| Connectivity: log instead of abort | `android/patches/packages/modules/Connectivity` | snowcastle asks for LineageOS change 494663 on kernels 7.2 and later. That change was abandoned on Gerrit, so it is kept here. |
| boringssl visibility, four `system/core` changes | `android/patches/external/boringssl`, `android/patches/system/core` | The patch list of `device/mainline/generic`, which snowcastle builds on. Without the boringssl one the build stops in Soong (`libcrypto_static ... not visible`); the others are runtime fixes, one of them for zram on kernels 6.15+. All abandoned on Gerrit, so kept here. See `android/patches/README.md`. |
| Framebuffer copy, row by row | `android/patches/hardware/libhardware` | The stock gralloc rounds buffer widths up to an even number while its framebuffer code copies as if they matched the panel. The iPhone X is 1125 px wide, so each row landed one pixel further along: a diagonally skewed picture on the first boot. |
| A11 display driver | `kernel/android-patches/0007`, `CONFIG_DRM_APPLE_H10P` in `x-droid.config` (snowcastle patch 0001) | x-droid's KMS driver for the display pipe (`docs/GPU-DRIVER.md` K3d) replaces simpledrm. Android's framebuffer path keeps working on its `/dev/fb0`, now the full panel (1125x2436, simpledrm had m1n1's 2346-row window below the notch); page flips at 60 Hz and 10-bit scanout are there for the DRM composer stack later. |
| DRM display stack | `android/patches/device/apple/snowcastle` (0003), `DISPLAY_STACK` in the build script (default `drm`) | `SNOWCASTLE_DISPLAY=drm` replaces the framebuffer HALs with minigbm and drm_hwcomposer on the display driver: tear-free 60 Hz flips with events, 10-bit capable, and the pipe turned off while the screen is off. On D221 `init.snowcastle.rc` points both at `/dev/dri/card1`; SurfaceFlinger's client target on a physical display is always RGBA_8888 (hardcoded), which the driver scans out as ABGR8888 (phase-1 patch 0029). Every graphics buffer is then a contiguous, cached buffer of the display driver, so the payload adds `cma=256M` (the default pool is 16 MiB). `DISPLAY_STACK=framebuffer` builds the old path. minigbm-upstream patch 0001: the allocator (and every mapper user) opens the card node first and the kernel makes the first opener DRM master; drm_hwcomposer, which opens it only when SurfaceFlinger connects, then logs `DRM/KMS master access required` and runs headless (SurfaceFlinger: `Invalid present fence` every frame, the screen keeps the console). minigbm now drops master right after opening. |
| A11 GPU driver | `kernel/powervr-t8015` (copied next to `linux-apfs-rw`), `kernel/android-patches/0008`, `android/patches/device/apple/snowcastle` (0004), `powervr_t8015.apple_enable=1` added by the build script | The GPU driver as the external module `powervr-t8015`, loaded from `modules.load.normal` at early-boot; its firmware (iOS 16.7.16's, the one the driver is built against, not the phone's own) comes with the images like the touch firmware. `CONFIG_DRM_POWERVR=y` brings in the DRM helpers it needs. `docs/ANDROID-GPU.md` stage 2. |
| GLES on the GPU | `android/patches/device/apple/snowcastle` (0005, 0017), `GPU_STACK` in the build script (default `angle`) | `GPU_STACK=xdroid` (`SNOWCASTLE_GPU`) replaces ANGLE on SwiftShader with Mesa's GLES on x-droid's gallium driver: the build script applies `mesa/patches` to `external/mesa` at `MESA_COMMIT`, and snowcastle sets `BOARD_MESA3D_GALLIUM_DRIVERS := xdroid`, `ro.opengles.version`, and RenderEngine and HWUI on GL (SwiftShader's Vulkan stays for apps). 0005 offered OpenGL ES 2.0 (`ro.opengles.version=131072`); since 0017 (2026-11-28) it is OpenGL ES 3.0 (196608). Needs the DRM display. On the build host Mesa's meson needs `/usr/bin/pkg-config` (its Android makefile names it in the cross file) and a python ≥ 3.9 with mako and PyYAML; Ubuntu 20.04's python3 is 3.8, so the build makes a venv (`MESA_PYTHON_PKGS`, from `python3.9` and `python3.9-venv` there) and puts it first through a `python3` in `prebuilts/mesa-build-dep/bin`; meson's `ninja` is linked there from `prebuilts/build-tools` (the host need not have one). `docs/ANDROID-GPU.md` stage 3. |
| CPU deep idle | m1n1 patches 0002-0003, `kernel/android-patches/0026`, `android/patches/device/apple/snowcastle` (0020), `CPUIDLE` in the build script (default `1`) | The payloads carry the m1n1 variable `x-droid.cpuidle=1`: m1n1 publishes a resume table, and `cpuidle-apple` (`CONFIG_CPU_IDLE`, `CONFIG_ARM_APPLE_CPUIDLE`) powers idle A11 cores down and resumes them through it (booted from the build 2026-11-29). `CPUIDLE=0` leaves the variable out; the driver then does not register and the cores idle in WFI. `docs/POWER.md` |
| Thermal protection | `android/patches/device/apple/snowcastle` (0016, 0018), `kernel/android-patches` (thermal zones, the A11's die sensors) | Thermal zones on the battery, SoC and die sensors throttle the CPU clusters and the GPU, and Android gets a thermal HAL configuration. Before, a sustained GPU test heated the battery to 54 C and the phone reset. `docs/POWER.md` |
| Standby | `android/patches/device/apple/snowcastle` (0019), `kernel/android-patches/0025` | The example audio HAL without a sound card no longer holds a wakelock for ever, a wake alarm for suspend-to-idle, and Android's autosuspend on request (off by default). `docs/POWER.md` |
| Persistent userdata | `android/patches/device/mainline/generic` (0002), `USERDATA` in the build script (default `tmpfs`) | `USERDATA=apfs_extents` puts `androidboot.mount_userdata=apfs_extents` on the command line: `/data` is an ext4 image in its own APFS volume, mapped through dm-linear, with tmpfs as the fallback. Works on the phone and in the build (2026-11-29). `docs/STORAGE.md` |
| Touch and GPU firmware in the images | `android/patches/device/apple/snowcastle` (0006), the build script's TOOLS step (`scripts/host/touch-firmware.py`; `ios-files.py` and `gpu-firmware.py`, checked against `GPU_FIRMWARE_SHA256`; on Linux these need the `lzfse` tool; without one, as on Ubuntu 20.04, the build compiles it from source at `LZFSE_COMMIT`) | The touch firmware comes from Apple's IPSW, not the kernelcache, so `generate_firmware` cannot make it; the GPU firmware has to be iOS 16.7.16's, while the phone runs 16.1.1. It used to live only in the preboot `android/firmware` folder and was lost with it twice. The build now puts it into snowcastle's `prebuilts/firmware/` (into `vendor.img` and the boot ramdisk as `/vendor/firmware/`), and 0006 adds that to the firmware search list. Images built this way contain Apple's code: never publish them. `docs/TOUCH.md`. |
| Wi-Fi and Bluetooth firmware in the images | the build script's TOOLS step (`scripts/host/brcm-firmware.py`, checked against the `BRCM_*` hashes in `pins.env`; `BRCM_MODULE_VENDOR=murata` or `usi`), `android/patches/device/apple/snowcastle` (0015), `kernel/android-patches/0011`-`0015` | The BCM4357B1's Wi-Fi firmware, CLM/TxCap blobs and NVRAMs (iOS's AppleBCMWLAN DriverKit extension) and its Bluetooth Patchram (embedded in `/usr/sbin/BlueTool`), read from the same IPSW's root filesystem image with Orchard's range reader, go into `prebuilts/firmware/brcm/` and so into the vendor image as `/vendor/firmware/brcm/`; 0015 keeps them out of the boot and recovery ramdisks. As with touch and GPU, images built this way contain Apple's code: never publish them. Wi-Fi works on the phone with these files (`docs/WIFI.md`); for Bluetooth the kernel loads its file at boot, and nothing is tested from Android (`docs/BLUETOOTH.md`). |
| `generate_firmware` finds its toybox | `android/patches/device/apple/snowcastle` (0007) | The script runs from first-stage init with `PATH=/vendor/bin:/vendor/xbin` and calls `toybox_vendor_bootstrap`, which LineageOS 23 installs in `/vendor/bin/bootstrap/`: every call failed and nothing was extracted. The bootstrap directory now comes first. |
| The iPhone X's notch and corners | `android/patches/device/apple/snowcastle` (0009, 0012, 0014) | Android took the panel for a plain rectangle: a 70 px status bar under the 90 px sensor housing, its items high, the clock inside the rounded corner, content (Settings' search bar) right at the housing. Two static overlays, enabled only when `ro.boot.x_droid_board` is `d221`: the housing as the display cutout (627 x 90 px, 209 x 30 points), a 132 px status bar (iOS's 44 points), 117 px corners, and SystemUI padding that keeps the clock clear of the corner. On the phone (2026-11-26) both overlays came up on D221: the clock clears the corner, content starts 20 px below the housing. The status bar came out 90 px, the housing's depth (SystemUI takes the larger of `status_bar_height_default` and the cutout), with its items at 43 px against 64 px in the notification shade and on the lock screen; 0012 moves them to 64 px (`status_bar_padding_top`), keeps the lock screen's header at 132 px and gives the older height resources their real values. On the phone (0012, evening of 2026-11-26) the items were too low at 64 px, and the notification shade's quick settings touched the housing: the shade's header is as tall as `status_bar_height_portrait`, which 0012 had lowered to 90 px (the header's clock went from 64 to 45 px, the tiles from 132 to 90). 0014 puts it back to 132 px and the items at 55 px on the home screen, in apps and on the lock screen (padding 20 px, lock screen header 90 px). Confirmed on the phone (2026-11-26): status bar right on the home screen, in apps and on the lock screen, quick settings well spaced below the housing. Left open: in the shade the status bar items still sit lower (centred in the 132 px header, about 64 px) than elsewhere (55 px), so they jump when the shade opens; the shade header's own clock and icons would need moving up without shrinking the header. Deferred: UI polish is not the focus. |
| Brightness slider | `android/patches/device/apple/snowcastle` (0010) | The backlight stayed at iBoot's 740 of 2047 whatever the slider said: LineageOS's lights HAL runs as `system`, and its rc hands only well-known backlight names to that user. snowcastle's rc now hands it `218400000.backlight`; in the build, the backlight is `system`'s from boot. |
| Brightness slider's low end | `android/patches/device/apple/snowcastle` (0011, 0013, 0014) | With the backlight working, the slider's lowest 30 % changed nothing visible: Android's perceptual slider put it at the bottom of the OLED panel's 0-2047, where the panel shows no difference. Stepping the backlight on the phone, by eye, showed its first visible step at 152 (0011's guess of 64 still left a third dead). 0013 set the minimum to 0.0745 (152), and on the phone the lowest third was still dead: in Android 16 the slider always spans brightness 0.0-1.0 (the display service takes PowerManager's range), and `config_screenBrightnessSettingMinimumFloat` only clamps the brightness-to-backlight table. With no table, brightness went to the panel 1:1 (the slider at its low end wrote 48 of 2047). 0014 adds a two-point table (`config_screenBrightnessBacklight` 1-255, rough nits): slider 0.0 is the minimum 0.071 (152) and 1.0 is 2047, linear; dimmed before the timeout is 0.0 (152). Dimming used to subtract 0.04 below the minimum and could go dark. On the phone (2026-11-26): brightness 0.0 / 0.05 / 0.1 / 0.3 / 1.0 give 152 / 248 / 345 / 722 / 2047, and the slider responds from its lowest end. |
| Serial console arguments | `EXTRA_BOOTARGS` in the build script | Puts kernel log and Android's root console on the DCSD cable, as in phase 1. |
| Foreground on the performance cores | `android/patches/device/apple/snowcastle` (0002), `androidboot.x_droid_board` added by the build script | snowcastle puts every cpuset on CPUs 0-3. On the A11 those are the four efficiency cores, so SurfaceFlinger and the foreground app never used the two fast ones (4-5). Tried by hand on the console on 2026-11-16: much smoother, still not fluid. |

The Android kernel is OrchardLinux's tree (`ANDROID_LINUX_COMMIT` in
`pins.env`) since 2026-11-16, for its iPhone X touchscreen and brightness
drivers; see [TOUCH.md](TOUCH.md). The phase 1 test payload keeps the Hoolock
kernel. The first Android boot (2026-11-15) was on the Hoolock kernel.

## Requirements

- Linux x86_64, Ubuntu 22.04 or 24.04. Not macOS, not arm64.
- About 300 GB of free disk and 32 GB of RAM. The script checks both and
  stops; `FORCE=1` overrides.
- Several hours for the first run (download ~100 GB, then compile).
- `out/m1n1.bin` from `scripts/build/build-bootchain.sh`, run on the same
  machine first.
- A git identity (`git config --global user.name` / `user.email`); `repo`
  refuses to work without one.

### Not enough RAM

If the build stops with a bare `Killed` (typically at "analyzing Android.bp
files"), the kernel ran out of memory and killed the build tool. Check with
`dmesg | grep -i 'out of memory'`. Adding swap fixes it, at the cost of speed:

```
fallocate -l 32G /swapfile && chmod 600 /swapfile && mkswap /swapfile && swapon /swapfile
```

The script counts RAM and swap together. To also lower peak use, run with
fewer parallel jobs, for example `JOBS=4`.

## Running it

```
STEP_DEPS=1 scripts/build/build-lineage.sh    # first run, as root, installs packages
scripts/build/build-lineage.sh                # later runs
GPU_STACK=xdroid USERDATA=apfs_extents scripts/build/build-lineage.sh
```

The last line is the build the phone runs today: Android on the GPU and
`/data` kept across reboots. Without the two settings the script builds
its defaults, ANGLE on the CPU and `/data` in RAM.

Settings are at the top of the script and can be set from the environment.
The steps, each switchable with `STEP_<NAME>=0`:

| Step | What it does |
| --- | --- |
| `SYNC` | `repo init` + `repo sync` of LineageOS into `~/android/lineage`, with the device tree pinned through a local manifest |
| `PATCH` | Applies `android/patches/<project path>/*.patch` on top of each project's manifest revision, and with `GPU_STACK=xdroid` `mesa/patches` on `external/mesa` at `MESA_COMMIT` |
| `KERNEL` | Kernel at `LINUX_COMMIT` + `kernel/android-patches`, and the out-of-tree APFS and GPU (`powervr-t8015`) modules |
| `TOOLS` | Firmware tools (`ipsw`, `hKernelFWExtractor`, `makez2fw`, `hcdpack`), the touch, GPU, Wi-Fi and Bluetooth firmware (Apple's: never publish the images) and `m1n1.bin` into the device tree |
| `BUILD` | `breakfast snowcastle`, then `m snow` |
| `COLLECT` | Copies the results to `out/android/` and assembles the D221 payloads |

Re-running is safe: patches are only re-applied when they or their base
changed, so an unchanged tree is not rebuilt. One exception, by design:
`dtb.img` is removed before every build, because LineageOS's rule for it
(`vendor/lineage/build/tasks/kernel.mk`) does not depend on the kernel's
device-tree sources and would otherwise never pick up a `.dts` change from
a kernel patch (seen 2026-11-22: the new kernel with the old device trees).
The collect step checks that the board's device trees carry the display
pipe node from `kernel/android-patches/0007`.

## Results

In `out/android/` (not in git):

| File | Purpose |
| --- | --- |
| `m1n1-android-d221.bin` | Boot payload: m1n1 + arguments + device trees + kernel + ramdisk. `boot.sh` with `MODE="android"` |
| `m1n1-android-recovery-d221.bin` | Same with the recovery ramdisk. `MODE="android-recovery"` |
| `system.img`, `vendor.img`, `vendor_dlkm.img` | Android itself. These live on the phone, not in the payload |
| `SHA256SUMS` | Checked by `boot.sh`; copy it to the Mac together with the payloads |

## Getting Android onto the phone

Only the kernel and ramdisk travel over USB at each boot. The three images are
far too large for that (the phone has ~2.8 GB of RAM), so with the `apfs`
scheme they are stored once as plain files inside iOS's preboot volume, in
`/private/preboot/android/`. Android's init finds that directory by scanning
the APFS volumes, mounts the images read-only and keeps user data in RAM
(or, with `USERDATA=apfs_extents`, in an image in a second APFS volume that
is created once from iOS, `docs/STORAGE.md`). iOS is not modified beyond
those added files.

Copying them needs a root shell on iOS, that is a palera1n jailbreak. On A11
with iOS 16 that requires a phone that was erased and has never had a passcode
set since.

What worked on our phone (2026-11-15):

1. Jailbreak into iOS, from the repo folder on the Mac: `.cache/bin/palera1n -l`
   (no `-p`, which would stop in pongoOS).
2. Use palera1n's own SSH server on **port 44**, as `root`. Sileo and OpenSSH
   are not needed; on our phone the Sileo install never asked for a password,
   so the usual `ssh mobile@...` route rejected every login.
   `ssh -p 44 root@<phone IP>`, or over USB with `iproxy 4444 44` and
   `ssh -p 4444 root@localhost`.
3. On the phone: `mkdir -p /private/preboot/android/firmware`
4. From the Mac, one image at a time, streamed through that connection:
   `ssh -p 44 root@<phone IP> 'cat > /private/preboot/android/system.img' < out/android/system.img`
   and the same for `vendor.img` and `vendor_dlkm.img`.
5. Compare `ls -l /private/preboot/android/` on the phone with the sizes on
   the Mac.

The images only need copying again after a new Android build.

Since 2026-11-22 the copy is scripted over USB, without the phone's network
address: `scripts/host/ios-ssh.sh` reaches palera1n's SSH server through
`usbmux-forward.py` and logs in with a key kept in `.cache/ios-ssh/`
(`--install-key` once). For each of the three images:

```bash
scripts/host/ios-ssh.sh "cat > /private/preboot/android/vendor.img.new" < out/android/vendor.img
```

then compare its SHA-256 on the phone with `out/android/SHA256SUMS`, rename
it over the old file, and reboot out of iOS before the next
`MODE=android scripts/host/boot.sh`.

### Updating a running Android without iOS

For most iterations (Mesa, other vendor libraries) the images do not have
to go through iOS. With Android up and the cable plugged in, adb works over
USB (the DCSD cable carries USB as well; this userdebug build needs no key
authorization), at well over 100 MB/s:

```bash
scripts/host/android-update.sh
```

It pushes `out/android/vendor.img` into the phone's RAM, checks it against
`SHA256SUMS`, loop-mounts it over `/vendor` and restarts SurfaceFlinger (and
zygote with it), so SurfaceFlinger, the framework and the apps load the new
files: about 12 s, no reboot, no DFU. HAL services started from the old
image keep running it. The overlay lasts until the next reboot; the images in
the iOS container stay as they were, so the next boot is back on those. It
cannot replace `system.img` (the root) or `vendor_dlkm.img` (modules loaded
at boot; the GPU module cannot be unloaded): those, and making a build the
one the phone boots, still go through iOS as above. adb is Google's
platform-tools for macOS, unpacked into `.cache/platform-tools-dl/`
(git-ignored).

Writing the images into the iOS container from Android (linux-apfs-rw) was
ruled out: its write support is experimental, and the preboot volume is also
what iBoot boots iOS from.

## What is verified

Checked on 2026-11-14 against the commits in `pins.env`:

- All patches apply cleanly to their pinned bases with `git am`.
- The kernel configuration that the LineageOS build would generate
  (snowcastle's fragment list including the 16K page fragment) was reproduced
  by hand and resolves cleanly on the patched kernel. The D221 device tree
  built from it is bit-identical to the phase 1 one that booted.
- The patched kernel, all device trees and the modules compile with that
  configuration using LLVM 18 (Ubuntu 24.04), without errors. Debug info was
  switched off for the test compile to save time; nothing else differed.
- Every driver the D221 device tree refers to is in that build, including
  the PMIC RTC and nvmem drivers restored by our config fragment.
- The APFS module compiles against that kernel, called the way the LineageOS
  build calls it.
- The `KERNEL`, `TOOLS`, `PATCH` and `COLLECT` steps of the script were run
  against stand-in directories, twice, to check they work and are repeatable.

- `repo init`, a sync limited to the patched projects, and the patch step
  were run for real in a clean Ubuntu 24.04 container: every patch applies to
  the current `lineage-23.2` sources.
- The kernel part of the LineageOS build was replayed in a bare Ubuntu 20.04
  container with only `STEP_DEPS=1` installed: same make flags as
  `vendor/lineage` (host tools linked with `--rtlib=compiler-rt`), the same
  prebuilt `make`, `flex`, `bison` and `pahole`, debug info on. Config,
  `Image.gz`, device trees, 283 modules and the APFS module all build.
- `STEP_DEPS=1` of both scripts was run on bare Ubuntu 22.04 and 24.04, and
  the whole bootchain build on 22.04.

- The full build ran on the build machine (Ubuntu 20.04) on 2026-11-15 and
  the result booted on the phone to the lock screen: kernel, first-stage init
  finding the images in the APFS volume, and Android itself all work.

Not verified (as of 2026-12-07):

- The display skew fix (`hardware/libhardware` patch) on the device. Its copy
  logic was only tested off-device with the panel's numbers. The fix is
  for the framebuffer HALs; since 2026-11-22 the build uses the DRM display
  stack, where the picture is right, so the old path is no longer what
  runs.
- `generate_firmware` at boot with snowcastle 0007. It never ran a tool
  before (its bootstrap toybox is in `/vendor/bin/bootstrap/`, not on its
  `PATH`); run by hand with the fix on 2026-11-25, `hKernelFWExtractor`
  got the PMP firmware out of iOS 16.1.1's kernelcache.

**Display driver on the Android kernel (2026-11-22):** the first boot with
`kernel/android-patches/0007` (Orchard 7.3-rc1, LLVM 18 on the build
machine). `apple-h10p` takes over from simpledrm at 0.76 s and fbdev moves
to the full panel (140x152 characters). The build's `dtb.img` was stale (see
"Running it"); for this boot the Apple device trees were rebuilt on the Mac
from the same patched tree. The 98 for other boards were byte-identical to
the build machine's, and the six A11 ones differed only by the node. They
were swapped into the payloads. Android itself stopped in first-stage init:
`generic_init` reads every volume of `nvme0n1p1` as on 2026-11-16 but no
longer finds the `android` directory in iOS's preboot volume ("Missing block
device for android dir" every 5 s). The images have to be copied to the
phone again (see "Getting Android onto the phone").

**Android on the display driver (2026-11-22, after copying the images
again):** `generic_init` finds the `android` directory on `nvme0n1p1` again,
and Android boots to completion (`sys.boot_completed` at about 130 s).
SurfaceFlinger and the boot animation run on the framebuffer HALs
(`gralloc-2-0`, `hwcomposer-2-2`), on `apple-h10p`'s `/dev/fb0`
(1125x2436, 32 bpp). `wm size` reports 1125x2436: the UI now uses the
whole panel, up into the notch area (seen on the phone). SurfaceFlinger
idles at about 3.5 % of one core. The touch module from the new
`vendor_dlkm.img` loads, but touch stays off: its firmware
(`apple/d221-touch-C1R1FC0,2.bin`) was in the deleted `android/firmware`
folder, together with `apple/pmp-t8015.bin`. Both are in `firmware/apple/`
on the Mac. Copied back the same day (`scripts/host/ios-ssh.sh`, now with
a repo key, see below); in the next boot the touch driver loads the
firmware on the first try and registers the touchscreen at 11.9 s.

`scripts/host/ios-ssh.sh --install-key` (run once, with palera1n's
password) puts the repo's own key (`.cache/ios-ssh/`, git-ignored) into
root's `authorized_keys` on the phone. From then on `ios-ssh.sh` logs in
with the key only, so scripted iOS steps need no password.

DRM display stack on the phone (2026-11-22, snowcastle 0003, minigbm-upstream
0001, kernel patches through 0030 folded into Android 0007):

- drm_hwcomposer is DRM master on `/dev/dri/card1` and scans SurfaceFlinger's
  frames out in ABGR8888; colors confirmed on the panel. Layers the single
  plane cannot take (the 1920x1920 wallpaper, ...) fail to import once
  (`could not create drm fb -22`) and are composed by the GPU path instead,
  as intended.
- Speed: during swipes 67 frames in 3.8 s (about 18 fps), 63 of them late,
  every one client-composed: SurfaceFlinger's RenderEngine runs on
  SwiftShader (the CPU) and takes 32 ms per 1125x2436 frame, about half of
  all six cores. The display path is not the limit; Android using the GPU
  is the fix.
- Screen off: SurfaceFlinger's `setPowerMode(Off)` reaches the driver (CRTC
  inactive, the layer off), the screen is black (seen on the phone), and the
  CPU is idle (0.2 %); waking brings the frames back. Before patch 0030 the
  off commit failed with -22 and the layer stayed on.
- The panel itself stays powered (see `docs/GPU-DRIVER.md`, For Android).
- Second hardware layer (kernel patch 0031 folded into Android 0007,
  tested with a Mac-built kernel, 2026-11-22): drm_hwcomposer puts moving
  content on the overlay and SurfaceFlinger's composition of the rest on
  the primary. Its statistics after a session: 94 % of all pixels scanned
  out directly, 6 % composed; 1 failed test commit in 2861 frames, no failed
  commits. A static screen is flattened into one composed image (the
  overlay off). Scrolling Settings: 26 of 48 SurfaceFlinger frames needed
  no composition at all. The app itself now limits the frame rate: its own
  frames take 46 ms (median; 90th percentile 89 ms), 71 of 125 slow in
  "issue draw commands", i.e. drawing through SwiftShader on the CPU. Faster
  apps need the GPU (Mesa).
- The same on the build machine's final kernel (build #7, 2026-11-23; the
  system images on the phone left as they were, the kernel release
  unchanged): boot completed in 73 s, no module errors, both planes on
  crtc-0 with drm_hwcomposer's buffers (zpos 0 and 1). Scrolling Settings:
  the overlay carries a buffer, 17 of 118 frames needed client
  composition, no failed commits (since boot: 0 in 2640 frames, 1 failed
  test commit); 89 % of all pixels since boot scanned out directly.

## Known gaps (2026-12-07)

- Screen density is the generic 400 dpi; the panel is 458 ppi. If the UI
  scale is off, `adb shell wm density <n>` changes it at runtime.
- Display cutout and rounded corners: done (snowcastle 0009, 0012, 0014).
  Left open: the status bar items sit lower in the notification shade than
  elsewhere (see the table above).
- Touch works (`docs/TOUCH.md`), Wi-Fi works (`docs/WIFI.md`), the
  brightness slider works (snowcastle 0010-0014). Bluetooth: the kernel
  finds the controller and loads its firmware at boot; nothing is tested
  from Android (`docs/BLUETOOTH.md`).
- GPU: with `GPU_STACK=xdroid` SurfaceFlinger and apps render on the A11's
  GPU with OpenGL ES 3.0. 60 fps is not confirmed: the last measured rate
  is about 43 fps scrolling Settings (2026-11-25), before queued renders
  and GPU clock scaling. No Vulkan on the GPU: apps that ask for Vulkan get SwiftShader on the CPU
  (`docs/ANDROID-GPU.md`). Without `GPU_STACK=xdroid` everything is drawn
  on the CPU (ANGLE on SwiftShader), about 32 ms per frame.
- No audio (no sound card; the example audio HAL runs as a stub), camera, cellular modem,
  haptics, NFC or GPS. Proximity and light sensors: research only
  (`docs/SENSORS.md`).
- Power: suspend only on request, and the idle draw with the display off
  is still above 200 mA (`docs/POWER.md`).
- Every boot is tethered: a computer and the DFU button sequence.
