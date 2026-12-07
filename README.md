# x-droid

Current Android on an end-of-life iPhone X (A1901 / D221AP / iPhone10,6,
Apple A11), booted through the checkm8 bootrom exploit. No Linux-distro layer
in between: LineageOS 23.2 (Android 16) on a mainline-based kernel, with iOS
left installed.

The largest part of the work is the GPU. No Linux driver for the A11's GPU
existed; x-droid has a kernel driver, a display driver and its own Mesa
driver for it, and Android draws its UI with them.

**This is a research project, not a daily driver.** Every boot needs a
computer and the DFU button sequence, there is no audio, camera or cellular
modem, and standby drains the battery far faster than iOS does.

## Status (December 2026)

| Area | State | Details |
| --- | --- | --- |
| Boot chain | Works: checkm8, pongoOS, m1n1, Linux; serial and USB console | [docs/FIRST-BOOT.md](docs/FIRST-BOOT.md) |
| Android | LineageOS 23.2 boots to the launcher; `adb` over USB | [docs/ANDROID-BUILD.md](docs/ANDROID-BUILD.md) |
| Display | KMS driver for the A11's display pipe: 60 Hz page flips at vblank, two layers, brightness | [docs/GPU-DRIVER.md](docs/GPU-DRIVER.md), [docs/DISPLAY-LAYERS.md](docs/DISPLAY-LAYERS.md) |
| GPU | OpenGL ES 3.0 through x-droid's own kernel and Mesa drivers; SurfaceFlinger and apps render on it | [below](#the-gpu) |
| Touch | Works (OrchardLinux's driver and firmware recipe) | [docs/TOUCH.md](docs/TOUCH.md) |
| Wi-Fi | Works: scan, connect, sleep states, wake on WLAN | [docs/WIFI.md](docs/WIFI.md) |
| Bluetooth | The kernel side comes up at boot (controller found, its firmware loaded); not tested from Android | [docs/BLUETOOTH.md](docs/BLUETOOTH.md) |
| Storage | Images are files in iOS's preboot volume; `/data` is RAM by default, or persistent in its own APFS volume (`USERDATA=apfs_extents`) | [docs/STORAGE.md](docs/STORAGE.md) |
| Power | Thermal throttling of CPU and GPU; idle cores power down; suspend-to-idle with wake alarm and wake on WLAN, on request. Idle draw with the display off is still above 200 mA | [docs/POWER.md](docs/POWER.md) |
| Sensors | Research only (proximity and light sit behind Apple's always-on processor) | [docs/SENSORS.md](docs/SENSORS.md) |
| Audio, camera, cellular, haptics, NFC, GPS | Not working, not started | |
| Face ID | Out of scope (lives in the Secure Enclave) | |

The files in `docs/` are a lab notebook: sections are dated, written in
order, and a later section overrides an earlier one. Status lines at the top
of some files are older than what follows them.

## The GPU

The A11's GPU ("G10") is Apple's first own design. It still runs a firmware
of the PowerVR family on a coprocessor and uses PowerVR's geometry formats
and page tables, but its shader instruction set is Apple's (close to the
M1's). The work went in these steps, each proven on the phone:

1. **Firmware and hardware protocol** ([docs/GPU.md](docs/GPU.md)). Starting
   the GPU coprocessor's firmware over RTKit, powering the GPU core, the
   init data the firmware expects, command rings, geometry (TA) and render
   (3D) jobs, down to a spinning cube on the panel, driven from a Python lab
   on the Mac (`scripts/host/gpu-lab.py`).
2. **Kernel driver** ([docs/GPU-DRIVER.md](docs/GPU-DRIVER.md),
   `kernel/powervr-t8015`). An Apple-firmware variant of mainline's PowerVR
   driver (`drivers/gpu/drm/imagination`), the shape OrchardLinux chose for
   the A10. It keeps the powervr UAPI, GEM and VM code and adds the firmware
   boot, power, init data, job submission and completion for the A11:
   compute and render jobs, depth and stencil, multisampling, targets up to
   4096x4096, recovery from hung jobs, runtime power management, devfreq
   and a thermal cooling device.
3. **Display driver** (`apple-h10p`, in `kernel/android-patches`). A KMS
   driver for the A11's display pipe, read from iOS: page flips at vblank
   without tearing, a second layer for direct scan-out, the colour stages.
4. **The shader instruction set** ([docs/G10-ISA.md](docs/G10-ISA.md),
   `tools/re`). Worked out with Apple's offline Metal compiler as the
   oracle: instruction lengths and fields, a disassembler (`g10dis.py`), an
   encoder, an emulator and a test corpus.
5. **Mesa driver** ([docs/MESA-G10.md](docs/MESA-G10.md), `mesa/patches`). A
   gallium driver and a NIR compiler backend for the A11, written for this
   project on Mesa's shared infrastructure. It takes no code from Mesa's
   Asahi driver (the reasons are in the doc).
6. **Android** ([docs/ANDROID-GPU.md](docs/ANDROID-GPU.md)). minigbm,
   drm_hwcomposer and Mesa's Android EGL platform on these drivers;
   SurfaceFlinger's RenderEngine and HWUI render on the GPU instead of on
   the CPU through ANGLE and SwiftShader.

Results on the phone running the Android build, on its kernel and GPU
module (2026-11-28). The suites run through a test build of the same Mesa
patches on EGL's surfaceless platform, started next to Android:

| Suite | Pass | Fail | Not supported |
| --- | --- | --- | --- |
| dEQP-GLES3 (44768 cases) | 44570 | 0 | 183 |
| dEQP-GLES2 (17165 cases) | 17051 | 0 | 110 |
| dEQP-EGL | 1829 | 9 known | 1951 |
| Skia GMs on the GPU | 945 images rendered | | |

These are local dEQP runs, not a Khronos conformance submission. The nine
EGL failures are eight multisampled RGB565 pbuffer cases (an open driver
bug) and one pixmap error of the surfaceless platform.

Open:

- Frame rate: 60 fps is not confirmed. The last measured rate is about
  43 fps scrolling Settings (2026-11-25). A day later, with queued renders
  and the GPU clock raised, the median frame took 8 to 10 ms, but the rate
  was not measured again with the clock scaling the build uses.
- No Vulkan and no OpenGL ES 3.1.
- No preemption between GPU contexts, no GL reset reporting.
- Power between frames: the whole GPU (core, coprocessor and firmware) is
  switched off after a second without work and restarts in about 12 ms, but
  iOS's shorter power-off of the core between frames is not implemented.

## How the boot works

```
checkm8 (bootrom exploit, run by palera1n over USB, phone in DFU)
  -> pongoOS      small pre-boot environment from the checkra1n team
  -> m1n1         reads Apple's device tree, patches ours, starts the kernel
  -> Linux        Hoolock/Orchard kernel (mainline + A7-A11 patches), 16K pages
  -> Android      LineageOS 23.2, images loop-mounted from an APFS volume
```

The boot chain is loaded into RAM over USB. checkm8 is tethered: every boot
needs a computer and the DFU button sequence, and a plain reboot returns the
phone to iOS. Android's images are copied once into iOS's preboot volume
from a jailbroken iOS session; iOS itself is not modified beyond that.

## Layout

| Path | Purpose |
| --- | --- |
| `pins.env` | Pinned upstream repos, commits and hashes |
| `scripts/build/build-bootchain.sh` | Linux: builds m1n1, the phase 1 kernel, device trees and test payload |
| `scripts/build/build-lineage.sh` | Linux: syncs and builds LineageOS, assembles the Android payload |
| `scripts/host/` | macOS: booting (`boot.sh`, `kexec.sh`), consoles, firmware extraction, GPU lab, test runners |
| `kernel/android-patches/` | Kernel patches for the Android kernel (OrchardLinux pin): display, GPU glue, Wi-Fi, Bluetooth, thermal, power |
| `kernel/powervr-t8015/` | The A11 GPU kernel driver, built as an external module |
| `kernel/gfx/` | The GPU's init layout and a self-test render job in plain C, with a host test |
| `kernel/phase1-patches/` | Kernel patches from the GPU bring-up on the phase 1 kernel (Hoolock pin) |
| `kernel/d221.config` | Kernel config fragment for the phase 1 kernel |
| `m1n1-patches/` | m1n1 patches: framebuffer rows under the notch, CPU deep-idle resume table |
| `mesa/patches/` | The Mesa driver and compiler, as patches on LineageOS's Mesa |
| `android/patches/` | Patches to LineageOS projects, one folder per project path |
| `tools/re/` | Reverse-engineering tools: kernelcache and dyld cache readers, the G10 disassembler, encoder and emulator |
| `tools/` (other) | Test programs: GLES tests, dEQP and Skia runners, iOS user-space capture, userdata tools |
| `firmware/` | Local firmware for the build (not in git) |
| `out/` | Build artifacts (not in git; `out/SHA256SUMS` lists them) |
| `logs/` | Serial logs (not in git, they contain device identifiers) |
| `docs/` | Plan and findings |
| `LICENSE`, `LICENSES/` | Which licence covers what, and the licence texts |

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
missing. Sources and build trees go to `~/iphone-droid-work` (the project's
first name), results to `out/`.

Android, afterwards on the same machine (x86_64, ~300 GB disk, 32 GB RAM):

```
GPU_STACK=xdroid USERDATA=apfs_extents scripts/build/build-lineage.sh
```

`GPU_STACK=xdroid` builds Mesa with the A11 driver; without it Android
renders on the CPU. `USERDATA=apfs_extents` keeps `/data` across reboots;
without it `/data` is RAM. Installing and booting the result is described in
[docs/ANDROID-BUILD.md](docs/ANDROID-BUILD.md) and
[docs/STORAGE.md](docs/STORAGE.md).

## Apple's material

No file of Apple's is in this repository: no firmware, kernelcache,
device-tree dump or disassembly listing. The build downloads Apple's public
iOS firmware archive itself, checks it against the hashes in `pins.env` and
extracts the firmware the phone needs (GPU, touch, Wi-Fi, Bluetooth) on the
build machine. Images built that way contain Apple's firmware and must not
be redistributed.

What the hardware does was learned by reading iOS's drivers and by
experiments on the phone. The docs record the results as facts: register
values, structure layouts, function addresses in the kernelcache and the
names iOS uses. A few short byte strings do come from Apple's tools: the
kernel driver's self-test and the lab script carry small GPU programs that
Apple's Metal compiler produced from x-droid's own test shaders, and two
programs captured from Apple's user-space driver, its end-of-tile store
(12 bytes, also used by the kernel driver for every render job) and its
clear program (22 bytes). The docs also quote, as the examples their
analysis works on, short byte sequences from Apple's precompiled GPU
kernels and from command streams captured on iOS (a few instructions or
state words at a time), and short error messages of the firmware.
Applications' shaders are compiled by x-droid's compiler.

## How it is written

Most of the code and documentation is written with an AI assistant (Claude
Code), directed and tested on the phone by the owner. The Mesa patches say
so in every commit (`Generated-by: LLM`), as Mesa asks. Because Mesa and the
Asahi project do not accept AI-written changes to the Asahi driver, the Mesa
driver here is independent of it.

## Licence

See [LICENSE](LICENSE). In short: what was written for x-droid (scripts,
tools, documentation) is under the MIT License. What is a copy of or a
change to another project keeps that project's licence: the kernel driver
is GPL-2.0-only OR MIT, the kernel patches GPL-2.0-only, the Mesa and m1n1
patches MIT, the Android patches mostly Apache-2.0. x-droid's own lines in
those are offered under MIT as well, as far as they can be separated from
the upstream code.

## Credits

This builds directly on [Hoolock Linux](https://github.com/HoolockLinux)
(kernel for A7-A11), [OrchardLinux](https://github.com/OrchardLinux) (iPhone X
touchscreen, brightness, PCIe and Wi-Fi work, their m1n1 tree, and the A10 GPU
driver whose shape the A11 driver follows), [Asahi Linux](https://asahilinux.org/)
(m1n1 and the documentation of Apple's hardware), [checkra1n](https://checkra.in)
(pongoOS, checkm8), [palera1n](https://palera.in), Konrad Dybcio's linux-apple
work, Corellium's Project Sandcastle, Imagination Technologies' and the
kernel community's PowerVR driver, Dougall Johnson's
[applegpu](https://github.com/dougallj/applegpu) (the public documentation of
the M1's shader instruction set), [Mesa](https://www.mesa3d.org/), and
LineageOS with its snowcastle device tree.
