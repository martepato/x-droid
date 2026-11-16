# GPU (phase 4)

**Status (2026-11-16): started. Nothing has run on the GPU yet.** This is a
long project: no Linux driver for the A11 GPU exists anywhere, and the
furthest anyone has got is the step this plan starts with.

Today Android draws everything on the CPU (SwiftShader behind ANGLE), so the
UI is slow even with the foreground on the fast cores. The goal is a GPU
driver that Android can render with.

## What we build on

| Source | What it has | Use for us |
| --- | --- | --- |
| [OrchardLinux](https://github.com/OrchardLinux/gpu) | **Working A10 GPU** ("G9P"): kernel driver `drivers/gpu/drm/imagination/pvr_apple*.c` (already in our pinned kernel tree), Mesa fork, Hyprland at 60 fps via Zink | The template for the kernel side |
| [iPhOmarchy](https://github.com/ryzensnyper/iPhOmarchy/tree/main/GPU-WIP) | A11 GPU research on the iPhone 8 Plus (same chip, T8015): the GPU is **G10P**, the next generation of the A10's. Same Fender power block, firmware on a similar coprocessor ("gfx-kf"). Offline: firmware extracted, init-data layout and runtime size derived, shader instruction lengths solved. On hardware: ~150 boots, stuck at powering the coprocessor | Their findings and addresses; their open problem is our phase 1 |

## Phases

Each phase ends with something checkable on the phone.

| Phase | Goal | Done when |
| --- | --- | --- |
| 0 | Tooling | `regread`, `gfx-power`, `gpu-probe` in the phase 1 ramdisk; `pmp-patch.py` |
| 1 | **Power** the GPU's coprocessor (GFX-KF gate) | Fender `+0x1008`/`+0x1020` read non-zero; the coprocessor's mailbox registers answer |
| 2 | Boot the GPU firmware | RTKit HELLO from the GFX coprocessor (`pvr_apple` with iPhOmarchy's G10P additions; firmware from the phone's kernelcache, `AGXFirmwareKextG10PRTBuddy`) |
| 3 | Kernel driver | Firmware initialised with the G10P layout; a first job completes (the A10 compute path as template) |
| 4 | Shader compiler | Mesa backend for the G10P instruction set, starting from iPhOmarchy's tables. The largest piece by far |
| 5 | Android | Mesa in the Android build, buffers shared with the display, SurfaceFlinger and apps on the GPU |

## How we work

GPU experiments use the **phase 1 Linux path**, not Android: kernel, ramdisk
and firmware travel over USB at every boot, so nothing has to be copied to the
phone and no jailbreak is needed. The DCSD cable gives the kernel log up to
the moment of any crash, which iPhOmarchy does not have.

- `scripts/build/build-bootchain.sh` packs `tools/regread` (`regread`,
  `gfx-power`, `gpu-probe`) into the ramdisk, plus everything in
  `firmware/`.
- `BOOTARGS` can be set from the environment for an experiment.
- Boot with `MODE="linux"` in `scripts/host/boot.sh`.
- The phase 1 kernel is Hoolock 7.2. It has the PMP driver and `/dev/mem`,
  enough for phase 1. Phase 2 needs Orchard's tree (with `pvr_apple`) in
  this path.

Rules:

- Apple's firmware is never committed (`firmware/`, `.cache/` are ignored).
- Logs are never committed (device identifiers).
- Never write the PMGR gate bank at `0x235280000`: it is shared with the
  display (iPhOmarchy saw flicker after writing it).
- `regread` only reads. Reading the coprocessor's registers while it is gated
  can stop the bus and crash the kernel; `gpu-probe` avoids that.
- The only write tool is `gfx-power`, and it writes one fixed register (the
  GFX domain's power state), the way the kernel's PMGR driver does. There is
  no general register write tool.

## The phase 1 problem

The GPU domain itself (GFX, PMGR device 124, `0x232080338`) is an ordinary
domain the main CPU can switch. On iPhOmarchy's phone it is on at boot; on
ours it is off (see the baseline below), and `gfx-power on` switches it on
the way the kernel's PMGR driver would. With it on, the Fender answers.
The GPU's coprocessor is the problem: its gates (GFX-SGX 148, GFX-KF 149,
GFX-BUSY 123) have no register the main CPU can write. They belong to the
PMP, Apple's power-management coprocessor, which only moves them for devices
registered with it. iPhOmarchy decoded the PMP's message protocol, but every
way of asking for the gate is refused or ignored.

Our lever: **Linux loads the PMP's firmware itself** and starts it
(`drivers/soc/apple/pmp_t8015_v1.c`, `apple_pmp_upload_firmware()`), with no
signature check. iPhOmarchy already ran a patched copy (a 2-byte fix to
stop a crash). So instead of asking Apple's firmware for the gate, we can
change what the PMP does.

## Experiment 1: PMP clock gating off

The PMP firmware has a table of built-in switches. In our build
(`RTKit-2062.100.81`, from iOS 16.1.1) and in iPhOmarchy's: clock gating
`CLKG=1`, power gating `PWRG=0`. With power gating off, the coprocessor is
more likely held by a clock gate, and `CLKG=0` turns clock gating off.
It is a one-word change. The expected cost is power use; we know of no
hardware risk, but nobody has run this before.

Do it on the build machine (`firmware/` must be there, it is not in git):

1. Baseline: `scripts/host/pmp-patch.py --restore` (the first run keeps
   Apple's original in `.cache/pmp/`).
2. Build the payload:

   ```
   STEP_FETCH=0 STEP_M1N1=0 STEP_KERNEL=0 STEP_INITRAMFS=0 \
   BOOTARGS="earlycon console=tty0 console=ttySAC0,115200 loglevel=7 pd_ignore_unused" \
   scripts/build/build-bootchain.sh
   ```

   `pd_ignore_unused` keeps the kernel from switching off the GFX domain,
   which no driver claims.
3. Copy `out/m1n1-linux-d221.bin` and `out/SHA256SUMS` to the Mac, boot with
   `MODE="linux"`, and on the console run `gpu-probe`, `gfx-power on`,
   `gpu-probe`.
4. Again with `scripts/host/pmp-patch.py --set CLKG=0`.

Baseline so far (2026-11-16, Apple's PMP firmware): the PMP firmware starts
under Linux (`pmp-t8015-v1 232300000.pmp: RTKit: Initializing (protocol
version 12)`). GFX reads `0x0f000300`: off, target off, both "was gated"
flags set. `pd_ignore_unused` was active and genpd registered `gfx` as
already off, so it was off before Linux; nothing claims it in the phase 1
kernel. `gfx-power` was written for this; its expected end state is
`0x1f0000ff`, the value iPhOmarchy reads on their phone.

Reading the result:

- The PMP lines in `gpu-probe` must show the PMP firmware started, in both
  runs; otherwise the experiment says nothing.
- Fender `+0x1008`/`+0x1020` zero at baseline and non-zero with `CLKG=0`:
  the gate opened. Next is reading the coprocessor's mailbox (phase 1 done
  when it answers).
- No change: clock gating is not what holds it. The next lead is reverse
  engineering the PMP firmware's own gate routine (iPhOmarchy saw gate
  register toggles during its management messages) and patching a call to it
  for gates 149/148/123 into the PMP's start-up.
- A reset back to iOS: the PMP did not like it. iPhOmarchy recovered from many
  of these by rebooting; send the serial log.
