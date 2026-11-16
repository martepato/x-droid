# iphone-droid

Native, current Android on an end-of-life iPhone X (A1901 / D221AP / iPhone10,6,
Apple A11), booted through the checkm8 bootrom exploit. No Linux-distro layer
in between: the target is AOSP/LineageOS on a mainline-based kernel.

**Status: phase 1 (boot chain) reached its exit criteria on 2026-11-14.** Linux
boots on the phone with a shell over serial and over USB networking.
See [docs/PLAN.md](docs/PLAN.md) for the phases and [docs/FIRST-BOOT.md](docs/FIRST-BOOT.md)
for the first test on the phone.

Phase 2 (Android): LineageOS 23.2 builds and boots to the lock screen on the
phone (2026-11-15), rendered in software, no touch yet. See
[docs/ANDROID-BUILD.md](docs/ANDROID-BUILD.md).

Phase 3 (touch) has started: the touchscreen driver and firmware step from
OrchardLinux are integrated, not yet tried on the phone. See
[docs/TOUCH.md](docs/TOUCH.md).

## How the boot works

```
checkm8 (bootrom exploit, run by palera1n over USB, phone in DFU)
  -> pongoOS      small pre-boot environment from the checkra1n team
  -> m1n1         reads Apple's device tree, patches ours, starts the kernel
  -> Linux        Hoolock kernel (mainline + A7-A11 patches), 16K pages
  -> userspace    phase 1: test ramdisk; phase 2: Android
```

Everything is loaded into RAM over USB. checkm8 is tethered: every boot needs
a computer and the DFU button sequence. A reboot returns the phone to iOS.

## Layout

| Path | Purpose |
| --- | --- |
| `pins.env` | Pinned upstream repos, commits and hashes |
| `kernel/d221.config` | Our kernel config fragment on top of Hoolock's `config_16k` |
| `scripts/build/build-bootchain.sh` | Linux: builds m1n1, kernel, device trees, payload |
| `scripts/build/build-lineage.sh` | Linux: syncs and builds LineageOS, assembles the Android payload |
| `kernel/android-patches/` | Kernel patches Android needs, on top of the Hoolock pin |
| `android/patches/` | Patches to LineageOS projects, one folder per project path |
| `scripts/host/boot.sh` | macOS: checkm8, pongoOS, payload, DCSD serial capture |
| `scripts/host/serial.sh` | macOS: re-opens the serial console to a running phone, with logging |
| `scripts/host/touch-firmware.py` | macOS or Linux: builds the touch firmware files from Apple's IPSW |
| `out/` | Build artifacts (not in git; `out/SHA256SUMS` lists them) |
| `logs/` | Serial logs from boot attempts (not in git, they contain device identifiers) |
| `docs/` | Plan, first-boot guide, findings |

## Building

On a Linux machine (not inside a macOS folder, the kernel needs a
case-sensitive filesystem):

```
scripts/build/build-bootchain.sh
```

The first run needs the build dependencies, installed by running once as root
with `STEP_DEPS=1`:

```
STEP_DEPS=1 scripts/build/build-bootchain.sh
```

That installs the apt packages, LLVM 18 for the kernel (it refuses clang older
than 17) and Rust through rustup for m1n1 (apt's cargo is too old for its lock
file). Without `STEP_DEPS=1` the script checks first and lists what is
missing. Sources and build trees go to `~/iphone-droid-work`, results to
`out/`.

Android, afterwards on the same machine (x86_64, ~300 GB disk, 32 GB RAM):

```
scripts/build/build-lineage.sh
```

## Credits

This builds directly on [Hoolock Linux](https://github.com/HoolockLinux),
[Asahi Linux](https://asahilinux.org/) (m1n1), [checkra1n](https://checkra.in)
(pongoOS, checkm8), [palera1n](https://palera.in), Konrad Dybcio's linux-apple
work, Corellium's Project Sandcastle, [OrchardLinux](https://github.com/OrchardLinux)
(iPhone X touchscreen, brightness and PCIe drivers) and the LineageOS snowcastle
device tree.
