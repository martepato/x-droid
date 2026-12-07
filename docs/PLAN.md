# Plan

Goal: a current, native Android (LineageOS/AOSP) on the iPhone X A1901
(D221AP, iPhone10,6, Apple A11 / T8015), booted via checkm8 and pongoOS.

Device facts: iOS 16.1.1 installed, expendable, DCSD serial cable available,
host is an Apple Silicon Mac mini. A Linux build machine for Android comes later.

## What already exists (surveyed 2026-11-14)

| Project | What it gives us | Gap for the iPhone X |
| --- | --- | --- |
| [Hoolock Linux](https://github.com/HoolockLinux) | Kernel, m1n1 fork and docs for A7-A11. On A11: boot, SMP, cpufreq, NVMe, USB device mode, buttons, simple framebuffer | Display pipe and GPU are "TBA"; X brightness "TBA"; no touch, Wi-Fi, Bluetooth |
| [LineageOS snowcastle](https://github.com/LineageOS/android_device_apple_snowcastle) | Native Android device tree (`lineage-23.2`) on the Hoolock kernel, booted through m1n1 | Only iPhone 7 Plus / iPad 7 are named; framebuffer rendering only |
| [Pauli1Go/HoolockLinux](https://github.com/Pauli1Go/HoolockLinux) | A10: touch (Apple Z2), Wi-Fi, Bluetooth, charging | Has to be ported from T8010 to T8015 |
| [OrchardLinux/gpu](https://github.com/OrchardLinux/gpu) | A10 GPU: kernel driver + Vulkan (Mesa fork), desktop at 60 fps | A11 not started; A10 -> A11 delta unknown |
| [iPhOmarchy](https://github.com/ryzensnyper/iPhOmarchy) | A11 (iPhone 8 Plus) hardware map and bring-up notes | Touch, Wi-Fi, Bluetooth, GPU not working there either |
| [OrchardLinux](https://github.com/OrchardLinux/orchard) | Kernel and m1n1 trees with iPhone X touch, OLED brightness, buttons, battery; firmware recipes | Not Android; found 2026-11-16, now our kernel base for Android |
| Project Sandcastle | Historic reference (Android 10, kernel 5.4, A10) | Dead since 2020; not a base |

Conclusion: port the snowcastle stack to D221 instead of reviving Sandcastle.

## Phases

### Phase 1: boot chain (this repo, now)
- Build m1n1, Hoolock kernel, D221 device tree, test ramdisk payload.
- Boot m1n1 alone, then Linux, with serial log over DCSD.
- Dump Apple's device tree (ADT) and SysCfg from the phone for later phases.
- **Exit:** shell on serial and over USB networking; NVMe visible.

### Phase 2: Android boots
- Add a `d221` target to snowcastle; software rendering on the framebuffer;
  adb over USB.
- Start with the APFS scheme (Android images in an APFS volume, userdata in
  RAM), which leaves iOS intact. Needs a palera1n jailbreak to copy images
  over SSH, which on A11 + iOS 16 requires an erased phone without passcode.
- Needs the Linux build machine (LineageOS does not build on macOS).
- Status 2026-11-15: builds with `scripts/build/build-lineage.sh` and boots
  to the lock screen. snowcastle turned out to be one generic target, so D221
  needs patches rather than a target of its own. Open: confirm the display
  skew fix and `adb shell`. Details in [ANDROID-BUILD.md](ANDROID-BUILD.md).
- **Exit:** Android boot animation and `adb shell`.

### Phase 3: usable UI
- Status 2026-11-16: touch integrated from OrchardLinux (their kernel and m1n1
  trees, their firmware recipe), awaiting the first test on the phone. See
  [TOUCH.md](TOUCH.md). The plan below predates that find: the iPhone X does
  not use the Z2 controller, and no port from the A10 work is needed.
- Touch first (A11 uses the same k1/Z2 family as the A10 port): firmware
  extraction, calibration hand-off through m1n1, SPI and power rails.
- Wi-Fi (BCM4357 over PCIe, brcmfmac), Bluetooth, battery/charging, OLED
  brightness.
- **Exit:** Android usable by touch with Wi-Fi.

### Phase 4: GPU
- Originally planned as a port of Orchard's A10 Vulkan stack with GLES
  through ANGLE. x-droid built its own instead: an A11 kernel driver and a
  Mesa GLES 2 driver, complete on phase-1 Linux (`GPU-DRIVER.md`,
  `MESA-G10.md`). Bringing it to Android: [ANDROID-GPU.md](ANDROID-GPU.md).
- **Exit:** hardware-accelerated SurfaceFlinger.

### Phase 5: phone features
- Audio, sensors, haptics: tractable.
- Camera, cellular modem (Intel on A1901): hard, maybe never.
- Face ID: out of scope (lives in the SEP).

### Phase 6: persistence and upstreaming
- **Persistent userdata (pending 2026-11-28, working 2026-11-29).** `/data` is a tmpfs
  (`androidboot.mount_userdata=tmpfs`, about 1.3 GB of RAM): apps,
  settings and downloads are lost at every reboot, and Android reports its
  storage full after a few large files (dEQP and Skia output alone filled
  it). Evaluated in [STORAGE.md](STORAGE.md) (2026-11-28): not through
  the apfs module's write support (experimental, untested with 16 KiB
  pages, and its bugs would hit the whole container iOS boots from), and
  not by repartitioning first (unknown iOS behaviour, and a mistake
  means a restore off 16.1.1). Recommended: a pre-allocated
  `userdata.img` in a new APFS volume created from iOS, whose extents
  Linux maps through dm-linear after checking them at every boot. Linux
  never writes APFS, and tmpfs stays the fallback. 2026-11-29: tools,
  iOS and Android test scripts and the `generic_init` patch
  (`mount_userdata=apfs_extents`, mainline/generic 0002) are written.
  **Done the same day:** all test sessions passed (Apple's driver and
  `fsck_apfs` confirm what Linux wrote), and `/data` now mounts as ext4
  from `userdata.img` in the "Android" APFS volume; files, settings and
  the saved Wi-Fi network survive a reboot. Built with
  `USERDATA=apfs_extents` the same day: the normal boot mounts it.
- Real partitions (shrink the APFS container), then upstream device tree and
  driver work to Hoolock / LineageOS where it fits.

## Known limits

- Tethered forever: checkm8 needs a USB host and DFU at every boot.
- Software rendering at 1125x2436 will be slow until phase 4.
- Internal storage under Linux needs iOS 14+ firmware on the phone; stay on
  16.1.1, do not update.

## Who does what

- Claude: builds (Linux), reverse engineering of kernelcache and device tree,
  driver and device-tree work, log analysis, docs.
- The owner: DFU button sequence, running `scripts/host/boot.sh` on the Mac,
  reporting what the display shows. Serial logs land in `logs/`.

## Reverse-engineering rules

- Nothing of Apple's is committed: no firmware, kernelcache, device-tree dumps
  or SysCfg. Tools extract them locally from our own device and IPSW.
- Logs stay out of git (they contain serial numbers and other identifiers).
