# First boot on the phone

**Status (2026-12-07):** both test boots below passed on 2026-11-14, and the
same script has booted every payload since. This page is the guide for
those first two boots; it still holds for a new setup. Booting Android
(`MODE=android`) and installing its images are in
[ANDROID-BUILD.md](ANDROID-BUILD.md).

Two test boots, in this order. Both only load into RAM; a forced restart
(volume up, volume down, then hold the side button) returns to iOS.

1. `MODE="m1n1"`: boots only m1n1. Proves checkm8, pongoOS, the USB upload and
   the serial line work, without the kernel in the picture.
2. `MODE="linux"`: boots m1n1 + kernel + test ramdisk.

## One-time setup on the Mac

- Xcode command line tools: `xcode-select --install` (for `clang` and `git`).
- palera1n 2.x command-line binary for macOS from
  <https://github.com/palera1n/palera1n/releases>, saved as
  `.cache/bin/palera1n` in this repo and made executable. The 3.0 beta app
  failed after the exploit step on this phone and uses different flags.
- `pongoterm` is compiled by the boot script itself from the pinned pongoOS
  source into `.cache/bin/`.
- DCSD cable into a USB-A port or hub. It carries both USB data and the serial
  line, and should show up as `/dev/cu.usbserial-*`. If it does not, macOS is
  missing a driver for the cable's FTDI chip.

## Running it

From the repository's root:

```
MODE=m1n1 scripts/host/boot.sh
MODE=linux scripts/host/boot.sh
```

Settings are at the top of the script (`MODE`, `CONSOLE`, serial device,
sudo); `MODE` and `CONSOLE` can also come from the environment. Besides
`m1n1` and `linux` (the default) there are `linux-nofw`, `android`,
`android-recovery` and `android-test` today. With `CONSOLE=agent` the serial
port goes to `scripts/host/console.py`, which logs the boot and runs
commands on the phone for scripts, instead of an interactive shell. The
script:

1. checks `out/` against `out/SHA256SUMS`,
2. starts recording serial into `logs/serial-<time>-<mode>.log`,
3. runs palera1n, which walks you through DFU and boots pongoOS,
4. uploads the payload with `/send` and starts it with `bootm`,
5. follows the serial log until you press Ctrl-C.

palera1n and pongoterm can both sit waiting after their job is done. One
Ctrl-C moves the script to the next step.

## What to expect

| Mode | Screen | Serial log |
| --- | --- | --- |
| `m1n1` | m1n1 logo and text | m1n1 banner, device info, then it waits for a USB proxy connection |
| `linux` | Kernel messages scrolling | m1n1 output, kernel log, then a login shell from the ramdisk |

In `linux` mode the ramdisk also brings up USB gadgets on the Mac: a network
interface (phone `172.16.42.1`, Mac gets `172.16.42.2` by DHCP, shell on TCP
port 23, e.g. `nc 172.16.42.1 23`), a serial port and a small FAT disk with logs.

## What Claude needs back

- The serial log is read straight from `logs/`.
- What the display showed, especially if serial stayed empty: a photo or one
  sentence.
- The terminal output of palera1n/pongoterm if either step failed.

## If something goes wrong

| Symptom | Likely cause |
| --- | --- |
| palera1n never gets past the exploit | USB-C path; use a USB-A hub, replug after the exploit |
| pongoOS on screen, upload fails | Raise `PONGO_SETTLE_SECS`; try `USE_SUDO=1` |
| Empty serial log but screen shows output | Wrong serial device, or the cable is not in DCSD (serial) mode |
| USB link drops every ~10 s, `nc` hangs | Not enough power on that USB port: under Linux nothing limits charging yet (measured ~0.7 A into the battery) and the port gets switched off for overcurrent. Move the DCSD cable to another port or hub |
| m1n1 boots, kernel never prints | Report it with the m1n1 serial output; that is a real finding |

## Result of the first boots (2026-11-14)

- palera1n 3.0 beta failed after the exploit step; 2.x works.
- m1n1 and the 7.2 Hoolock kernel boot on D221: 6 cores, ~2.8 GB RAM, simple
  framebuffer, NVMe visible (`nvme0n1`, one partition = the iOS container).
- Shell works on the DCSD serial line and over USB networking (`nc 172.16.42.1 23`).
- `apple/pmp-t8015.bin` is missing (comes from the iOS kernelcache); the driver
  fails cleanly for now. (Since: the file is kept locally in
  `firmware/apple/`, see `firmware/README.md`; under Android snowcastle's
  `generate_firmware` writes it at boot.)
- macOS tries and fails to attach its ECM driver to the ramdisk's serial
  function on every connect. Harmless so far.
