# Touchscreen (phase 3)

**Status (2026-12-07): touch works on the phone under Android.** The first
boot (2026-11-16) found two bugs, both fixed in `kernel/android-patches`
(0005, 0006); with the fixes the driver loads its firmware on the first
try and registers the touchscreen about 12 s into the boot (2026-11-22,
`docs/ANDROID-BUILD.md`), and the phone has been used by touch since. The
firmware is built into the images since 2026-11-25 (step 2 below). Our
unit asks for the variant `C1R1FC0,2`, the one Orchard tested; the other
two variants are still untried. 3D Touch reports are still ignored.
Brightness from Android works too (snowcastle 0010-0014, confirmed on the
phone 2026-11-26).

We did not start from zero and did not write a driver: the iPhone X touch
stack already exists in [OrchardLinux](https://github.com/OrchardLinux/orchard)
and is reported working there on a D221. This phase switches our Android
kernel and m1n1 to their trees and adds the firmware step.

## What we looked at

| Project | What it has | Use for us |
| --- | --- | --- |
| [iPhOmarchy](https://github.com/ryzensnyper/iPhOmarchy) | Touch on the iPhone 8 Plus (D21), same A11 chip: 65 kernel patches on top of the A10 `apple_z2` driver | Not directly. The 8 Plus has a different touch controller generation and different power rails (LCD with a "chestnut" display PMIC). Its notes are what pointed to Orchard's iPhone X work. |
| [OrchardLinux](https://github.com/OrchardLinux/orchard) | **iPhone X (D221): touch, OLED brightness, buttons, battery, screen off; Wi-Fi PCIe link.** A full kernel tree (`OrchardLinux/linux`, mainline 7.3-rc1 + Hoolock + their drivers), an m1n1 tree and firmware recipes | The base we now build on |

## How touch works on the iPhone X (from Orchard's bring-up notes)

- The controller sits on SPI1 (chip select GPIO 138, interrupt on AOP GPIO 21,
  reset GPIO 33) and is powered through the "Acorn" display PMU on I2C3.
- It is **not** the Z2 controller of older iPhones. It starts in a small
  bootloader, takes its firmware from the host at every boot, then speaks
  Apple's HIDSPI protocol. Driver: `apple_hidspi_ts`.
- Touches arrive as ~120 reports a second with up to ten contacts. 3D Touch
  reports are ignored for now.

Three things have to come together for it to work:

| Piece | Where it comes from | In this repo |
| --- | --- | --- |
| Kernel driver, PMU regulator, touch clock, device tree | `OrchardLinux/linux` | `ANDROID_LINUX_*` in `pins.env`; `TOUCHSCREEN_APPLE_HIDSPI` and `BACKLIGHT_APPLE_DSI` in the snowcastle config fragment |
| Per-unit calibration and the firmware variant name | Apple's device tree on the phone; m1n1 copies both into the Linux device tree | `M1N1_*` in `pins.env` now points at `OrchardLinux/m1n1` (the same Hoolock commit as before plus Orchard's 15 patches) |
| Firmware file `apple/d221-touch-<variant>.bin` | Apple's public IPSW, converted by Orchard's recipe | `scripts/host/touch-firmware.py` |

The variant ("personality") differs between units. Orchard tested
`C1R1FC0,2`; the recipe also produces `C1R1FC0,1` and `C1R1FC0,2-W3`, which
nobody has run. If our phone asks for one that is missing, touch stays off and
the kernel log names the variant.

## Steps

1. **Rebuild** on the build machine (m1n1 first, then Android):

   ```
   scripts/build/build-bootchain.sh
   STEP_SYNC=0 scripts/build/build-lineage.sh
   ```

   The kernel is a different tree now, so the kernel part rebuilds from
   scratch; the rest of Android does not.

2. **Firmware: built into the images** (since 2026-11-25). The build's
   TOOLS step runs `scripts/host/touch-firmware.py` when
   `firmware/apple/d221-touch-*.bin` is missing (it downloads only the touch
   firmware member of Apple's IPSW, not the whole 6 GB, and converts it),
   then puts the files into snowcastle's `prebuilts/firmware/apple/`.
   snowcastle copies that folder into `vendor.img` and the boot ramdisk as
   `/vendor/firmware/`, and snowcastle patch 0006 adds that to the firmware
   search list. Touch no longer depends on
   `/private/preboot/android/firmware/apple/` on the phone, which was lost
   twice (with the whole `android` folder on 2026-11-22, and again by
   2026-11-25). A copy there still works and is searched first. The files are
   Apple's code: they stay out of git, and images built this way must not be
   published.

3. **Copy to the phone**, jailbroken into iOS as for the system images: the
   new `vendor.img` and `vendor_dlkm.img`.

4. **Boot** with `MODE="android"` and the new payload.

## Checking it on the serial console

```
dmesg | grep -i -E 'hidspi|touch|acorn|personality'
getevent -pl | grep -B2 -A12 'iPhone X Touchscreen'
```

- `firmware loaded (try 1)` and an input device named "Apple iPhone X
  Touchscreen": it works; `getevent -l` then shows events while touching.
- `no firmware for this unit's touch variant (<name>)`: the file for that
  variant is missing on the phone; the name says which one.
- `the bootloader passed no touch firmware variant`: the payload was built
  with the old m1n1.

## First boot on the phone (2026-11-16)

The 18:06 boot ran the new build (kernel `7.3.0-rc1`). The 17:46 boot before
it still ran the old payload (kernel 7.2.0 from Nov 15), so it had no touch
driver at all.

What worked:

- m1n1 passed the variant: the driver asked for
  `apple/d221-touch-C1R1FC0,2.bin`, the one Orchard tested.
- The firmware files were on the phone in `/mnt/vendor/firmware/apple/`.
- The module loaded and found the controller on `spi0.0`.

What went wrong:

1. **Touch: probe timed out (-110) after 60 s.** The driver requested its
   firmware inside probe. First-stage init loads the module from its uevent
   loop and is also the one that serves the firmware request, so it waited
   on itself until the fallback timeout. This also delayed the boot by about
   a minute. Fixed by `0006`: the upload now runs from a work item. The
   firmware then comes from `generic_init`, which reads
   `ueventd.snowcastle.rc` (`firmware_directories /mnt/vendor/firmware/ ...`)
   and has that directory mounted by then.
2. **Boot hung at `wait_for_coldboot_done`.** Every property set was refused
   with `SELinux permission check failed`, right after the kernel printed
   `VFS: Pid 1 stopped sharing filesystem state`. That comes from a 7.3 kernel
   change that points init's shared filesystem state at an empty nullfs when
   init unshares it, which Android's init does. Fixed by `0005`; details in
   `kernel/android-patches/README.md`.

To watch in the next boot log: in the 17:46 boot, second-stage ueventd did
not find `apple/pmp-t8015.bin` in `/mnt/vendor/firmware/apple/`
(`firmware: attempted ... open failed`), although the console listed the
file there later. The touch request should be served earlier by
`generic_init`, but if it fails the same way, the log says
`no firmware for this unit's touch variant` straight away instead of after
60 s.

## Verified off-device (2026-11-16)

- Our Android kernel patches apply to Orchard's tree (one needed a small
  rebase) and the snowcastle patch applies with the new config fragment.
- 0005 and 0006 apply with `git am` to `fs/fs_struct.c` and
  `drivers/input/touchscreen/apple_hidspi_ts.c` at `ANDROID_LINUX_COMMIT`.
  They have not been compiled yet. (Since: both are in every build and
  boot from 2026-11-22 on.)
- The kernel compiles with the configuration the LineageOS build generates,
  using LLVM 18: `apple_hidspi_ts.ko` is built, the brightness driver is built
  in, and the D221 device tree contains the touchscreen, PMU and brightness
  nodes. Every driver that device tree refers to is in the build, except the
  optional CPU idle driver.
- The APFS module compiles against the new kernel.
- Orchard's m1n1 builds through `build-bootchain.sh` in a clean Ubuntu 22.04
  container and contains the touch calibration code.

## What was open on 2026-11-16, and what became of it

- Touch input on our phone (Orchard's result was from one unit of theirs):
  **works**, see the status at the top.
- That `generic_init` hands the module the firmware once probe no longer
  blocks it (0006): **yes**. The firmware loads on the first try, from
  `/private/preboot/android/firmware` at first and from the images'
  `/vendor/firmware/` since 2026-11-25.
- That boot gets past `wait_for_coldboot_done` with 0005: **yes**, Android
  boots to completion.
- Brightness control from Android: **works** since snowcastle 0010 (the
  lights HAL may write the backlight) and 0011-0014 (the slider's range),
  2026-11-26; `docs/ANDROID-BUILD.md`.

Still open: the variants `C1R1FC0,1` and `C1R1FC0,2-W3` have not run on any
phone we know of, and 3D Touch reports are not used.
