# Touchscreen (phase 3)

**Status (2026-11-16): integrated into the build, not yet tried on the phone.**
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

2. **Firmware**, on the Mac or the build machine (needs python3 and git):

   ```
   scripts/host/touch-firmware.py
   ```

   It downloads only the touch firmware member from Apple's IPSW (not the
   whole 6 GB), converts it and writes `firmware/apple/d221-touch-*.bin`.
   These are Apple's code: they stay out of git.

3. **Copy to the phone**, jailbroken into iOS as for the system images. The
   new `vendor.img` and `vendor_dlkm.img` (the kernel modules changed), and
   the firmware into the folder Android searches for firmware:

   ```
   ssh -p 44 root@<phone IP> 'mkdir -p /private/preboot/android/firmware/apple'
   for f in firmware/apple/d221-touch-*.bin; do
     ssh -p 44 root@<phone IP> "cat > '/private/preboot/android/firmware/apple/$(basename "$f")'" < "$f"
   done
   ```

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

## Verified off-device (2026-11-16)

- Our four Android kernel patches apply to Orchard's tree (one needed a small
  rebase) and the snowcastle patch applies with the new config fragment.
- The kernel compiles with the configuration the LineageOS build generates,
  using LLVM 18: `apple_hidspi_ts.ko` is built, the brightness driver is built
  in, and the D221 device tree contains the touchscreen, PMU and brightness
  nodes. Every driver that device tree refers to is in the build, except the
  optional CPU idle driver.
- The APFS module compiles against the new kernel.
- Orchard's m1n1 builds through `build-bootchain.sh` in a clean Ubuntu 22.04
  container and contains the touch calibration code.

## Not verified yet

- Anything on our phone. Orchard's result is from one unit of theirs.
- `scripts/host/touch-firmware.py` has not been run; it could not be run in
  the environment this was written in.
- That Android's first-stage init loads the module and hands it the firmware
  from `/private/preboot/android/firmware`.
- Brightness control from Android (the kernel driver is enabled; Android has
  no lights service wired to it yet).
