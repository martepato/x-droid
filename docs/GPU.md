# GPU (phase 4)

**Status (2026-12-07):** this file is the record of the GPU bring-up through
the Python lab (`scripts/host/gpu-lab.py`): the A11 GPU's hardware and
firmware protocol as it was worked out on the phone between 2026-11-16 and
2026-11-22, from powering the GPU's coprocessor to a rotating cube on the
panel (with notes on iOS's formats added until 2026-11-25). The kernel
driver now implements this protocol, so the lab is no longer needed to use
the GPU. Today x-droid has a kernel driver for the A11's GPU
(`kernel/powervr-t8015`), a KMS display driver with page flips at vblank,
and its own Mesa driver with OpenGL ES 3.0 (on the phone, 2026-11-28:
dEQP-GLES3 44570 pass, 0 fail; dEQP-GLES2 17051 pass, 0 fail). Android's
SurfaceFlinger and apps render on the GPU since 2026-11-25. Open: the frame
rate (Settings scrolled at about 43 fps on 2026-11-25, not 60), Vulkan,
OpenGL ES 3.1, and preemption between GPU contexts.

Where the later work is written down:

| Work | Where |
| --- | --- |
| Summary of the whole GPU work | `README.md`, "The GPU" |
| Kernel driver (milestones K1, K2, K4) and display driver (K3) | [GPU-DRIVER.md](GPU-DRIVER.md); patch by patch in `kernel/phase1-patches/README.md` |
| The shader instruction set | [G10-ISA.md](G10-ISA.md) |
| Mesa driver and compiler, dEQP and Skia results | [MESA-G10.md](MESA-G10.md) |
| More of iOS's formats, read for OpenGL ES 3.0 | [G10-GLES3-FACTS.md](G10-GLES3-FACTS.md), [G10-TILE-STORES.md](G10-TILE-STORES.md), [G10-CAPTURES-SET4.md](G10-CAPTURES-SET4.md) |
| Android on the GPU | [ANDROID-GPU.md](ANDROID-GPU.md) |
| GPU power-down when idle, thermal limits | [POWER.md](POWER.md) |

What the lab reached, in the order of the sections below:

- 2026-11-17: the GPU coprocessor's firmware boots and answers over RTKit
  (experiment 2).
- 2026-11-18: its GPU endpoints start and the Fender powers the GPU core
  (experiment 3); the firmware accepts our init data, handles doorbells and
  programs the GPU's MMU with our page-table root (lab sessions 3-4); a
  first command completes through the whole submission path (session 5);
  a compute command runs its full life cycle (session 11).
- 2026-11-19: the GPU core runs a shader (session 12), then Apple-compiled
  Metal compute kernels, 4000 threads in 16 threadgroups, all results
  correct (session 13).
- 2026-11-20: the tiler (TA) completes a pass, then every run.
- 2026-11-21: the first GPU-drawn image on the screen (a compute kernel);
  the 3D pass completes; the first triangle through the tiler and the 3D
  pipeline, in full colour.
- 2026-11-22: renders over the whole panel, geometry from a vertex buffer,
  per-vertex colours and textures, clears without geometry, a rotating
  cube at 60 fps.

This is a lab notebook: the sections are dated and stand as they were
written, and a later section overrides an earlier one. Notes in brackets
that say "settled since", "done" or "corrected" with a pointer were added
on 2026-12-07 where later work answered an open point.

When this work started (2026-11-16), no Linux driver for the A11 GPU
existed anywhere, and the furthest anyone had got was the step this plan
starts with: powering the GPU's coprocessor.

Android drew everything on the CPU then (SwiftShader behind ANGLE), so the
UI was slow even with the foreground on the fast cores. The goal was a GPU
driver that Android can render with. It was met on 2026-11-25
([ANDROID-GPU.md](ANDROID-GPU.md), stage 3); a build without
`GPU_STACK=xdroid` still draws on the CPU.

## What we build on

| Source | What it has | Use for us |
| --- | --- | --- |
| [OrchardLinux](https://github.com/OrchardLinux/gpu) | **Working A10 GPU** ("G9P"): kernel driver `drivers/gpu/drm/imagination/pvr_apple*.c` (already in our pinned kernel tree), Mesa fork, Hyprland at 60 fps via Zink | The template for the kernel side |
| [iPhOmarchy](https://github.com/ryzensnyper/iPhOmarchy/tree/main/GPU-WIP) | A11 GPU research on the iPhone 8 Plus (same chip, T8015): the GPU is **G10P**, the next generation of the A10's. Same Fender power block, firmware on a similar coprocessor ("gfx-kf"). Offline: firmware extracted, init-data layout and runtime size derived, shader instruction lengths solved. On hardware: ~150 boots, stuck at powering the coprocessor | Their findings and addresses; their open problem is our phase 1 |

The table is as written at the start (2026-11-16). What came of it:

- iPhOmarchy's open problem needed no power work: their dark mailbox came
  from the A10's mailbox layout (experiment 2, 2026-11-17).
- The A11 kernel driver follows the shape of Orchard's A10 driver
  (GPU-DRIVER.md, "Shape"). Orchard's `pvr_apple*.c` is in the Android
  kernel's tree (OrchardLinux's), not in the phase 1 kernel (Hoolock) the
  lab ran on; x-droid's driver is its own module, `powervr-t8015`
  (ANDROID-GPU.md).
- The Mesa side is x-droid's own driver, not Orchard's Mesa fork
  (MESA-G10.md, decision of 2026-11-23).

## Phases

Each phase ends with something checkable on the phone.

| Phase | Goal | Done when | State (2026-12-07) |
| --- | --- | --- | --- |
| 0 | Tooling | `regread`, `gfx-power`, `gpu-probe` in the phase 1 ramdisk; `pmp-patch.py` | **Done 2026-11-16** |
| 1 | **Power** the GPU's coprocessor (done: only the GFX domain was needed) | Fender `+0x1008`/`+0x1020` read non-zero; the coprocessor's mailbox registers answer | **Done 2026-11-17.** The test changed: with the GFX domain on, the coprocessor's registers and mailbox answer ("How iOS starts the GPU coprocessor"); the Fender takes a power state once the firmware runs (experiment 3, 2026-11-18) |
| 2 | Boot the GPU firmware (**done 2026-11-17**) | RTKit HELLO from the GFX coprocessor (`pvr_apple` with iPhOmarchy's G10P additions; firmware from the phone's kernelcache, `AGXFirmwareKextG10PRTBuddy`) | **Done 2026-11-17** (experiment 2), with our own test driver `xdroid-gfx-kf.c` instead of `pvr_apple`, and the firmware from the pinned iOS 16.7.16 kernelcache |
| 3 | Kernel driver | Firmware initialised with the G10P layout; a first job completes (the A10 compute path as template) | **Done.** In the lab: init accepted and a first command completed on 2026-11-18 (lab sessions 3 and 5). As a kernel driver: milestones K1-K4 on the phone, 2026-11-22 and 2026-11-23, extended until 2026-11-28 (GPU-DRIVER.md) |
| 4 | Shader compiler and driver | Our own Mesa driver for the A11 (`docs/MESA-G10.md`): the instruction set is decoded (`docs/G10-ISA.md`). The largest piece by far | **Done.** OpenGL ES 2.0 on the phone 2026-11-23, OpenGL ES 3.0 on 2026-11-28 (MESA-G10.md). Not done: Vulkan, OpenGL ES 3.1 |
| 5 | Android | Mesa in the Android build, buffers shared with the display, SurfaceFlinger and apps on the GPU | **Done 2026-11-25** (ANDROID-GPU.md, stage 3); OpenGL ES 3.0 in the build since 2026-11-28. Open: the frame rate |

## How we work

GPU experiments use the **phase 1 Linux path**, not Android: kernel, ramdisk
and firmware travel over USB at every boot, so nothing has to be copied to the
phone and no jailbreak is needed. The DCSD cable gives the kernel log up to
the moment of any crash, which iPhOmarchy does not have.

- **Everything except the kernel and m1n1 builds on the Mac:**
  `scripts/host/build-payload.py --extra pd_ignore_unused` compiles
  `tools/regread` (`regread`, `gfx-power`, `gpu-probe`; needs
  `brew install lld`), adds `firmware/`, and assembles the payload from what
  the last full build left in `out/`. The build machine's payload step runs
  the same script.
- `CONSOLE=agent scripts/host/boot.sh` boots and hands the serial port to
  `scripts/host/console.py`, which logs the whole boot and runs commands on
  the phone (`console.py run "gpu-probe"`), so Claude can drive the
  experiments; `console.py attach` to type yourself.
- The phase 1 kernel is Hoolock 7.2. It has the PMP driver and `/dev/mem`,
  enough for phase 1. Phase 2 needs Orchard's tree (with `pvr_apple`) in
  this path. (Settled 2026-11-17: it did not. Our own test driver on this
  kernel booted the firmware, experiment 2; the lab and the first kernel
  driver all ran on this kernel with `kernel/phase1-patches`.)
- Later additions (GPU-DRIVER.md, "kexec instead of DFU", 2026-11-22): the
  kernel builds on the Mac too (`scripts/host/build-kernel-mac.sh`), and a
  running Linux starts the next kernel itself (`scripts/host/kexec.sh`), so
  a kernel change no longer needs the DFU buttons. Since 2026-11-25 the
  kernel driver also runs under Android (ANDROID-GPU.md).

Rules:

- Apple's firmware is never committed (`firmware/`, `.cache/` are ignored).
- Logs are never committed (device identifiers).
- Never write the PMGR gate bank at `0x235280000`: it is shared with the
  display (iPhOmarchy saw flicker after writing it).
- `regread` only reads. Reading the coprocessor's registers while it is gated
  can stop the bus and crash the kernel; `gpu-probe` avoids that.
- The only write tool is `gfx-power`, and it writes one fixed register (the
  GFX domain's power state), the way the kernel's PMGR driver does. There is
  no general register write tool. (True until 2026-11-18. The lab interface
  then wrote the firmware's window and heap and sent messages, see "The
  lab", and `tools/peek` from 2026-11-19 reads and writes physical memory
  through `/dev/mem`, see session 12.)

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

## Experiment 1: PMP power gating off (meant as clock gating)

Planned as "clock gating off" (`CLKG=0`). The patch script then read the
switch table one entry off (see "PMP firmware: what we know"), so the word
it changed was the value of **PWRG**: the experiment ran with power gating
off (Apple's default is on). CLKG itself is never read by this firmware.

Procedure, all on the Mac:

1. Baseline: `scripts/host/pmp-patch.py --restore` (the first run keeps
   Apple's original in `.cache/pmp/`).
2. `scripts/host/build-payload.py --extra pd_ignore_unused`
   (`pd_ignore_unused` keeps the kernel from switching off unclaimed power
   domains).
3. `CONSOLE=agent scripts/host/boot.sh`, then `console.py run` for
   `gpu-probe`, `gfx-power on`, `gpu-probe`.
4. Again with the patched firmware.

Baseline (2026-11-16, Apple's PMP firmware): the PMP firmware starts under
Linux (`pmp-t8015-v1 232300000.pmp: RTKit: Initializing (protocol version
12)`). GFX reads `0x0f000300`: off, target off, both "was gated" flags set.
`pd_ignore_unused` was active and genpd registered `gfx` as already off, so
it was off before Linux; nothing claims it in the phase 1 kernel.

Results (2026-11-16, booted and driven from the Mac with `console.py`):

| PMP firmware | GFX after `gfx-power on` | Fender `+0x1000/+0x1008/+0x1010/+0x1020` |
| --- | --- | --- |
| Apple's original | `0x1f0003ff` (on, as on iPhOmarchy's phone) | all `0x00000000` |
| `PWRG=0` (power gating off) | `0x1f0003ff` | all `0x00000000` |

So the GFX domain itself switches on fine from the main CPU, and with it on
we are where iPhOmarchy is: the GPU coprocessor's gate mirrors read 0.
Turning the PMP's power gating off does not open it. A short RCU stall
report in the second boot came from printing kernel messages to the slow
serial console, not from the patch.

## PMP firmware: what we know (reverse engineering, 2026-11-17)

Our build, `RTKit-2062.100.81`, linked at `0x01000000`; addresses below are
PMP addresses (file offset + `0x01000000`). Apple's code is not in git; the
analysis runs on `.cache/pmp/pmp-t8015.orig.bin` with capstone.

- **Switch table** (file `0x17c68`): entries of {tag (4CC, byte-reversed),
  u32 size, value}; the start-up code (`0x01012d50`) copies `value` with
  `memcpy(dst, tag + 8, size)` into a global struct at `0x0101ed40` (DART
  `+0x18`, DOCK `+0x1c`, PWRG `+0x20`, NRGD `+0x24`, PMON `+0x28`, PMUT
  `+0x2c`, SMPL `+0x30`, ...). Apple's defaults: `DOCK=0`, `PWRG=1`,
  `CLKG=1`. Switches without a pointer to their tag (CLKG, DBUG, NRGS, ...)
  are never read. iPhOmarchy's notes use the shifted reading too.
- **Config block** at `0x01016ce8`, empty in the image; iOS's PMP driver
  (`AppleT8015PMPFirmware`, properties `pmp-dock-fifo`, `pmp-power-gating`,
  ...) presumably fills it and the switches before starting the PMP. Start-up
  forces DOCK off when `cfg+0x18` is 0, and PMON/PMUT when `cfg+0x2c`/`+0x30`
  are 0. **DOCK is not the PMGR dock FIFO**, though: the only code it gates
  (`0x010026e0`, called from the message dispatcher) sends 32-byte trace
  records for event codes `>= 0x86b00000` to a channel object from
  `cfg+0x1c` (Apple's DockChannel debug output). Off under Linux, it only
  silences tracing. (An earlier note here guessed otherwise.)
- **Run-time registry** at `0x01017284` (count 8, slot array `0x01017264`,
  empty in the image), the same layout iPhOmarchy found in their build. Its
  users are RTKit's generic service code; the slots are filled at run time.
- **Static register map** (driver objects in `.data`, `{vtable, phys, size,
  ...}`): PMGR `0x232000000` + `0xd8000` (including the `0x9c000` block the
  main CPU cannot read), PMP's own blocks, per-core and per-cluster CPU
  blocks, four memory-controller-like blocks, a 256 MB window at
  `0x200000000`. No `pmgr_mini` (`0x235200000`) and no GPU block address
  anywhere in the code.
- **PMGR driver** (vtable `0x010132ac`): a table of 11 domains (`0x010127ec`,
  {id, run-time register, power-state register, gate-config register}); GFX
  is PMP id `0x57`: power state `+0x80338` (what `gfx-power` writes) and
  gate config `+0x9c1b0` (bit 31 on/off, bits 29:28 a 2-bit field). The
  run-time column is only used after a registry is loaded.
- `!clg: %08x` is the log of a memory-mapping handler ("crash log"
  probably), not clock gating.

## iOS side (reverse engineering, 2026-11-17)

Source: the iOS 16.7.16 IPSW for iPhone10,3/10,6 (the one Orchard's recipe
uses), read with HTTP range requests: `kernelcache.release.iphone10b`
(LZFSE, decompressed with macOS's libcompression; one arm64 slice,
prelinked, 239 kexts) and `Firmware/all_flash/DeviceTree.d221ap.im4p` (our
board's device tree). Neither is committed; `scripts/host/ios-files.py`
fetches both into `.cache/ios/`.

- Kexts involved: `AGXG10P`, `AGXFirmwareKextG10PRTBuddy` (GPU firmware),
  `AppleT8015PMPFirmware`, `ApplePMP`, `ApplePMGR`, `AppleT8015PMGR`.
- **`AppleT8015PMPFirmware` patches named variables into the PMP image**
  before starting it ("RTBuddyPatchBay"), from the PMP node's properties
  (`pmp-dock-fifo`, `pmp-power-gating`, `pmp-clock-gating`,
  `pmp-dram-energy`, `pmp-pmon`, `pmp-trace`, ...) and from `/chosen`
  (`board-id`, DRAM vendor and capacity). That is why the switch table and
  the config block are empty in the raw image Linux loads.
- **`ApplePMGR` has a "dashboard + doorbell" path for virtual devices**:
  `_pmpWriteDashBoardSetVirtualDeviceState(DeviceID, ...)`,
  `_pmpWriteDashBoard`, `_ringPMPDoorbell(type, index, data)`. The doorbell
  writes its data to PMGR scratch registers (`PMGR + 0xb8000 + 4 * slot`)
  and then sets a bit in register map 7, `PMP_EXT_SW_GEN` (bit
  `doorbell % 32` of word `doorbell / 32`; doorbell `0x10 + index`,
  `0x20 + index` or `0x30 + index` by type). Register map numbering, from
  the driver's name table: 0 PMGR, 1 MINI, 2 PMGR_SOC_EAST, 3
  PMGR_SOC_SOUTH, 4 MPMGR_AON, 5 MPMGR, 6 AGX_PMGR, 7 PMP_EXT_SW_GEN, 8
  PTS_PTD, 9 ACC_PWRCTL, ...
- **But this looks like the PMP v2 path**: the driver branches on a PMP
  version field (`>= 2`), and the iPhone X's device tree has none of the v2
  properties (`ptd-update-reg-index`, `pio-reg-index`); Linux binds our PMP
  as `t8015-pmp-v1`. So on our phone the v1 path handles virtual devices
  (next item).
- **The v1 path, end to end** (iOS 16.7.16 addresses):
  1. `ApplePMGR::_enableDeviceGated` (`0xfffffff005678358`...): for each
     device in the request whose device-data flags have bit `0x02`, it calls
     `_pmpCommand(this, cmd, {device id, enable})` (`0xfffffff00566bb50`)
     with **cmd 15 if flag `0x80` (virtual) is set**, else cmd 14.
  2. `_pmpCommand`: PMP mode 1 (v1) passes `(cmd, args)` to the object at
     `this+0x1a8` (ApplePMP's control function); mode 2 uses the dashboard.
  3. `ApplePMP`'s command switch (`0xfffffff0060fc140`, byte table
     `0xfffffff0050ea5bf`): cmd 15 sends **PM command 8**, cmd 14 PM command
     0xe, both as `_sendPMCommand(cmd, domain 0, device 0, device id,
     enable)`; cmd 13 sends PM command 4 per domain.
  4. `ApplePMP::_sendPMCommand` (`0xfffffff0060fc94c`) packs
     `(1 << 53) | (cmd << 44) | (domain << 40) | (device << 32) | (x << 16) | y`
     and waits for an ack with `cmd + 1` in bits 51:44 and domain/device
     echoed. So iOS turns GFX-KF on with **`0x0020800000950001`** (GFX-SGX
     `0x0020800000940001`, GFX-BUSY `0x00208000007b0001`).
  5. The PMP firmware (our build) dispatches on bits 51:44 at `0x01003734`;
     key 8's handler (`0x010037ac`) drops the message unless a ready flag
     (`0x0101edc0 + 0x28`) is set, looks the id up in a device table
     (`0x0100432c`: count at `+0x11c`, 80-byte entries at `+0x120`, id as
     `u16` at entry `+0xa`, table at `g->[0x5c]`), sets the device's state
     (`0x0100487c`, `0x0100483c`) and acks with key 9.
  6. **The device table is the PMP's own, static**: start-up
     (`0x010121c0`) points it at 11 entries in the image (`0x01012418`):
     CPU, ECPU, PCPU, **GPU** (type 4, id 0), ISP (24), DISP (28), VENC
     (27), VDEC (176), JPEG (144), MSR (25), SEP (127). These are energy and
     performance domains; ids are Apple's device-tree ids. GFX-KF (149),
     GFX-SGX (148) and GFX-BUSY (123) are not in it, so key 8 for them finds
     nothing and only acks, and the handler skips "on" for the GPU entry.
  7. The memory-init handshake (`ApplePMP::_messageHandler`): the PMP sends
     type 0 / sub 0; iOS allocates a `0xE400`-byte buffer, zeroes it (fills
     `+0x2000` with `energy-model-dram-configs` only when DRAM energy is
     on), replies `(1 << 48) | physical address`; the PMP answers type 0 /
     sub 2 and iOS is ready (state 2). PM commands are type 2 (`1 << 53`).

  **Conclusion: in iOS (PMP v1) the PMP does not switch the GPU's virtual
  gates.** Enabling GFX-KF marks the virtual device on in `ApplePMGR`
  (its parent GFX domain is a normal PMGR domain, which we already switch on)
  and notifies the PMP's energy accounting. The premise that the PMP owns a
  gate that keeps the coprocessor dark, which iPhOmarchy's work and our
  experiment 1 assumed, does not hold.

  iPhOmarchy's experiments used Apple's other packing (`cmd << 48`), which
  puts the command outside bits 51:44, and their notes do not show key 8 sent
  with the device id in bits 31:16.
- Our device tree's PMGR node has 32 `reg` windows (`reg[0]` PMGR
  `0x232000000`, `reg[1]` MINI `0x235200000`, `reg[17]` `0x23230c000` in
  the PMP block, `reg[19..31]` the 13 bridges), `pmp = 1`,
  `pmgr-dock-fifo-agent = 1`, `pmgr-dock-fifo-channel = 3`,
  `function-pmp_control`.

## How iOS starts the GPU coprocessor (2026-11-17)

From the kernelcache's IOKit matching: `iop-gfx,t8015` binds
**`AppleA7IOPV4GFX`** (kext `AppleA7IOP`). `AppleA7IOPV2GFX`, the generation
Orchard's A10 driver mirrors, only matches `iop-gfx,s8000/t8010/t8011`. On
the A11 the PMP is `AppleA7IOPV4PMP` and other coprocessors `AppleA7IOPV4`.

`AppleA7IOPV4GFX` overrides little of `AppleA7IOPV4` (vtable compare):
`initialize` maps `gfx-kf`'s second window (the Fender), `_mapFirmware`
writes the Fender copy of the firmware window (`+0x200c..+0x2020`) and then
the V4 coprocessor copy (`+0x08..+0x30`, enable `+0x38 = 1`): both identical
to Orchard's A10 layout. The run method is the Fender run bit
(`+0x2048` bit 0), as on the A10.

`AppleA7IOP::startCPUWithOptions` (`0xfffffff00575f738`), in order:
power/clock gates through the provider (for GFX-KF the PMGR virtual-device
path, i.e. bookkeeping); platform function `setActive(1)`; `_mapFirmware`;
mark running; enable the outbox interrupt (coprocessor `+0x810c` bit 0);
**timebase sync** when `force-timebase-sync` is set (`gfx-kf` has it):
clear `+0x80c` bit 1, write the 64-bit time to `+0x10030/+0x10038`, set bit 1;
then run (Fender `+0x2048` bit 0).

**The V4 mailbox is at coprocessor + `0x8000`**: the V4 code reads
`+0x8000`, `+0x8100` and `+0x810c`, the same arrangement as the PMP, whose
mailbox Linux drives at `0x232308000` (= `0x232300000 + 0x8000`,
`apple,t8015-asc-mailbox`). For the GPU that is **`0x204d28000`**.
iPhOmarchy's node uses the A10 layout instead: coprocessor + `0x4000`,
`apple,t8010-a7iop-mailbox`, and maps the ADT interrupts `[260, 259, 262,
261]` to the names in that order. By analogy with the PMP's working node
(ADT `[230, 229, 232, 231]` -> send-empty 229, send-not-empty 230,
recv-empty 231, recv-not-empty 232), the GPU's should be send-empty 259,
send-not-empty 260, recv-empty 261, recv-not-empty 262. A wrong mailbox block
explains "the mailbox is dark" and no RTKit HELLO without any power gate.

Our `gfx-kf` node has no
`function-device_reset`, no `auto-boot`; `sgx` has
`meta-sw-interrupt = {0x232104020, 0x2321040a0, 8}` and `has-kf = 1`.

V4 mailbox register use (V4 vtable methods): control `+0x8108`/`+0x810c`,
send `+0x8800`, receive `+0x8830`, status `+0x8000`/`+0x8100`: exactly the
offsets of Linux's `apple,t8015-asc-mailbox` driver with base
**`0x204d28000`** (one more method reads `+0x410c`).

Read-only check on the phone (2026-11-17, Apple's PMP firmware, GFX switched
on with `gfx-power on`):

| Address | Value | Meaning |
| --- | --- | --- |
| `0x204d28108` / `0x204d2810c` (V4 mailbox control) | `0x00020001` / `0x00020001` | empty, pointers 0: a live, unused mailbox |
| `0x204d24108` / `0x204d2410c` (A10 location) | `0x00020001` / `0x00020001` | answers too |
| `0x232308108` / `0x23230810c` (PMP mailbox, in use) | `0x00027701` / `0x00024401` | same format, with traffic |
| coprocessor `+0x40`, `+0x48`, `+0x80c` | `0x00030000`, `0x79`, `0x2` | block answers |
| Fender window `+0x200c..+0x2020`, run `+0x2048` | all 0 | nobody started it |

So with only the GFX domain on, the coprocessor's registers and its V4
mailbox are alive. Nothing here looks gated or unpowered.

## Experiment 2: boot the GPU firmware (done: phase 2 reached)

- `scripts/host/gpu-firmware.py` extracts the GPU firmware from
  `.cache/ios/kernelcache.macho` (`AGXFirmwareKextG10PRTBuddy`, `__const`
  after `\0Release\0`, `0x5d320` bytes, ARM reset vector `0xea000006`)
  into `firmware/apple/gfx-t8015.bin`.
- `kernel/phase1-patches/0001-...` adds `drivers/soc/apple/xdroid-gfx-kf.c`
  and, in `t8015.dtsi`, the GPU mailbox node (`0x204d28000`,
  `apple,t8015-asc-mailbox`, interrupts 259/260/261/262) and a test node.
  The driver sets up RTKit, copies the firmware into a 1 MiB DMA window at
  coprocessor address 0, programs the window (Fender and coprocessor), syncs
  the timebase, sets the Fender run bit and calls `apple_rtkit_boot()`.
  RTKit buffers are carved from the window, as on the A10. It maps the
  coprocessor window without claiming it (the mailbox lies inside it), and
  does nothing unless booted with `xdroid_gfx_kf.enable=1`.
- `build-bootchain.sh` now applies `kernel/phase1-patches` with `git am`
  (re-applied when they change); `kernel/d221.config` enables the driver.
- Verified: the patch applies to the pinned Hoolock files; the RTKit
  callbacks and the counter helper match the Hoolock 7.2 headers. Not
  compiled yet (no Linux toolchain on the Mac). (Compiled and booted on
  2026-11-17: the result follows.)

**Result (2026-11-17, kernel `7.2.0-gaf189abb84c2` with the patch, Apple's
PMP firmware, `xdroid_gfx_kf.enable=1`): the GPU coprocessor boots.**

```
gfx-kf at probe: iop+0x40 0x30000 +0x48 0x79 +0x80c 0x2, fender+0x1000 0x0 +0x2048 0x0
gfx-kf: apple/gfx-t8015.bin (381728 bytes) in window 0x0000000802100000
gfx-kf after run: iop+0x40 0x30000 +0x48 0x78 +0x80c 0x2, fender+0x1000 0x0 +0x2048 0x1
RTKit: Initializing (protocol version 12)
gfx-kf: firmware asks for 0x2000 bytes at 0x0000000000000000
gfx-kf after boot: iop+0x40 0xf0401 +0x48 0x6f +0x80c 0x60000003, fender+0x1000 0x0 +0x2048 0x1
gfx-kf: RTKit boot done, the GPU coprocessor is running
```

HELLO, endpoint map and power acknowledgement arrive about 40 ms after the
run bit; the firmware requests a 0x2000-byte buffer (carved from the
window). After 20 s: no crash, the mailbox control words read `0x00026601`
(traffic, like the PMP's), the GFX domain is on and held by the driver. The
Fender power state stays 0: the GPU core only powers up once the firmware is
initialised and asked to (phase 3).
(Experiment 3, next: the running firmware is enough, before any init
data; the host asks the Fender for the power state.)

So none of the PMP work was needed: the GFX power domain from the main CPU,
the V4 mailbox at coprocessor + `0x8000`, and the A10's window and run bit
are enough. iPhOmarchy's dark mailbox came from the A10 (V2) mailbox layout.

## Experiment 3: GPU endpoints and Fender power

`kernel/phase1-patches/0002-...`: after the handshake the test driver starts
the endpoints the A10 firmware uses (init `0x20`, doorbell `0x21`) and logs
whether they exist. With `xdroid_gfx_kf.fender_state=N` it asks the Fender
for power state N (`0x10 | N` to `+0x1000`, wait up to 100 ms for the low 5
bits, as on the A10) and, only if that is reached, logs the first `0x30`
bytes of the GPU core (RGX, `0x204000000`; on the A10 revision at `+0x18`,
core id at `+0x20`). iPhOmarchy saw "state 1 accepted, ack/sequencer dead"
while the coprocessor was not running; now it is.

Boot arguments for the run: `xdroid_gfx_kf.enable=1
xdroid_gfx_kf.fender_state=1 apple_rtkit.dyndbg=+p` (the last one makes
RTKit log `Discovered endpoint 0x..` for every endpoint the firmware has).

### Result (2026-11-18): endpoints up, GPU core powered

```
RTKit: received endpoint bitmap 0x3 with base 0x0    (system endpoints 0x00, 0x01)
RTKit: received endpoint bitmap 0x3 with base 0x1    (0x20, 0x21)
gfx-kf: start endpoint 0x20: 0
gfx-kf: start endpoint 0x21: 0
gfx-kf: Fender state before request: 0x0
gfx-kf: Fender state 1 reached (0x1)
gfx-kf: rgx+0x10: 00000000 00000000 000007e1 00000000
```

- The A11 firmware has exactly the A10's application endpoints, init
  `0x20` and doorbell `0x21`, and only system endpoints 0 and 1 (no syslog
  or crashlog endpoint). Both start without error; the firmware sends nothing
  on them by itself (it waits for the host's init data, as on the A10).
- The Fender takes power state 1 within the 100 ms poll, so the "dead
  sequencer" iPhOmarchy saw was the coprocessor not running. Minutes later it
  still reads 1, the GFX domain `0x1f0003ff`, no crash.
- The GPU core's window (`0x204000000`) is readable without a bus error. In
  its first KiB only `+0x18` is nonzero: `0x000007e1` (the A10's revision
  register). Everything else, including `+0x00` (clock control on Rogue), is
  0; most likely the core's clocks are still gated, which on the A10 the
  firmware sets up during init. Reading further while state 1 holds is safe
  with `regread 0x204000000 <n>` after checking `regread 0x204d01000 1` is 1.

Next (phase 3 proper): the G10P init data sent on endpoint `0x20`, then a
first job. (Done 2026-11-18: lab sessions 3 and 5 below.)

## Phase 3: the init data

On the A10, `pvr_apple_layout.c` builds everything the firmware needs from
scratch: an init page in the window, memory descriptors that map a heap at
firmware VA `0x100000`, and in that heap the main context X, the device
context P, the MMU context table T and the rings. iPhOmarchy's offline work
on the A11 firmware (`GPU-WIP/kb/A11-GPU-G10P-LAYOUT.md`) shows the same
skeleton with different contents: X is far larger, P moved to `X+0xfc`, the
init page shrank to `0x98` bytes. So the A10 layout cannot be reused field
for field.

### Init data from the iOS side

AGXG10P (iOS 16.7.16 kernelcache) sends the init message at
`0xfffffff006b8d5c4`: `0x81 << 48 | phys(this+0x1040)` through RTBuddy, the
same message the A10 driver sends. The page is filled at
`0xfffffff006b81a20`:

| init + | iOS writes | A10 driver | firmware (0x19318) |
| --- | --- | --- | --- |
| `0x00` | `0x00980600c1006ab0`: 16-bit sizes `0x6ab0` (X: the firmware touches X up to `+0x6aa5`), `0xc100` (T?), `0x600`, `0x98` (this page) | 0 | not checked by the handler |
| `0x08` | phys of `this+0x1048` | phys of an empty sequence program | |
| `0x18` | firmware VA of `this+0x288` (X) | X | X |
| `0x1c` | firmware VA of `this+0x300` (T) | T | T |
| `0x20` | firmware VA of `this+0x1098` | (none) | stored to fw `0x8e154`: the mapping-ring control |
| `0x24..0x8b` | 0x68 bytes copied from a configuration object (`[[this+0x1f0]+0x26a0]+0x18`) | 0 | read (iPhOmarchy: byte triples and word pairs) |
| `0x8c` | phys of `this+0x1050` (descriptor page) | descriptor page | mapped, `0x4000` bytes |
| `0x94` | descriptor count (set elsewhere) | 2 | loop over 16-byte descriptors |

The same function then fills `this+0x270` (P, the device context) at
`+0x880`, `+0x978`, `+0x163c..+0x168c`. The firmware copies `0x98` bytes to
its own RAM (`0x8e158`), maps the descriptors, then calls `0x15cf2`, which
reads P (`X+0xfc`) and P's I/O table at `+0x640` (as on the A10: Fender
first, RGX at entry 3).

### The lab (patch 0003, `scripts/host/gpu-lab.py`)

Working the layout out by rebuilding the kernel and rebooting for every
guess would take hundreds of boots. Instead the test driver got a lab
interface: a 4 MiB heap, and debugfs files to write words into the window
and the heap, send raw messages, request Fender states and restart the
firmware from a fresh image. Firmware messages and crash logs (RTKit
endpoint 1, which this firmware has) go to the kernel log, and the
firmware's own RAM is part of the window, so after every attempt we can read
what it copied, what it wrote and where it stopped. `gpu-lab.py` drives this
from the Mac over the serial console:

```
gpu-lab.py info              addresses and state
gpu-lab.py fender 1          GPU core on
gpu-lab.py init              write layout_g10p() and send the init message
gpu-lab.py log               what the firmware answered
gpu-lab.py dump win 0x8e000 0x1000
gpu-lab.py restart           fresh firmware, keep the heap
```

`layout_g10p()` version 0 is the iOS init page above with X, T and the ring
control as zeroed heap pages, X+0xfc pointing to P, and P's I/O table as on
the A10 with the A11's Fender (`0x204d00000`) and RGX (`0x204000000`). It
will be wrong; the point is to see what the firmware does with it, then add
what it trips over.

Boot arguments for the lab: `xdroid_gfx_kf.enable=1 xdroid_gfx_kf.fender_state=1
apple_rtkit.dyndbg=+p`, and `cma=160M` since the heap grew to 64 MiB
(2026-11-22): it is allocated from CMA, and with the default 32 MiB pool the
driver's probe fails with -12 and `/sys/kernel/debug/gfx-kf` is missing.

### Lab session 1 (2026-11-18): the lab works, init is not picked up

- The lab works end to end: `info`, Fender power, writes into window and
  heap, raw messages, and **firmware restart without reboot** (fresh RTKit
  handshake each time). `gpu-lab.py fetch` copies firmware RAM to the Mac
  (about 6 KiB/s).
- Init layout v0 sent (`0x0081000802198000`): no answer, no crash, and the
  firmware's copy of the init page (`0x8e158`) stays zero. A RAM diff
  before/after the message shows the firmware's RTKit receiving it (a task
  stack around `0x8d980` changes), but no task takes it: the GPU main task
  (`0x1cb42`, which creates `agx_background` and then blocks in the init
  handler `0x19318` on endpoint 0x20) has not got that far.
- Where the main task is: its second setup call (`0x1cd42`) would set
  `0x8e777 = 1`; it is 0. A task record at `0x89400` (saved SP `0x33f88`)
  and its live stack (`0x33f40`) show the boot thread still inside its
  first call, the platform setup `0x2eacc` (state 1, called through the
  table at `0x31000` from `0x15e6a`), which reads the image's tagged
  settings table at `0x5d000` (tags `STKG`, `RTSZ`=0x8f000, `DSRL`, `DSVS`,
  `DSCL`, `DSZS`, `DSZL`, `TUNS`, `TUNZ`, `RTTO`, `McRA`=0x400000, `SOC_`,
  `SOCR`, `CpAd`, `WrAd`, `DEVf`, `CNlk`, ...; packed {tag, size, value}).
  The stack changes between snapshots, so it is running (looping or
  waiting with a timeout), not dead.
- Firmware memory map seen so far: mode stacks `0x34000-0x37000`, page
  tables `0x38000-0x3c000` (identity for the image, one page mapped to
  coprocessor address `0x32108000`, outside our window), runtime data
  `0x89000-0x8f000`.

Next: find what `0x2eacc` state 1 waits for (a settings tag the host is
expected to fill, a register, or the AP's timebase), make it pass, then
resend init.
(Answered in sessions 2 and 3: `0x2eacc` state 1 is the firmware's RTKit
bring-up and it returns; the main task was already waiting for the init
message. The message was taken, but RAM snapshots miss the firmware's
recent writes, and the firmware never came back from mapping a 4 MiB heap.)

### Lab session 2 (2026-11-18): the firmware's state is not all in the window

- Every byte of the window was read back: the firmware writes only its own
  data segment (mode stacks, page tables at `0x38000`, runtime data at
  `0x89000-0x8f000`) and the RTKit buffer. Its task records (not even
  `rtk_ep_work`'s, which must exist) and message queues are not there; the
  init message's words appear nowhere. The firmware heap lives in memory
  outside the window, so RAM snapshots cannot show where the main task
  waits. The IRQ stack (`0x34fe4..0x35000`, saved by the vector table at
  `0x10e0`) is constant over 40 samples: the firmware is idle.
- Settings table at `0x5d000` (packed {tag, size, value}): `STKG` 0xaff,
  `RTSZ` 0x8f000, `DSRL`, `DSVS`, `DSCL`, `DSZS`, `DSZL`, `TUNS`, `TUNZ`,
  `RTTO`, `McRA` 0x400000, `SOC_`/`SOCR` all ones, `CpAd`, `WrAd`, `DEVf`,
  `NClk` 0x16e3600 (24 MHz). `WrAd` would override the coprocessor's
  register base, but the image's own default (object at `0x37598`) already
  has `0x204d20000` (+ RGX `0x204000000`), so it is not the blocker.
- The main task's platform call (`0x2eacc` state 1) is the firmware's RTKit
  bring-up: it creates `rtk_ep_work`, registers the endpoints and returns
  through `0x2efd6`; tasks created in the firmware: `power`,
  `agx_background`, `agx_recovery`, `agx_interrupt`, `agx_power`,
  `agx_sampler`, `rtk_ep_work`.

Patch 0004 lets the lab patch the image that restart loads (`fwpoke`,
`fwreset`), and `gpu-lab.py probe ADDR...` plants a Thumb `udf` at each
address in turn: a crash (with RTKit's crash log) means the firmware got
there. Checkpoints along the main task:

| address | after |
| --- | --- |
| `0x1cb48` | main task entry (sanity check) |
| `0x15e6c` | the RTKit bring-up `0x2eacc` returned |
| `0x15ee4` | the `power` task was created |
| `0x1cb4c` | first setup call `0x15e4e` returned |
| `0x1cb52`, `0x1cb56`, `0x1cb5a` | `0x1cd42`, `0x29190`, `0x1cd94` |
| `0x1cb74` | `agx_background` created |
| `0x19332` | init handler, just before it waits on endpoint 0x20 |

The first one not reached (with the one before it reached) brackets the
wait.

### Lab session 3 (2026-11-18): the firmware accepts init

Crash checkpoints (patch 0004, `gpu-lab.py probe`) work; three lessons made
them reliable:

- A crashed coprocessor only comes back after a GFX power-domain cycle
  (`gfx-power off/on`); `probe`, `try` and `restart` do that first. RTKit
  then reports the old firmware as "crashed" with an empty log: only a
  crash log with a register section (`Cgra`) whose PC is the checkpoint
  counts.
- The crash dumps fill the kernel log buffer, so `probe` finds its output
  after a marker written to `/dev/kmsg` (`dmesg -n 1` keeps them off the
  serial console).
- The coprocessor has a write-back data cache: RAM snapshots miss what the
  firmware wrote recently (its copy of the init page, task records). Crash
  logs and the uncached heap mapping are reliable.

What the checkpoints showed: the main task reaches the init handler
(`0x19318`) early and waits on endpoint 0x20; our message arrives, the type
check passes, the page is mapped and copied, the descriptor page mapped.
With the heap mapped as 4 MiB from VA `0x100000` the firmware never came
back from mapping it; `0xe0000` bytes (`0x100000-0x1e0000`, below the
firmware's own page-table mapping at `0x1f0000`) map fine. The handler then
runs to its end (`0x19942`). After that, each crash named the next field
(`gpu-lab.py try` prints registers and call stack):

| crash | cause | layout fix |
| --- | --- | --- |
| `0xba62` from main `0x1cc04` | `X+0xf4` is null (read as a structure) | zeroed page at `X+0xf4` (and `X+0xf8`, its A10 partner) |
| `0x6da0` (pending-work check `0x6d94`) | 13 rings at `X+0x00..+0x60`, 8 bytes each: `[0]` an index block compared at `+0x00`/`+0x20` | index blocks (0x40 bytes each) and a page per ring at `[4]` |
| `0x241ce` in a firmware task (handler table `0x2fd14`) | `X+0xec` is a large state object (`+0x10`, `+0x54`, `+0x40b8`) | 0x5000 zeroed bytes; pages for `X+0xe0/e4/e8/f0` too |

**With that, init goes through and the firmware stays up** (RTKit running,
Fender state 1, no messages). It writes into our structures:

- P's I/O table: firmware VAs at entry `+0x8` for entries 0 (Fender,
  `0xc0d00000`), 2 (`0xc2041000`), 5 (`0xc2021000`) and 6 (`0xc2001000`);
- T `+0x9170` = 1 and T `+0xb188` = 1 (the main task writes the latter via
  `0x8e424`, the firmware's T pointer);
- `X+0xf4`'s page `+0` = 1, and `X+0xec`'s object `+0x10` = 4 (the state
  the task stores).

Next: what the host is told (the A10 polls a ready flag), the GPU MMU root
(`P+0x162c`/`+0x1630`, copied to firmware `0x327e0` after init), the I/O
table entries we only guessed (RGX at entry 3 got no VA), then the queues
for a first job.
(The MMU root and the queues: sessions 4 and 5. What the host is told: the
word T `+0xb188` above; the kernel driver waits for it after the init
message, `HEAP_T_INIT_DONE` in `kernel/powervr-t8015/pvr_apple.c`. The
kernel's layout keeps RGX at entry 3, `GFX_IO_RGX` in
`kernel/gfx/xdroid-gfx-layout.h`.)

### Lab session 4 (2026-11-18): doorbell, GPU MMU root, work rings

`gpu-lab.py try` now takes `--poke 'heap OFF VALUE'` (before init; `VA+OFF`
and `HEAP+OFF` expand to the heap's firmware VA / physical address) and
`--then 'LAB COMMAND'` (after init), and retries the restart (a late power
acknowledgement from the old firmware can fail the first boot).

- **Doorbell** (`send 0x21 0x83000000000000`, the A10's kick) wakes the main
  task. It first drains the **mapping-update ring** (`init+0x20` -> control
  block: `[0]` index block, consumer `+0x00`, producer `+0x10`, 8-bit; `[4]`
  256 entries of 16 bytes in the memory-descriptor format, flag bit 0 =
  map/unmap; consumer `0x1999c`).
- Then the GPU power-up path (`0x1c4xx`) programs the **GPU MMU**: `T+0x914c`
  points to 64-bit page-table roots per context, `T+0x9150..` are bitmasks
  of valid contexts; for each, the firmware writes the context number to GPU
  `+0x17030` and `root >> 12` to `+0x17038` (`0x19abe`). Verified on the
  phone: GPU register `0x204017038` reads `0x00802500`, our root page
  (`heap + 0x100000`). The layout gives context 0 an empty 16 KiB root.
- After a kick the firmware also writes X `+0x69ac` = 1, X `+0x69c4` =
  `0xabcdabcd`, and fills the `X+0xec` state object up to `+0x4190`
  (timestamps at `+0x40d8`/`+0x4100`, `+0x40dc` = 6).
- **Work rings** (13 at `X+8k`): index block `+0x00` is the firmware's
  consumer, `+0x20` the host's producer; entries are 0x20 bytes. A
  non-empty ring is processed straight after init, no kick needed
  (`0x2167c`, from main via `0x1da4a`). Entry: `+0x04` queue pointer Q,
  `+0x08` a value copied to `Q+0x18` and `[Q+0]+0x30`, `+0x0c` (byte) an id
  passed to the scheduler `0x147de`. Q: `+0x00` queue state pointer,
  `+0x84` status block pointer (the firmware sets its byte `+2` to 4),
  `+0x20`/`+0x38`/`+0x50`/`+0x7c` read, `+0x64` set to 1.
- Current stop: with ring 0 entry 0 -> Q (scratch `0x80000`), Q+0x84 ->
  `0x81000`, Q+0 -> `0x82000`, the scheduler (`0x147de` -> `0x129b0`)
  crashes at `0x12a66` on a null per-id object:

```
gpu-lab.py try --poke "heap 0x32020 0x1" --poke "heap 0x33004 VA+0x80000" \
  --poke "heap 0x80084 VA+0x81000" --poke "heap 0x80000 VA+0x82000"
```

Next: where the scheduler finds that object (tables at fw `0x69538`), then
the queue's command ring and a command that completes without touching the
hardware (the A10 has such a "skip" job), which proves the submission path.
(Done in session 5: a command binds the slot, and the type-4 stamp wait
completes without the hardware.)

### Lab session 5 (2026-11-18): the first command completes

**`gpu-lab.py try --job wait0`**: one queue on work ring 0 with one type-4
command (wait until a stamp reaches 0, already true). The firmware takes the
ring entry, binds the queue to scheduler slot 0, processes the command and
reports it done: ring 0 consumer `+0x00` = 1 (and `+0x10` = 1), queue
consumer `Q+0x10` = 1 = `Q+0x18`, `Q+0x14` = `Q+0x50` = 1, the queue
state's `+0x30` = 1, status block `+0x0` = `0x00040000`, `+0x4` = `0x14`,
`+0xc` = `0x00010000`. No crash. The GPU core itself is not involved yet.

The submission format as far as known:

| structure | field | meaning |
| --- | --- | --- |
| work ring k (`X+8k`) | `[0]` index block | `+0x00` firmware consumer, `+0x10` second firmware index, `+0x20` host producer |
| | `[4]` entries | 0x20 bytes each |
| ring entry | `+0x04` | queue Q |
| | `+0x08` | Q's new command write index (equal to Q's consumer: nothing to do, and the scheduler then crashes on an unbound slot) |
| | `+0x0c` (byte) | scheduler slot / engine id |
| queue Q | `+0x00` | queue state (`+0x30` gets the write index, `+0x50` ring size, 256) |
| | `+0x04` | command ring: 32-bit pointers to commands |
| | `+0x10`, `+0x14`, `+0x18` | consumer, ?, write index (firmware) |
| | `+0x84` | status block (byte `+2` = 4 while running) |
| | `+0x20`, `+0x38` (bytes), `+0x0c` | copied into the scheduler slot at bind (`0x124de`) |
| command | `+0x00` | type (dispatch `0x14cce`) |

Command types by the size the firmware cleans: 0 = `0x5b0` (A10 geometry
`0x600`), 1 = `0x900` (A10 fragment `0x908`), 2 = `0x630`, 3 = `0x2c0` (A10
compute `0x2c8`, also type 3), 4 = `0x1c`, 5 = `0x14`, 6 = `0x1c`, 7 =
`0x40`, 8 = none (skipped), 9 = `0x44`. Type 4 is a stamp wait: `+0x04`
stamp address, `+0x08` target, `+0x0c` `0x80` = no further dependency,
`+0x10` bits 8-14 go to the slot bind; a no-op (type 8) alone leaves the
slot unbound and the scheduler crashes (`0x12a66`).

Lab reliability: the lab's reset is now **unbinding and rebinding the
driver** (the domain powers down on unbind, probe boots fresh firmware).
`restart` after a failed boot is poisoned: RTKit still thinks the firmware
runs, sends its shutdown request to the stopped coprocessor, and the next
boot acknowledges that stale request (AP state 0x10) and fails. `try`
rebinds; `probe` rebinds, patches the image, rewrites the layout
(`--send`) and does a clean restart of the live firmware.

Next: the compute command (type 3, `0x2c0` bytes; the A10's is `0x2c8` with
a microsequence of StartCompute/WaitIRQ/FinalizeCompute/End) with a GPU
program that only halts, and a completion stamp the host can read. That
needs the GPU page tables (context 0 root at `heap + 0x100000`) to map the
command data.
(Done: the command in sessions 6-11, the page tables and the shader in
sessions 12 and 13, 2026-11-19.)

### Lab session 6 (2026-11-18): compute command, and a wedged Fender

- `gpu-lab.py try --job compute0` (type-3 command, zeroed): the type-3 path
  (`0x14eca`) binds the slot with the command's `+0x274` and `+0x278` (byte),
  then the firmware starts the GPU power-up path (`0x1c594` -> `0x12dc` ->
  `0x26608`), which touches GPU core registers. With the core unpowered that
  is a data abort (mode `0x17`): the compute path can only be mapped with a
  working Fender.
- **The Fender wedged**: after a rebind (domain cut by unbind) done while the
  GPU core was on (Fender state 1, firmware alive), every power request
  (even state 0) stays pending at `0x11`, at probe and after further
  rebinds; the PMP's GPU gates (`0x235280000`, `+8`) still read on
  (`0x1f0000ff`). Only a phone reboot clears it. `rebind` now requests
  Fender state 0 through the firmware before unbinding.
  (The kernel driver keeps to this: it asks for Fender state 0 before the
  domain may go off, and keeps the domain on if the state is not reached.
  GPU-DRIVER.md K4m, POWER.md "GPU idle power".)

Next after the reboot: `try --job compute0` with the core powered, then
follow the compute command's fields as before.

### Lab session 7 (2026-11-18): toward the compute command

After a phone reboot (the wedged Fender cleared) the GPU core powers up
again. Note for later reboots: `console.py wait` can answer from the *old*
Linux shell before the phone is restarted; check `/proc/uptime`.

New layout pieces (all in `layout_g10p()` / `job_wait0()`, `wait0` still
completes):

- `Q+0x0c`: scheduling entries, 128 x `0x2c` bytes (the A10's queue `+0x0c`
  too); a compute command binds slot entry `(cmd+0x274 >> 8) & 0x7f`
  through it (`0x12582`).
- MMU generations (`0x19cd4`): `T+0x9148` -> per-context generation
  (`0x400000` forces a full invalidation, as on the A10), `X+0x100` -> the
  firmware's acknowledged generations. On a difference the firmware
  invalidates that context's page-table caches (read 2026-11-23): a change
  in bits 22+ / 12-21 / 0-11 picks level 0 / 1 / 2, whose mask (fw table
  `0x2fc40`: `4` PC, `2` PD, `1` PT) `| context << 3` goes to GPU
  **`0x17020`**, polled until those bits clear (Rogue's MMU_CTRL_INVAL
  layout). The global `0x7ff` -> `0x18030` (`0x16288`) does not drop
  cached page-table entries (GPU-DRIVER.md K4b).
- **`T+0xb1bc` = 1**: the host's request to initialise the scheduler. The
  power-up path (`0x1c40a`) then installs the data-master handlers from
  `0x2f870..` (`0xc206`, `0x28fc`, `0x73e2`) and clears the flag. Without it
  the scheduler calls a null handler on the first real command.

Compute command (type 3, zeroed, `try --job compute0`/`compute-ringN`):

- On ring 0 the scheduler hands it to handler 0, which asserts:
  "AGFTADataMasterPreProcessingCallback :: Unexpected command type 3"
  (handler 0 is the geometry data master).
- Scan of rings 1-12: rings 0, 3, 6, 9 reach the geometry handler (same
  assertion); all others consume the entry (consumer index 1) without
  touching the queue, with or without a doorbell, also with the A10's
  compute entry layout (queue `+0x08`, engine `+0x0c`, head `+0x10`).
- The main loop runs an event table at `0x2fc4c` ({64-bit mask, handler,
  2 args}, 20 bytes): bits 0/1/2 -> `0x210a0(data master 0/1/2)`, plus
  handlers `0x1e4c2`, `0x1eca8`, `0x1f4be`, `0x23f38` (args 0..0x11, the
  power/state task seen in session 3), `0x24ad6`.
- `0x210a0` reads rings in groups of three (`3g`, `3g+1`, `3g+2`, each 256
  x 0x20 bytes, cache-invalidated with `0x1bdec`) and updates their
  `+0x10` indices together; the path seen so far passes handler index 0 to
  the scheduler.

Next: read `0x210a0` for how a data master and its ring are chosen (group
`g` vs ring within the group vs an entry/queue field), then put the compute
command where the compute handler (`0x28fc` or `0x73e2`) gets it.
(Done in session 8.)

### Lab session 8 (2026-11-18): the compute data master

**Ring entry `+0x00` is the data master**: 0 geometry, 1 fragment, 2
compute. `0x210a0` walks the rings in groups of three (`3g` geometry, `3g+1`
fragment, `3g+2` compute, groups = priorities; ring 12 handled first and
separately); each path checks the entry's `+0x00` before using it (compute:
`0x2174c`, must be 2) and hands the queue to the scheduler with its handler
index (0 at `0x216a8`, 1 at `0x215a0`, 2 at `0x21856`). Our zeroed entries
matched only the geometry check, which is why every ring 3g "worked" and
the others were skipped.

**`gpu-lab.py try --job compute2`**: type-3 command on ring 2 with entry
`+0x00` = 2. The compute handler (`0x73e2`) accepts command types 3, 7 and
9 and reads, for type 3:

| command field | meaning (A10 equivalent) |
| --- | --- |
| `+0x14` | context state, 0x74 bytes (A10 `+0x14` too) |
| `+0x0c`, `+0x18`/`+0x1c`, `+0x20` | more buffers passed to `0x6bf4` / cache-cleaned |
| `+0x1e8`, `+0x1ec` | microsequence pointer and size (A10: same offsets) |
| `+0x274`, `+0x278` | slot bind: bits 8-14 of `+0x274` pick the scheduling entry |
| `+0x284` | passed to `0x6bf4` |

`0x6bf4` returns at once if the context state's `+0x60` is set, else
follows a per-queue context chain `Q+0x08` -> S, `S+4` -> T2, `T2+4` -> T3.
With the context chain, a context state and a microsequence pointer, the
command **completes the pre-processing stage**: ring 2 and the queue are
consumed and the status block is written, as for `wait0`.

The microsequence is not run there. Its interpreter is `0xd694`
(called from `0xd5dc..0xd658`): opcodes are the low 6 bits of each word,
1-`0x2c` via a jump table; anything else panics with "Unknown SKU command
type %u". Op 2 (the A10's End) and op 0 (the A10's WaitIRQ) are not valid
here, and ops 11/12 (the A10's StartCompute/FinalizeCompute) are register
polls (`[GPU + (word >> 12)] & mask == value`, 32/64-bit). So the A11's
microsequences ("SKU commands") are a different, register-level program
format; our End-only sequence passed only because nothing executed it yet.

Next: what moves a pre-processed compute command to execution (the callers
of `0xd694`), then the SKU command set (which ops start the CDM, wait for
its interrupt, write the completion stamp). iOS's AGXG10P builds these
programs, so its code is the reference for the op encodings.
(Done in sessions 9-11; iOS's programs are in "iOS's own SKU programs".)

### Lab session 9 (2026-11-18): from pre-processing to the kick

Execution path for a pre-processed command, mapped with probes
(`gpu-lab.py probe ADDR --send --job compute2` now writes the job too):

- The firmware power state machine (`0x232fa`, event handler `0x23f38`)
  calls the **kick** `0xd30c` when the busy flag `0x5d574` is clear. The
  kick marks started commands (`cmd+0x860` = 1) and calls the **SKU
  interpreter** `0xd694` once per data master (0 at `0xd5dc`, 1, 2 at
  `0xd5f4`, 3), or only for data master 0 when slots of priority 0 are
  pending (`0xd652`).
- **Queue `+0x20` = data master, queue `+0x38` = priority.** At bind
  (`0x124de` -> `0x12924`) the slot's bit is set in three scheduler mask
  arrays at fw `0x68fa0`: `+0x80 + 16*dm`, `+0xc0 + 16*priority`,
  `+0x50 + 16*class` (class 2 for type-3 commands, hard-coded at
  `0x14ed8`). Priority-0 slots are only scheduled in the data-master-0
  pass and are excluded from the others, so a compute queue needs
  `Q+0x38` != 0 (job `compute2`: `Q+0x20` = 2, `Q+0x38` = 1, overridable
  with `XD_Q20`/`XD_Q38`).
- The interpreter walks three hardware channels (fw `0x5d540 + 0x70*n`,
  set up by `0xcc80`): class 1, 0 and 2 (channel 2 = compute). Channel unit
  masks come from P through the init handler: **`P+0x15f8`** per-channel
  disable bits, **`P+0x1604`** channel 0, **`P+0x1600`** channel 1,
  **`P+0x1608`** channel 2 (copied to fw `0x32758..0x32768`; also
  `P+0x15fc` -> `+0x75c`, `P+0x160c` -> `+0x76c`, `P+0x1634` -> `+0x790`).
  The layout now sets the three masks to all ones.
- With that, the interpreter finds the slot (`0x10b9c`, `0xd6e6`), but the
  scheduling-entry selector `0x144a2` (three tiers by masks at
  `0x68fa0+0x120` and `+0x20`, each calling the round-robin pick
  `0x13ac0`) returns nothing, so no SKU command is fetched (`0xda4e`).
- `0x8070` (power-up) programs GPU registers from P: `P+0x18/0x1c`,
  `P+0x50..0x74` and `P+0x350..0x374` pairs (the A11's GPU address
  windows, cf. the A10's `P+0x00..0x27`).
- The crash dumps flush the coprocessor's cache well enough to read the
  scheduler's masks from the window afterwards (not always the config
  block at `0x32000`).

Next: why `0x13ac0` rejects the slot (its exits), then the first SKU
command.
(Done in session 10.)

### Lab session 10 (2026-11-18): the firmware runs our microsequence

Two more queue fields and the slot is picked:

- **`Q+0x30` = 1**: the compute handler (`0x7780`) sets the scheduling
  entry's unit mask (`+0x28`) from the channel's word `+0x6c` (else from
  `+0x70 + 4*[Q+0x34]`, zero here).
- **`Q+0x44` = 1**: the queue's hardware unit mask (the A10's queue `+0x44`
  too). The pick `0x13ac0` requires `channel(+0x78 ^ +0x68) & Q+0x44 &
  entry+0x28` (class -> channel through the table at `0x2faac`: class 0 ->
  channel 1, 1 -> 0, 2 -> 2).

With these, the kick's compute pass (`0xd5f4`) selects the slot and the SKU
interpreter fetches the first word of **our** microsequence (`r4` =
`0x18c000`, the page `cmd+0x1e8` points to) and panics on it ("Unknown SKU
command type 2"), as it should for op 2. The fetch loop advances by
`(word >> 4) & ~7` bytes per op: the length is part of the op word.

Next: the SKU command set (op handlers from the table at `0xda62`), an End
op, and the ops that start the compute unit and wait for it.
(Done in session 11. The end of program iOS uses is op `0x18`: "iOS's own
SKU programs".)

### Lab session 11 (2026-11-18): a full compute command life cycle

**The SKU command set** (interpreter `0xd694`, jump table `0xda62`, ops
1-0x2c). Op word: bits 0-5 opcode, further fields per op (bits 8-11 or
28-31 = 2: the operand is an immediate in the next word, else a register of
the interpreter's register file). A handler consumes its operand words and
the common path (`0xf42c`) adds 4 for the op word.

| op | meaning |
| --- | --- |
| 1 | wait for a firmware event bit (`word >> 6`, mask at fw `0x8e294`): the WaitIRQ analogue |
| 4 / 5 / 6 | write a GPU register, 8 / 32 / 64-bit, offset `word >> 12` |
| 8 / 9 / 10 | read a GPU register into the register file |
| 11 / 12 | poll a GPU register until `(reg & mask) == value`, 32 / 64-bit |
| 14 / 15 | store 32 / 64 bits to a firmware address: `[op] [address] [value]` |
| 16 / 17 | load 32 / 64 bits from memory into the register file |
| 21 / 23 / 30 | compare / add immediate / conditional relative jump |
| 34-42 | large ops with many pointers (data-master starts, presumably) |
| 43 | **finalize**, 0x20 bytes: retires the command (`0x13814`) and stores `[+0x10]` at address `[+0x0c]`; a compute command ended with it leaves the next compute command on the same firmware boot taken from the ring but never started (2026-11-23, GPU-DRIVER.md K4a): end with op 42 + op 0x18 as iOS |
| 44 | touches GPU registers around `0x18030` after `0x12732` |
| 2, 7, 13, 18-20, 28, 29, 40 | invalid: "Unknown SKU command type" |

**Test program** (`job_compute2`): op 14 stores `0x11111111`, op 43
finalizes and stores `0x22222222`. Both appear; the command retires.

**After the retirement** the firmware needs (each found by its crash):

- context state `+0x00` -> a fence word (compared with `+0x08`, `0x65f6`),
  `+0x64` the next context block;
- **`cmd+0x26c`: completion stamp record** (0x18 bytes: `+0x0` address,
  `+0x8` = `cmd+0x274` value, `+0xc` flags), the A10's host stamp
  (address `+0x26c`, value `+0x274`). Bits 8-14 of the value also select the
  scheduling entry at bind;
- **`X+0x68`/`X+0x6c`: the event ring to the host** (index block with the
  firmware producer at `+0x20`; entries). After the command, entry 0 reads
  `{1, 1, 0, 0, 0, 0x37100, 0x186000 (scheduling entry), 0, 0x180000
  (queue)}` and the producer index is 1.

Result: stamps `0x11111111`, `0x22222222`, `0x33000033`, one event, no
crash, firmware still running. `wait0` still completes.

Next: the compute start op (one of 34-42; the A10's StartCompute takes CDM
register arguments, a context state and a PDS halt program), GPU page
tables for the command data, and a halt-only shader. iOS's AGXG10P is the
reference for the op layouts.
(Done: the start op is op 41, "The compute start in the firmware and in
iOS's user-space driver"; page tables and the shader in session 12,
2026-11-19.)

### Where this stands, and what is left (2026-11-18)

Names from the firmware's strings: the data masters are **TA**, **3D** and
**CL** (compute); registers are `AGX_CR_*` (`AGX_CR_USC_CDM_SERV`,
`..._VDM_...`, `..._PDM_...`): this is Apple's own GPU family (the "AGX"
line Asahi Linux reverse-engineered for M1, G13), in its first generation
(G10, A11). The invalid SKU ops are types iOS defines but this firmware
does not support (`AGFSKUCommandTypeRegWriteStream`, `...Jump`, `...Call`,
`...Return`).

The SKU programs for TA/3D/CL starts are most likely written by iOS's
**user-space** Metal driver, not by the kernel (the kernel extension
contains no such op words): their layouts are in the dyld shared cache of
the root filesystem, which `scripts/host/ios-files.py` does not fetch yet.
(Wrong, corrected the same day: the kernel driver writes them, see "iOS's
own SKU programs" below. `scripts/host/ios-dyld.py` fetches the shared
cache.)

What is done: the GPU coprocessor boots, the firmware accepts our init
data, programs the GPU MMU with our root, and runs a compute command's
whole life cycle with a microsequence we wrote.

What is left before anything is drawn, roughly in order:

1. The CL start op and the CDM registers it programs (from the firmware's
   op handlers 34-42, ideally with iOS's user-space driver as reference).
   **Done 2026-11-19:** op 41, "The compute start in the firmware and in
   iOS's user-space driver" and session 12.
2. GPU page tables (the format behind `+0x17038`; likely ARM64-style as on
   M1's UAT, to be tested).
   **Done 2026-11-19** (session 12). Not ARM64-style: three levels with
   16 KiB pages, the format of mainline's PowerVR driver (GPU-DRIVER.md,
   K2 "Design").
3. A shader in the G10 instruction set that only stops, then one that
   writes memory: the first proof the GPU core executes anything. The G10
   ISA is an ancestor of the G13 ISA Asahi documented; iPhOmarchy solved
   its instruction lengths offline.
   **Done 2026-11-19** (session 12 on the phone). The instruction set was
   decoded on 2026-11-23 ([G10-ISA.md](G10-ISA.md)); the instructions are
   not a uniform 6 bytes, as iPhOmarchy's notes had it.
4. Rendering: TA (tiler) and 3D data masters, parameter buffers, vertex
   and fragment shaders: much more register state than compute.
   **Done 2026-11-20 to 2026-11-22** (session 13 and everything after it).
5. A real driver stack for Android: kernel DRM driver, Mesa driver with a
   G10 compiler (Asahi's AGX compiler is the closest starting point),
   gralloc/EGL/Vulkan integration.
   **Done, except Vulkan:** the kernel driver (GPU-DRIVER.md, from
   2026-11-22); a Mesa driver with x-droid's own compiler, which takes no
   code from Asahi's (MESA-G10.md, 2026-11-23 to 2026-11-28); Android
   through minigbm, drm_hwcomposer and Mesa's Android EGL platform
   (ANDROID-GPU.md, 2026-11-25).

Unlike Asahi on M1 (which traced macOS under its m1n1 hypervisor), we
cannot watch iOS drive this GPU, so every field is found by experiment or
static reading.
(Since then two more sources. From 2026-11-20: memory dumps of iOS's own
Metal driver at work on the jailbroken phone, "Capturing iOS's own render
pass". On 2026-11-28: iOS's finished firmware commands read from kernel
memory, G10-CAPTURES-SET4.md "Kernel reads". There is still no trace of
iOS's register writes.)

### iOS's own SKU programs (2026-11-18)

`scripts/host/ios-dyld.py` fetches the IPSW's system cryptex (2.7 GB, into
`.cache/ios/`) and copies out the dyld shared cache; `tools/re/` has the
readers (`kc.py` kernelcache, `fw.py` GPU firmware, `dsc.py` dyld cache
with its local symbols: the A11 Metal driver `AGXMetalA11.bundle` has 5334
named functions in an `AGX::G10` namespace, and `AGXCompilerCore` holds the
shader compiler backend).

The SKU programs are written by the **kernel** driver: AGXG10P has an
`AGXSKUEncoder` (`agxk_sku_encoder.cpp`) that appends ops to a stream at
`[encoder+0x68]`. Emitters found (op word, size):

| op word | size | use |
| --- | --- | --- |
| `0x22` (34), `0x23` (35), wait `0x801` | 0x60, 0x34 | one data master's start/end (event 0x20) |
| `0x24`..`0x27` (36-39), wait `0x201` | 0x74, 0x48, 0x48, 0x34 | another data master (event 8) |
| `0x29` (41), `0x2a` (42), wait `0x101` | 0x48, 0x2c | **compute (CL)**: start/end (event 4) |
| `0x19` (25) / `0x80000019` | 0x20 | timestamp (`AGXSKUEncoder::encodeTimeStamp`) |
| `0x9000001f` / `0x1000001f` (31) | 0x10 | conditional wait/barrier around the CL ops |
| `0x40000018` (24) | 4 | **end of program**; the encoder then stores the program address and size into `cmd+0x1e8`/`+0x1ec` |

The compute program (`0xfffffff006b94380..`): [op 31] op 41 (CDM start:
`+0x04` two command addresses, `+0x14` `cmd+0x10`, `+0x24` `cmd+0x27c`,
`+0x2c` = `cmd+0x1f0`, `+0x38` = `cmd+0x2bc`, `+0x3c` `cmd+0x04` (8 bytes),
...) op 25 (timestamp) op 1 (`0x101`: wait for event 4, compute done)
[op 31] op 25 op 42 (CDM end: `+0x1c` `cmd+0x270` (8 bytes), `+0x24` the
stream address after it, ...) op 24.

Next: the firmware's op-41 handler (`0xed3a`) for the CDM registers it
writes from these fields, and the kernel code that fills the firmware
command (`cmd+0x04`, `+0x10`, `+0x1f0`, `+0x27c`) from user space's
`AGXComputeCommandRec`.
(The op-41 handler: next section and session 12. How iOS's kernel fills
the command from `AGXComputeCommandRec` is not recorded here; the lab's own
command with the fields op 41 reads was enough, and the kernel driver
builds the same one, `gfx_compute_init()`.)

### The compute start in the firmware and in iOS's user-space driver

**Firmware op 41 (CDM start, handler `0xed3a`)**, fields relative to the
op, command block at `cmd+0x68` (the encoder passes `cmd+0x18` and
`cmd+0x68` as the op's `+0x04`/`+0x08`):

- skips the dispatch if `[cmd+0x2bc]` != 0 or the 64-bit `cmd+0x04` is not
  below a counter (`[op+0x44]`);
- `GPU+0x10200` = `(cmd+0x10) << 8 | (op+0x1c & 0x3f)`;
- `GPU+0x14020/0x14024` = `cmd+0x68` +0/+4 (64-bit; most likely the CDM
  control stream address), `GPU+0x14000/0x14004` = `cmd+0x68` +8/+0xc;
- per cluster `i` (count at fw `0x8dbd8`): `GPU+0x11000` = `i`,
  `GPU+0x118d0/0x118d4` = `cmd+0x78 + 8i`;
- `GPU+0x10180` = 1: **start**. Op 1 (`0x101`) then waits for firmware
  event 4 (compute done) and op 42 finishes.

**User space** (`AGXMetalA11`, named): `dispatchThreadgroups:` ->
`ComputeContext::executeKernel` -> `ComputeService::executeKernelCommonImpl`
(grid and threadgroup sizes plus magic divisors) -> `ComputeContext::
performEnqueueKernel` (0xd90 bytes) -> `ComputeUSCStateLoader::
emitComputeProgramVariantAndArguments` -> `ESLStateLoadEncoderGen1::
emitUscStateLoad<LdShdrTransformCompute...>`: the CDM control stream
loads the shader core's state (program, arguments) with state-load
commands, then launches; a 4-byte token `0xc0000160` follows each launch
(written after `agxaReserveCDMTokenSpace`). The encoder classes are
`CDMEncoderGen3<G10::ESLEncoder>` (compute) and `VDMEncoderGen2` (vertex).

Next: the state-load and launch token layouts (`emitUscStateLoad`,
`performEnqueueKernel`), a minimal control stream, and a G10 shader that
only stops (from `AGXCompilerCore`'s encoder).
(Done: "The state load is a preamble shader", "The CDM control stream"
and sessions 12 and 13.)

### How a compute dispatch is put together, and the plan to the first shader

The state-load instructions ("ESL": `LoadShader` and state DMAs) are not
written by the driver from scratch: the shader compiler hands each shader
with a precompiled state-load template, and `ESLStateLoadEncoderGen1::
emitUscStateLoad` copies it and patches addresses in (shifted to bit 24 and
up). The driver itself only encodes the state DMAs (`addImageStateDMA`,
`addIndirectUniformDMA`, `finish`, ...). A dispatch therefore needs three
formats: CDM control-stream tokens, ESL state-load instructions, and the
shader in the G10 instruction set.

iOS's compiler cannot run on the Mac (it is an iOS library inside the
shared cache), but iPhOmarchy found Apple's **precompiled driver shaders**
for this GPU: `ds.g10p` in `AGXMetalA11.bundle` (94 Mach-O GPU objects,
container format solved, notes in their `A11-GPU-G10P-ISA.md`), among them a
compute kernel `compute-progress-marker-driver-gen3`. A tiny Apple-compiled
compute kernel that writes a marker is the ideal first GPU-core test. The
file is on the main OS volume (IPSW member `087-86698-044.dmg`, 4.7 GB),
not in the system cryptex.

Plan:

1. Fetch the OS image, take `ds.g10p`, extract the progress-marker kernel.
2. From the driver (`ComputeProgramVariant` constructor,
   `AGCDeserializedReply`, `emitUscStateLoad`) work out how a compiled
   kernel becomes `LoadShader` plus program setup.
3. Mimic `performEnqueueKernel` for a minimal CDM control stream.
4. GPU page tables to place the shader and the stream in GPU memory.
5. Run it on the phone: the marker in memory = the GPU core executed code.

(Done 2026-11-19. Steps 1 to 4 are the next sections. Step 5 ran with a
hand-assembled store shader (session 12) and then with kernels from Apple's
offline compiler (session 13), not with the progress-marker kernel.)

### Apple's precompiled G10 kernels (`ds.g10p`)

`scripts/host/ios-dyld.py fetch-os` / `extract-os` take the main OS image
(4.7 GB) and copy `AGXMetalA11.bundle` (`ds.g10p`, metallibs, and eight
groups of `N_0..N_3.bin` blobs, not yet read). `tools/re/ds.py` reads
`ds.g10p`: 94 GPU Mach-O objects, each with `__TEXT,__text` and
FlatBuffer-like metadata (`__GPU_METADATA`, `__GPU_LD_MD`,
`__GPU_ARCH_LD_MD`). Kernels of interest:

| record | name | code |
| --- | --- | --- |
| 0 | `progress_marker_compute` (`compute-progress-marker-driver-gen3`) | `12 00 01 00` `45 00 00 09 00 f0` `10 00` `08 01` (14 bytes) |
| 59, 89 | (eot) / `agc.background` | `08 01` |
| 79 | `zero_instance_counts` | `52 00 00 00 00 00` x4, `45 01 a0 08 00 d8 f2 00`, `41 01 00 80`, `08 01` |
| 93 | `clearvertex` | 34 bytes, ends `41 01 00 80 08 01` |
| 49 | `gpu_gather_compute` | 632 bytes |

`08 01` is the end-of-program instruction (the 2-byte kernels are only
that; every kernel ends with it). Opcode `0x45` is the device-memory store
in Asahi's notes on the M1 (G13) instruction set, so the G10 encoding is
related to the documented one, not to the A10's PowerVR. Likely reading of
the progress marker: set a register to 1, store it to an address taken
from uniform registers, wait, stop: the first test kernel.
(G10-ISA.md, "Disassembler", decodes it as `mov_imm r0l, 0x1;
device_store ...; stop`: the store is 8 bytes and there is no wait.)

### Apple's compiler for the A11 GPU, on the Mac

Xcode's Metal toolchain (a system cryptex, mounted by `xcrun metal`) has
`applegpu-nt` and `metal-tt`, and lists **`applegpu_g10p` as an available
architecture for iOS 16** (`applegpu-nt -available-archs ios 16.0`). So
Apple's own compiler turns Metal into A11 GPU machine code offline:
**`scripts/host/g10-compile.py kernel.metal FUNCTION`** (metal -> AIR,
then `applegpu-nt -arch applegpu_g10p` with a pipeline script). The output
is a "Mach-O GPU executable applegpu_g10p" whose `__TEXT,__compute` section
is a GPU object of exactly the kind in `ds.g10p` (`__TEXT,__text` plus the
same `__GPU_METADATA`/`__GPU_LD_MD`/`__GPU_ARCH_LD_MD` FlatBuffers,
`agc.main` entry). `metal-objdump` has no instruction printer for it, but
compiling variations and diffing gives the instruction set (the method
Asahi used on M1).
(Done 2026-11-23: [G10-ISA.md](G10-ISA.md), with a disassembler,
`tools/re/g10dis.py`.)

First results:

```
out[0] = 1:                       52 00 01 00 00 00   45 01 00 09 00 c0   12 00   08 01
Apple's progress marker:          12 00 01 00         45 00 00 09 00 f0   10 00   08 01
out[tid] = 0x600dc0de + tid:      e2 06 10 04  d2 00 de c0 0d 60  0e 10 86 c0 15 00
                                  c2 00 00 00  c2 02 02 00  0e 00 c0 c6 1a 02
                                  45 11 00 01 00 c0  12 00  08 01
```

`52` loads a 32-bit immediate (6 bytes), `12 xx yy zz` looks like a 16-bit
immediate load, `45` is the device store (address from uniform registers),
`08 01` stops.
(Confirmed and completed by G10-ISA.md, "Lengths", 2026-11-23: `12` is the
16-bit immediate load, 4 bytes; the device store `45` is 8 bytes, so the
`12 00` and `10 00` set apart after the stores above are the stores' last
two bytes.)

### Where the state load comes from

A compiled kernel's metadata (`tools/re/fbs.py` dumps the FlatBuffers) is
small: `__GPU_LD_MD` names the kernel and its type ("compute"), a few
flags; `__GPU_METADATA` holds `agc.main`, counts and mostly empty vectors.
There is no state-load program in it. The driver builds it when it creates
the pipeline: `ComputeProgramVariant`'s constructor calls
`ProgramVariantESLState<ComputeArgumentTable, 6>::ProgramVariantESLState(
type, device, AGCDeserializedReply, ...)` (`0x209ec4448`, 0x41dc bytes),
which drives `ESLStateLoadEncoderGen1` (constructor, `addIndirectUniformDMA`,
`addImageStateDMA`, `addIndirectSamplerStateDMA`, `finish`) from the reply.
Decoding that constructor gives the `LoadShader`/state-DMA encoding; with
it, the CDM stream (from `performEnqueueKernel`) and GPU page tables, a
kernel compiled by `g10-compile.py` can run on the phone.

What is in hand for the first dispatch:

| piece | status |
| --- | --- |
| firmware init, queues, scheduler, SKU programs | working (sessions 3-11) |
| compute start (op 41, CDM registers) | known from firmware and kernel driver |
| shader machine code | Apple's compiler, on the Mac (`g10-compile.py`) |
| state load (ESL) | builder located (`ProgramVariantESLState`), not decoded then; decoded and working since session 13 (2026-11-19) |
| CDM control stream | builder located (`performEnqueueKernel`), partly read then; decoded ("The CDM control stream") and working since session 12 (2026-11-19) |
| GPU page tables | decoded and working (session 12): three levels, 16 KiB pages |

### The state load is a preamble shader

`ESLStateLoadEncoderGen1` (constructor `0x209e9ae00`, `finish`
`0x209e9b544`, `addIndirectUniformDMA` `0x209e9b35c`) appends variable-length
instructions (2/4/6/8 bytes, through `0x209e29a08`) **in the same
instruction set as the kernels**:

- `finish()`: an optional 8-byte word, an optional 4-byte `0x58 | n << 8`,
  then either `08 01` (stop, the same encoding every compiled kernel ends
  with) when no main shader is set, or `38 00` followed by a 6-byte
  `40 c0 ...` carrying the main shader's address >> 1: a jump into the
  kernel.
- `addIndirectUniformDMA()` per chunk of up to 32 uniforms: a 6-byte
  `d2 02 ...` (opcode `0x52`, the immediate load also seen in compiled
  kernels), an 8-byte `0e 02 ... | 0x8015_0000_0000` (opcode `0x0e`, an
  ALU op also in the marker kernel), and an 8-byte load (`0x38`/`0x18` |
  3, destination uniform index at bit 9, count at bit 21).

So a dispatch runs a driver-written preamble that loads the kernel's
uniforms (buffer addresses and so on) from memory into uniform registers
and then jumps to the compiled kernel, which reads its buffer address from
those uniforms (the store `45 01 00 09 00 c0`). This is the scheme Asahi
calls the preamble on M1.
(Corrected in session 13: the main shader is started per thread by the
state program's start word. `38 00` + `40 c0 ...` is a wait and a plain
branch inside the state program.)

### The CDM control stream

Tokens carry a block type in bits 31-29 of their first word (the layout of
Asahi's documented M1 CDM stream; the type numbers differ):

- **Stream link** (`agxaReserveCDMTokenSpace`, when a buffer fills):
  64-bit `{0x40000000 | addr[39:32], addr[31:0]}` (type 2).
- `0xc0000160` (type 6) after every dispatch, probably a barrier.
- **Launch** (`emitComputeProgramVariantAndArguments` `0x209e5c2d0`, direct
  dispatch, 0x20 bytes):

| word | content |
| --- | --- |
| 0 | header from the pipeline (`variant+0x788`) |
| 1 | address of the preamble (state-load program) just written, low 6 bits = `variant+0x78c` |
| 2-4 | total threads x/y/z (threadgroups x threadgroup size) |
| 5-7 | threadgroup size x/y/z (11 bits each) |

  Indirect (0x1c bytes) and a third form (0x20 bytes) use the same header.
  The header (`ComputeProgramVariant` constructor `0x209eb4930`) packs
  counts from the parsed shader info (`variant+0x278`): word 0 bits 3:0 a
  size in 32-unit steps (`max(info+0x54, metadata field 6)`), bits 8:4
  `(info+0x58 * 2 + 14) & 0x1f0`, bits 11:9 `((info+0x0 + 3) / 4) << 9`;
  word 1 bits 5:2 the register count `max(info+0x50, info+0x24)` in chunks
  (`encodeTmpRegSize`), bits 1:0 from `info+0x10 - info+0x08`.

So the whole dispatch is: CDM stream = [launch -> preamble] [0xc0000160]
[terminate]; the preamble loads uniforms and jumps to the kernel; the
firmware's op 41 points the CDM at the stream (`GPU+0x14020`).

### Session 12 (2026-11-19): GPU page tables, shader base, a first real dispatch job

**GPU page tables** (iOS `AGXGartG10`; the parameters come from
`AGXSharedGartTableBackingG10`, filled at `0xfffffff006b94960`, the same
0x68 bytes iOS copies into init page `+0x24..+0x8b`):

| level | VA bits | entry | contents |
| --- | --- | --- | --- |
| L0 (root, `GPU+0x17038` = PA >> 12) | 39:30 | 32-bit | `((L1 PA >> 12) << 4) \| 1` |
| L1 | 29:21 | 64-bit | `L2 PA (1 KiB aligned) \| 3` |
| L2 | 20:14 | 64-bit | `page PA \| 1 \| prot0 << 1 \| prot4 << 62` |

16 KiB pages, 40-bit VAs. The leaf's bit 1 is a permission from the
mapping's flags (set when flag bit 2 is clear: most likely read-only;
untested), bit 62 is set for the kernel's own regions. (This is the
page-table format of mainline's PowerVR driver, where leaf bit 1 is the
read-only bit, `ROGUE_MMUCTRL_PT_DATA_READ_ONLY`, and bit 62 the
parameter-manager protect bit: GPU-DRIVER.md, K2 "Design".) The config block
(`gpu-lab.py gart_config_g10()`): page size `0x4000`, shift 14, 3 levels,
then per level {entry size, low bits, OA shift, VA shift, entries, page
size, valid = 1, OA mask, VA mask}; the firmware reads `+0x24` (page size),
`+0x29/+0x2a` (L0 low bits / OA shift), `+0x38` (L0 OA mask), `+0x48` (L1
entry size) to walk the tables itself.

iOS's GPU VA regions (table at `0xfffffff00554d7b8`): `0x11_0000_0000`
(4 GiB, shaders), `0x13_0000_0000` (4 GiB), `0x14_0000_0000`,
`0x15_0000_0000` (16 GiB), and kernel/firmware regions from
`0x80_0000_0000`.

**Shader base.** iOS's firmware-init routine (`0xfffffff006b743f0`,
`AGXFirmware...`: it writes X `+0x00..+0x104`, T and P) sets P
`+0x00..+0x27` to `{0, 0x14, 0xffc00000, 0x11_0000_0000,
0x11_0000_0000, 0x18_ffff_8000}`; the firmware's power-up path (`0x8070`)
writes P `+0x18` to `GPU+0x10000/+0x10004`. All shader addresses (CDM
launch word 1, the preamble's jump) are 32-bit offsets from that base
(`ComputeProgramVariant` adds `0x11_0000_0000` to its heap offsets). Our
layout left P zero; it now has iOS's values (also T `+0x44` = `0x78`,
T `+0x9170` = 1). Other P fields iOS fills: `+0x28` (firmware VA of GPU VA
`0x80_05a0_0000`, a range the microsequence interpreter checks), `+0x30`,
`+0x38..+0x337`/`+0x338..+0x637` (32 address pairs, of which the firmware
programs entry 1 into `GPU+0x13100`/`+0x12108`), `+0x638`, the I/O table
`+0x640` (24 entries), flags `+0x894..+0x9a4`, `+0x15e0`.

**Op 41 (CDM start), exact layout** (handler `0xed3a`): `+0x08` -> the
command's CDM block (`cmd+0x68`: `+0` -> `GPU+0x14020` stream start, `+8`
-> `GPU+0x14000`, then one u64 per cluster -> `GPU+0x118d0`), `+0x14` and
`+0x1c` -> `GPU+0x10200 = +0x14 << 8 | (+0x1c & 0x3f)`, `+0x2c` and `+0x38`
point to words that must be 0, `+0x3c` a u64 that must be below the u64 at
`*(+0x44)`; then `GPU+0x10180` = 1 starts. Op 1 is the single word `0x101`
(wait for compute done). The stream ends with `0x80000000`
(`endComputePass`).

**The G10 instructions a store needs**, from Apple's compiler
(`g10-compile.py`, kernel variants diffed): `52 RR imm32` moves a 32-bit
immediate into register `RR / 2`; `45 DD AA FF 00 c0` is the device store
(data register `DD >> 3`, address register in the low nibble of `AA` with
an element offset in its high nibble, `FF` bit 3 = address in uniforms,
else in GPRs; `c4` for 64 bits); `12 00` waits for it; `08 01` stops.
`out[0] = x` compiles to `52 00 x` + `45 01 00 09 00 c0` (address in `u0:u1`,
the buffer argument the preamble loads).
(Corrected 2026-11-23, G10-ISA.md "Lengths": the device store is 8 bytes
long, so `12 00` is its last two bytes, not a wait. The wait instruction
is `38`.)

**Launch header for a trivial shader** (`ComputeProgramVariant` ctor):
word 0 = 3 (no shared memory, uniforms or textures), word 1 = offset |
register chunks << 2 (chunk = 16 half-registers, `TmpRegChunk` = 16,
16 chunks encode as 0).

**`gpu-lab.py try --job dispatch`** puts it together: GPU page tables in
context 0 (root `heap + 0x100000`) map a shader page at `0x11_0000_0000`
and a stream page and an output page at `0x15_0000_0000`; the shader is a
hand-assembled preamble `r0:r1 = 0x15_0000_4000, r2 = 0xc0de600d, store,
stop`; the stream is {launch -> offset `0x100`, barrier, end}; the
microsequence is stamp, op 41, op 1, stamp, op 43. It prints whether the
output word reads `c0de600d`. Knobs: `XD_PTE` (leaf low bits, default 1;
3 sets the permission bit), `XD_REGS` (register chunks), `XD_PTCFG=0` /
`XD_IOSINIT=0` (leave the init config / the P and T words zero, as in
sessions 1-11).

### Session 12 on the phone: the GPU core runs a shader (2026-11-19)

`gpu-lab.py try --job dispatch` prints `GPU output word: c0de600d -> SHADER
RAN`, reproducibly: the hand-assembled store shader ran on the GPU core,
through our GPU page tables, from our CDM stream, and the command finished
its whole microsequence (stamps `0x11111111` start, `0x44444444` after op 1
saw "compute done", `0x22222222` finalize, `0x33000033` completion record).

What it took after the static work above:

- **op 41 `+0x0c`**: a pointer to per-channel launch records (0x18 bytes,
  `{0, 1, op+0x10}` written after the start, `0xef4a`); null crashed.
- **X `+0x70..+0x84`**: three more firmware -> host rings (index block,
  entries); the power governor `0x4794` posts type-7 power reports on
  X `+0x80`/`+0x84` through `0xbf06`, which crashed on a null ring.
- **CDM block `+8` (`GPU+0x14000`) is the stream read pointer**, not its
  end: with the end there, the CDM read from `+0x28` on through every
  mapped page and faulted on the first unmapped one. Block `+0`
  (`GPU+0x14020`) also holds the start (its exact role is open). With both
  at the start, the stream {launch, `0xc0000160`, `0x80000000`} runs and
  ends: `0x80000000` terminates. The layout also maps the rest of each 2 MiB
  window to a zeroed spare page (`XD_FILL=0` to drop it).
- Leaf PTEs `PA | 1` are readable, writable and executable for the GPU.
- The preamble (launch word 1) can be any program: ours stores and stops,
  without the ESL state-load or the jump to a main shader.

**Reading GPU registers from Linux**: the test ramdisk has `/dev/mem` but
no `devmem`; `tools/peek/` is a 2 KiB static arm64 reader/writer built on
the Mac (`tools/peek/build.sh`, clang + ld.lld, no libc), copied over the
console with `scripts/host/push-file.py tools/peek/peek /tmp/peek`
(`/tmp/peek ADDR [COUNT] [VALUE]`). Registers seen after a dispatch:

| register | value | meaning |
| --- | --- | --- |
| `GPU+0x10000/04` | `0x11_0000_0000` | shader base, from P `+0x18` |
| `GPU+0x14020/24`, `+0x14000/04` | stream address | CDM stream (`+0x14000` = read pointer) |
| `GPU+0x17038` | root >> 12 | context 0 page-table root |
| `GPU+0x17018`, `+0x17028`, `+0x17040/44` | `1`, `0x80001`, `0x07800311`/`0x15000080` | **MMU fault**: pending, status, info and VA >> 8 (all clear after a clean run: `0`, `1`, `0`/`0`) |

Next: real compiled kernels (the preamble's uniform load and the jump to
the main shader, `38 00` + `40 c0 ...`), threadgroups larger than one
thread, then the TA/3D data masters for rendering.
(Done in session 13 and the sections after it.)

### Session 13 (2026-11-19): Apple-compiled kernels, thousands of threads

`XD_SHADER=kernel XD_THREADS=4000 XD_GROUP=250 gpu-lab.py try --job
dispatch` runs Apple's compiled `out[tid] = 0x600dc0de + tid`
(`KERNEL_K1`, from `g10-compile.py`) over 4000 threads in 16 threadgroups
and prints `compiled kernel: 4000 threads, 4000 correct, ALL CORRECT`.
`XD_KERNEL=<hex>` runs any other compiled kernel the same way (one buffer
argument at `u0:u1`).

**The state-load program** (what launch word 1 points at; iOS's ESL,
`ESLStateLoadEncoderGen1`) for a compute dispatch is:

```
52 00 <word offset>        r0 = offset of the uniform data (32-bit words)
52 02 00000000             r1 = 0 (unused)
<uniform load, 8 bytes>    u0.. <- memory at STATE_BASE + r0 * 4
<start word, 8 bytes>      run the main shader per thread
08 01                      stop
```

- **Uniform load** (`addIndirectUniformDMA` with offset 0):
  `0x1b | dest << 9 | count << 21 | base register << 27` (`0x3b` for
  dest >= 0x80; count 32 = 0). dest counts 32-bit uniforms: per chunk of
  32 the function adds the count to dest and 128 to the byte offset
  (checked on the GPU with four loads, 2026-11-23). The register holds a *word offset* from a
  fixed base, `0x17_0000_0000` (found by the fault `0x17_0001_0400` for
  `r0 = 0x4100`; the firmware's power-up path writes the `0x17` into
  `GPU+0x11874`, and `0x11` into `GPU+0x1187c`). The layout maps that base
  to the output page. Larger offsets go through `d2 02 imm32` and an
  `0e` add first in iOS.
- **Start word** (`ESLStateLoadEncoderGen1+0x60`, built at
  `0x209ec8264`, emitted first by `finish()`): `0xf | register chunks << 4
  | 1 << 16 | mode << 36 | (main shader offset >> 6) << 38`. Without it the
  hardware never starts the per-thread phase.
- `38 00` + `40 c0 <32-bit offset>` (what `finish()` emits when the
  compiler supplied a uniform preamble) is a plain branch: code after it
  runs once, in the state program's single lane, with garbage thread IDs
  (`thread_position_in_grid` read `0x883ba72f`, an atomic counter over 4
  threads counted 1). Session 12's `store` program worked only because it
  needs no thread ID. `XD_START=jump` reproduces this.
- `08 01` ends the state program; the main shader keeps running.
- Launch header word 0: `3` or `0x13` (uniform field set) both work here.

**G10 instructions met in compiled kernels** (for reading compiler output):
`e2 RR 10 04` thread_position_in_grid, `a2 RR 30 00`
thread_position_in_threadgroup, `a2 RR 33 00` thread_index_in_simdgroup,
`a2 RR 04 00` threads_per_threadgroup, `62 RR 00 00`
threadgroup_position_in_grid, `c2 RR UU 00` move from uniform, `92 RR
imm16` 16-bit immediate, `0e ...` integer add (with shift), `45 ...`
device store, `12 00` wait, `08 01` stop.
(The whole instruction set, with lengths and fields, is in
[G10-ISA.md](G10-ISA.md) since 2026-11-23. There `12 00` is the end of the
8-byte store, and the wait is `38`.)

Next: the uniform layout iOS gives a compiled kernel beyond buffer 0 (the
argument table, from the compiler's metadata), threadgroup memory (launch
header bits 3:0), then the render data masters.
(Since: Apple's compiled kernels read buffer i's address from uniforms 2i
and 2i + 1 (G10-ISA.md, "More fields"), and the lab's `xdtest` job loads
them there (MESA-G10.md, "Stage 2", 2026-11-23). Threadgroup memory was not
taken up; MESA-G10.md lists shared memory as not done for compute. The
render data masters follow.)

### Session 13, rendering: the data masters and their registers (2026-11-19)

The firmware's SKU op table (`0xda62`, index = op - 1) and
`tools/re/regtrace.py` (a symbolic sweep listing every GPU register an op
handler writes and where the value comes from) give the three data masters:

| ops | data master | kick | context register | per-cluster registers | done (op 1) |
| --- | --- | --- | --- | --- | --- |
| 34 start (`0xe10e`), 35 end (`0xe468`) | **TA** (tiler, VDM) | `GPU+0x10100` = 1 | `0x10208` | `0x11850` | `0x801` |
| 36 start (`0xe756`), 37-39 (`0xeabe`, `0xebba`, `0xec62`) | **3D** (ISP/PDM) | `GPU+0x10040` = 1 | `0x10210` | `0x11890` | `0x201` |
| 41 start (`0xed3a`), 42 end (`0xee48`) | CDM (compute) | `GPU+0x10180` = 1 | `0x10200` | `0x118d0` | `0x101` |

The kernel's encoders point the start ops into the firmware commands:

- **TA start** (op `0x22`, 0x60 bytes, kernel `0xfffffff006b95560`): `+4` ->
  TA command `+0x3b4` (block A, 8 words -> `GPU+0x14c88, 0x10130, 0x10120,
  0x10128, 0x14c78, 0x14c68, 0x14c70, 0x14c80`), `+8` -> TA command `+0x30`
  (block B, 11 u64 -> `0x10140, 0x14820, 0x14c98, 0x14ca0, 0x10148, 0x10138,
  0x10110, 0x10118, 0x14c38, 0x14c30, 0x14c20`, then one u64 per cluster ->
  `0x11850`), `+0x10` -> a third block whose `+0xa0..+0xb7` (16-byte aligned
  addresses) go to `0x14440`, `0x14600`, `0x145f8`; `+0x3c`/`+0x40` -> TA
  command `+0x474` / `+0x56c`.
- **3D start** (op `0x24`, 0x74 bytes, kernel `0xfffffff006b914f0`): `+4` ->
  3D command `+0x3b0` (block A, 0x3c bytes -> `0x15378, 0x15380,
  0x15120..0x15148, 0x16038, 0x11f70, 0x15300, 0x15308, 0x15358, 0x14658,
  0x14610`), `+8` -> 3D command `+0x68` (block B, 0x98 bytes of u64 ->
  `0x10008, 0x15368, 0x15370, 0x10018, 0x15108, 0x15100, 0x15110, 0x15020,
  0x15048, 0x15320, 0x15310, 0x15318, 0x15328..0x15340, 0x16040, 0x16048,
  0x10038`, then per cluster -> `0x11890`), `+0x48` -> `+0x748`/`+0x8c0`.

**Stream formats**: G10's control streams follow the M1 (G13) formats
Asahi documented in Mesa (`src/asahi/genxml/cmdbuf.xml`, a copy in
`.cache/mesa/`): the CDM block types match, and iOS's blit path ends its
VDM stream with `0x300 | addr_hi, addr_lo`, G13's *PPP State* token (3
words). The USC control words of G13 are the descendants of G10's
state-load program (G13 *Preshader* `0x38 .. c080 addr` = G10 `38 00 40 c0
addr`, G13 *No preshader* `0x88` = G10 `08 01`).

**Who builds the commands**: iOS's user-space driver fills an
`AGXRenderCommandRec` (`BlitDispatchContext::startTAHardwareCommand` /
`endTAHardwareCommand` for its "fast 2D" blits, a minimal one-quad render;
`RenderContext::endRenderPassCommon` for Metal render passes); the kernel's
`AGXTAChannelG10` / `AGX3DChannelG10` and `AGXTA/3DCommandDescriptor`
turn it into the firmware commands, and `AGXParameterManagement::
prepareAndRetain(AGXTACommandDescriptor *)` allocates the tiler's
parameter buffer (the firmware manages its pages per PBID).

Plan to a first rendered frame: (1) map `AGXRenderCommandRec` -> TA/3D
command fields through those kernel classes, (2) name the registers from
the user-space builders (tile size, TVB/tilemap, framebuffer, background
and end-of-tile programs), (3) a 3D-only clear (background program fills
each tile, end-of-tile program stores it through a PBE descriptor), then
(4) a triangle through VDM + PPP.
(Done: (1) and (2) in the sections of 2026-11-20 and 2026-11-21 below,
(4) the first triangle on 2026-11-21, (3) a clear of every tile without
geometry on 2026-11-22.)

**Record -> kernel descriptor** (`AGX3DChannelG10` vtable slot `0x88`,
`0xfffffff006b5106c`; `tools/re/kcls.py` finds IOKit vtables by class
name): the kernel copies `AGXRenderCommandRec` (x20) into its
`AGX3DCommandDescriptor` (x21): record `+0x458..+0x558` -> descriptor
`+0x4d0..+0x5d0` (a straight +0x78 shift, u64 by u64), `+0x560..+0x5cf` ->
`+0x5d8..` (16-byte copies), then single fields (`+0x5e0` -> `+0x648`,
`+0x640` -> `+0x650`, `+0x678` -> `+0x658`, `+0x620` -> `+0x6a8`, `+0x670`,
`+0x5f8` -> `+0x678`, `+0x650` -> `+0x680`, `+0x6a0` -> `+0x688`, `+0x638`
-> `+0x6b0`, `+0x600` (16) -> `+0x690`, `+0x698` -> `+0x6a0`, `+0x6c0`,
`+0x6d0`, `+0x6f8`, `+0x700` -> `+0x6f0`, `+0x70c`, `+0x710` -> `+0x720`,
`+0x418` -> `+0x728`, `+0x6b8`, `+0x458` -> `+0x4d0`, `+0x718` -> `+0x730`).
Still open: descriptor -> firmware 3D command (block A at `+0x3b0`, block B
at `+0x68`), and the same for TA.
(Settled 2026-11-20: the TA and 3D builders in "3D pass: register values
from iOS" below.)

### Session 13, tiler (TA) on the phone (2026-11-19)

`gpu-lab.py try --job ta`: a type-0 TA command on ring 0 runs through the
TA handler (`0xc206`) and op 34 to the TA kick; the tiler reads our VDM
stream and consumes the terminate token, but never raises "TA done".

- **Register names** come from Asahi's M1 driver (`queue/render.rs`, copy
  in `.cache/mesa/`): G10 keeps M1's `0x101xx`/`0x15xxx`/`0x16xxx`
  registers; its tiling engine is at G14's address - `0x7400`. 3D
  registers: utile_config `0x10008`, background program `0x15368/70`,
  end-of-tile program `0x15378/80`, isp_ctl `0x15020`, zls_ctrl `0x15318`,
  bgobjdepth/vals `0x15300/08`, tile_config `0x10038`, ...
- **TA block A** (TA command `+0x3b4`) = M1's TilingParameters in order:
  rgn_size `0x14c88`, unk_4 `0x10130`, PPP_CTRL `0x10120`, PPP_SCREEN
  `0x10128`, TE_SCREEN `0x14c78`, TE_MTILE1/2 `0x14c68/70`, TE_MTILE
  `0x14c80`. **Block B** (`+0x30`): unk_0 `0x10140` (0x200), `0x14820` ?,
  `0x14c98` ?, TPC address `0x14ca0`, utile_config `0x10148`,
  ppp_multisamplectl `0x10138`, preempt buffers `0x10110/18`, tilemap
  `0x14c38`, heapmeta `0x14c30`, **VDM_CTRL_STREAM_BASE `0x14c20`** (found
  by bisecting: a terminate token at that address ends the faults; after
  the run `0x14c28` = base + 4, the VDM's read pointer).
- **VDM tokens**: G13's 3-bit types in bits 29-31 (link `0x80000000 |
  addr_hi, addr_lo`; terminate `0xc0000000`, as iOS's fast-2D stream).
- **TA command fields** (handler `0xc206`, compute equivalents in
  brackets): `+0x14` context state [`+0x14`], `+0x20` -> 0x88-byte block
  (its `+8` <- `+0x18`), `+0x24` -> parameter-buffer Info (also op 34
  `+0x10`), `+0x464/+0x468` microsequence [`+0x1e8/+0x1ec`], `+0x560`
  [`+0x284`], `+0x584/+0x588` [`+0x294/+0x298`]. 3D command: `+0x10`,
  `+0x498/+0x49c`, `+0x5d0`, `+0x8d8/+0x8dc`.
- **Op 34 / op 36 layouts** and their must-be-zero pointers: in
  `job_ta()` and the notes above; done events come from `GPU+0x10a08`
  (masked by fw `0x327e8`), TA = bit 5.
- **Parameter buffer**: G10's PB Info matches M1's buffer manager Info
  (`cur_id` = -1 at `+0xc`; kernel `0xfffffff006b9fe7c`); the hardware gets
  `+0xa0/+0xa8/+0xb0` -> `0x14440/0x14600/0x145f8`. A heap in M1's format
  (block list, block control, counter; 1 MiB at `0x16_0000_0000`) did not
  make TA finish yet.

Open: why the TA never signals done (PB format / which of the three PB
addresses is which, `0x14820`/`0x14c98`, the 0x88-byte block, op 35), then
the 3D pass with a background program that writes memory.
(Settled: the tiler on 2026-11-20, session 14 and "The tiler is reliable";
the 3D pass on 2026-11-21, "The 3D pass completes".)

**Tiler, 2026-11-20** (`try --job ta`, defaults now `XD_PPP_CTRL` per run,
Mesa uses `0x202`):

- TA command fields mirror M1's `RunVertex` (kernel builder
  `0xfffffff006baefdc`): `+0x4` u64 sequence, `+0xc` buffer slot (PBID),
  `+0x14` context state, `+0x18`/`+0x1c` from the descriptor (`+0xda8`,
  `+0xde0`), `+0x20` 0x88-byte block, `+0x24` buffer Info, `+0x28` scene,
  `+0x474..+0x4b8`, `+0x500..+0x544`, `+0x560..+0x568`, `+0x584`.
- `0x14c98` must point to memory: the tiler writes **5-byte region
  headers** there (M1's rgn_entry_size); with 0 it faults before reading
  the stream (status `0x0b001741`, event bit 16 = error). `0x14820` does
  not matter. The page behind PB `+0xa8` (`0x14600`) receives **8-byte
  tail pointers** into the region-header page, so the three PB addresses
  are not (block list, control, counter) as on M1.
- Op 35 (TA end, handler `0xe468`): `+4` PB Info, `+0xc` op 34's launch
  records, `+0x28` writable word; polls `GPU+0x14c60` bit 0 (reads `0x11`),
  writes TE_PSG `0x14cb0` = `0x40000000`. iOS emits it right after op 34,
  before the `0x801` wait. With stamps around them, op 34 and op 35 both
  complete; the `0x801` wait never returns and `GPU+0x10a08` stays 0.
- The event mask (fw `0x327e8`, from `0x1c17a`) is `0x181ec` (= `GPU+0x10a00`)
  and includes bit 5, so "TA done" is really not raised by the hardware.
- The lab now prints status lines on the phone's screen (`/dev/tty0`,
  `XD_SCREEN=0` to turn off).
- **Parameter-manager slots**: the TA handler sets fw table
  `0x8dd30[cmd+0x18] = cmd+0x20`; op 34 calls `0x177b4(1, op+0x28)`, which
  on a slot change loads the 0x88-byte block through `0x170d2` into the
  parameter manager: block `+0x1c/+0x20` -> `GPU+0x144a8` (TA) / `0x144d8`
  (3D), `+0x28` -> `0x144b0`, `+0x44` -> `0x144b4`, `+0x58/+0x5c` ->
  `0x144c0`, trigger `0x144a0`/`0x144d0`. With slot 0 (already current) it
  was never loaded. With slot 1 and a block {page list at `+0x1c`, 32 pages
  at `+0x28`/`+0x44`, heap base `+0x58`}, the manager runs: page-list
  entries must be `VA >> 12` (with `>> 15`/`>> 14` it faults at `0x3f00`),
  and `0x144b8`/`0x144c8` count during the run. TA-done still not raised.
- **3D pass** (`try --job 3d`): type 1 is handler `0x28fc` case 1
  (`0x2960`): microsequence `+0x14/+0x18`, context state `+0x1c`, value
  `+0x8b4`, completion `+0x8d8/+0x8dc`. Op 36 (`+0x34` = data-master slot
  for `0x177b4(0, x)`; `0xffffffff` = keep current) completes and kicks
  `0x10040`; "3D done" (`0x201`) not raised yet, background program not
  run.
- **PM slot block, decoded further**: iOS initialises it with `+0x1c` = page
  list GPU address, `+0x24` = list size, `+0x28` = page count (0 at first),
  **`+0x44` = `0xffffffff`**, `+0x58` = 0, `+0xc` = -1 (kernel
  `0xfffffff006b9fe7c`). `+0x44` -> `0x144b4` is the index of the last
  valid page-list entry: the manager pops pages from it (with -1 it read
  entry `0x3fffff`, faulting at list + `0xfffffc`; with a count instead of
  count - 1 it read one past the end, which gave the `0x3f00` faults).
  `+0x58` -> `0x144c0` is the base of an allocation counter (`0x144c8` =
  base + 32: the manager preallocates 32 pages). Page-list entries are
  `VA >> 12`. With 1024 entries the manager pops about 45 pages without
  faults, but the tiler still never raises "TA done".
- **Event bit 7** (`0x80`, seen by a probe at `0x23432`) is the tiler's
  out-of-parameter-memory event (32 pages): the IRQ path does not run the
  microsequence interpreter for it (only for `0x12c`); `0x3a80` handles it
  (acks the PM with `GPU+0x146b8` = 1, marks the busy block, signals a
  partial render). With enough pages it no longer occurs.
- **Slots are shared**: only the TA handler registers slot blocks
  (`0x8dd30[cmd+0x18] = cmd+0x20`); the 3D pass switches to its TA's slot
  through op 36 `+0x34`. `try --job ta3d` queues both; both kick (stamps
  after op 34, op 35 and op 36), neither completes.
- **USC service** registers (per cluster via `0x11000`; firmware dump
  `0x20cce`): VDM/PDM/CDM_SERV `0x11218/28/38`, debug status
  `0x11240/50/60`, all 0 after TA + 3D: no shader work requested.

### Session 14 (2026-11-20): the tiler completes a pass

`gpu-lab.py try --job ta` now ends with every stamp written: `0x34343434`
(op 34), `0x35353535` (op 35), **`0x44444444` after the `0x801` "TA done"
wait**, `0x22222222` (finalize), `0x33000033` (completion record); no MMU
fault. What it took, on top of session 13:

- **Stream**: Mesa's batch init before the terminate: VDM barrier
  `0x20000008` (USC cache invalidate) and a PPP state update (`0x600 |
  addr_hi, addr_lo` -> 6 words: header `0x16010000` = W clamp, occlusion
  query 2, output unknown, varying word 2; W clamp `1e-10`; zeros). The
  VDM then consumes 16 bytes (`0x14c28` = base + `0x10`).
- **PPP needs ISP_SCISSOR_BASE `0x15108` and ISP_DBIAS_BASE `0x15100`**
  (with them 0 it faulted at `0x3f00`, a scissor index * 16). Only op 36
  sets them, so the TA program writes them first with SKU op 6 (64-bit
  register write: `6 | 2 << 8 | reg << 12`, value lo, hi); the TA handler
  accepts a program that does not start with op `0x22`.
- **Parameter manager**: slot 1, block with page list (`VA >> 12`
  entries), count, last index = count - 1, counter base 0; 1024 entries.
- **Completion record** at TA command `+0x548` (`{address, -, value,
  flags}` like compute's `+0x26c`): the completion path `0x65f6` writes the
  stamp through it.
- PPP_CTRL `0x202` (Mesa).

**Tiler reliability (2026-11-20)**: the TA completes in roughly 1 run in 4
(more often 1 in 6-10); the other runs stop with fault word `GPU+0x17040` =
`0x87c2ff63` (or `0x07c2ff63`, `0x0e82ff63`) and `0x17044` = `0x3f`. The
firmware's fault decoder (`0x4cc8` in `0x4794`, string "Unexpected page
fault requestor") reads bit 0 = valid, bits 8-15 = requestor (table at fw
`0x2fb10`, valid up to `0x3e`), bits 16-20 = context. Requestor `0xff` is
outside the table, and mapping GPU VA 0 changes nothing, so this is not a
page fault but an error from a unit outside the table, most likely the
parameter manager or tiling engine. (Requestors seen otherwise: `0x01` PM
page-list read, `0x02` VDM, `0x03` CDM stream, `0x11` USC load/store.)
Ruled out: op 35 order, scissor/dbias per cluster (the registers are
global), page-list placement, PB page fill and order, render-target size,
TE_TPC (`0x14ca8`, set by op 5 now), allocation-counter base, page
aliasing (32 unique pages fail the same way after 7 pops). In successful
runs the PB `+0xa8` page receives 8-byte tail pointers into the region
headers at `0x14c98` (so `+0xa8` = tail-pointer cache, `0x14c98` =
tilemap) and the manager pops about 5 pages; failing runs pop more and
leave that page alone. `scripts/host/ta3d-retry.sh` reruns TA + 3D until
the tiler succeeds: after a successful TA, op 36 starts the 3D pass, which
does not complete yet (background program not run).

Next: the parameter manager's block/page format from iOS's kernel
(`AGXParameterBufferBlockPhysical` and `growImmediately`, which fill the
slot block's page list at run time), then the 3D pass.

**From iOS, not guessed (2026-11-20)**:

- **Page list** (`AGXParameterManagementPhysical` vtable slot `0xf0`,
  `0xfffffff006ba17d4`): one `u32` per 16 KiB page = (GPU VA of the page)
  `>> 12`, eight entries (32 bytes) per block; the slot block's `+0x1c` is
  the list's GPU VA (slot `0xc8`). A physical list pointer faulted at
  exactly that address (requestor `0x01`), which confirms GPU VAs. The lab
  now builds the list this way (64 unique pages for the 1 MiB heap).
- **Parameter-buffer structure** (TA command `+0x24`; descriptor `+0xdb8`
  = `PM+0xc0[PM+0x2c]`; filled at `0xfffffff006ba13bc`): iOS allocates one
  GPU buffer of `N * sizeA + N * sizeB + sizeC` (`N` = `PM+0x58`, sizes
  `PM+0x1f8/0x200/0x208`, computed at `0xfffffff006ba6640`) and for each
  instance `i` sets `+0xa8` = base + `sizeA * i` (the tail-pointer cache:
  the tiler writes 8-byte tail pointers there), `+0xa0` = base + `N *
  sizeA + sizeB * i`, `+0xb0` = base + `N * (sizeA + sizeB)` (shared),
  `+0xbc` = a firmware pointer; `+0x00..+0x60` and `+0x90` zero.
- **Slot block** (`0xfffffff006b9fe7c`): also `+0x54` = `PM+0x68`, `+0x60`
  = firmware VA of `PM+0xb0`, `+0x74` = 1, `+0x78`/`+0x7c` = `PM+0x16c` /
  `PM+0x164` `<< 5`, `+0x80` = a virtual call's result; not set by the lab
  yet.
  (`+0x60`, `+0x74` and `+0x78`/`+0x7c` are set since 2026-11-21: "The 3D
  pass completes".)

The tiler still finishes only some runs (fault word `0x87c2ff63`,
requestor `0xff`). Next: mirror every field iOS writes for the TA command,
the slot block and the region sizes before more phone runs.
(Settled the same day, "The tiler is reliable" below: the page-list
entries must be physical page numbers, and the parameter-manager pages
need PTE bit 62.)
- **Region sizes**: `PM+0x1f8/0x200/0x208` are written by a layout routine
  (`0xfffffff006ba65b0`, continued at `0xfffffff006ba6640`) that packs
  sub-buffers with sizes at `+0x138..+0x170` and alignments at
  `+0x180..+0x1b0` (each offset aligned up, then the next size added) and
  stores the results at `+0x1c8..+0x248`. Next: who sets those inputs (they
  depend on the render target's tile counts) for a 64x64 target.
  (Found 2026-11-22: "iOS's tiling setup, found" under "Full-screen
  renders".)

### The tiler is reliable (2026-11-20)

`try --job ta` completes every run (8 of 8). The random failures were
decoded with **iOS's own GPU fault decoder** (`0xfffffff006b92e48`): the
fault word `GPU+0x17040` (64-bit with `+0x17044`) has bit 0 = valid, bits
1-3 = type (table at `0xfffffff006fd2d00`: Page Invalid, AF fault,
Read-Only, PM protected, PM read out of range, PM write out of range, PM
client access out of range, PM context mapping not loaded), bits 4-6 =
flags, bits 8-15 = unit (names every 16 bytes at `0xfffffff006fd2910`,
from 0: INVALID0, PM, VDM_XT, CDM, IPP (`0x04`), FC, ..., TL1C0, UL1C0, PBE0, VCE0, TE0, VDM0, PPP0,
IPF0, VF0, ISP0, then the same for cluster 1 and 2), bits 16-20 = MMU
context, bits 24 and up = address (low 6 bits clear); `GPU+0x17048` bits
0-27 << 12 = a second address. Our `0x3f_87c2ff63` = **AF fault, context
2, address `0x3f80`**: a parameter-manager client working in PM space.

- **Page-list entries are physical page numbers** (`PA >> 12` per 16 KiB
  page); the list pointer (slot block `+0x1c`) is a GPU VA. With GPU VAs
  in the entries the PM client faulted at random.
- **PTE bit 62 = parameter-manager page**: PM clients need it ("AF
  fault" without), other units must not touch such pages ("PM protected",
  e.g. unit `0x17` = TE0). The lab sets it on the PM heap only. (With
  physical entries the heap is reached physically; bit 62 is kept as iOS
  marks its PM regions.)
- All 32 MMU contexts get the same page tables (harmless; context 2 is
  the PM's).
- iOS's TA program order: op 34, wait `0x801`, op 35.

### 3D pass: register values from iOS (2026-11-20)

iOS's command builders take most TA/3D register values straight from the
command descriptor, but several are constants or fixed encodings:

- **TA builder** (`0xfffffff006b95704`, x2 = TA descriptor): `0x10140` =
  0x200 (0x100 / 0 by desc `+0x850`), `0x14820` = constant
  `0x1e3ce508_1e3ce508`, `0x14c98` = desc `+0xcf0`, `0x14ca0` = desc
  `+0xce0`, `0x10148/0x10138` = desc `+0xd80`, `0x10110/0x10118` = desc
  `+0xc48`, **`0x14c38` = 1**, `0x14c30` = desc `+0xc08`, `0x14c20` = desc
  `+0xba8 & ~3`; block A: **`0x14c88` = 0x20000, `0x10130` = 0x88**
  (constants at `0xfffffff00554c270`; M1 has rgn_size in its TE_PSG),
  `0x10120` = desc `+0xcd2 << 3 | +0xcd8 | 2` (| 0x800), `0x10128..0x14c70`
  = desc `+0xd90`, `0x14c80` = desc `+0xda0`. The lab uses these; the TA
  still completes every run.
- **3D builder** (`0xfffffff006b919bc`, x2 = 3D descriptor): `0x10008` =
  32x32 utiles `0xa000` | log2(samples) (the lab had 0xa001 = 2 samples),
  bg program `0x15368/70` = desc `+0x580`, `0x15108/0x15100` = desc
  `+0x430/+0x428 & ~3`, `0x15110` = 0, `0x16040` (tilemap) = desc `+0x810`,
  **`0x16048` = desc `+0x7b8 >> 2`** = M1's ISP_RGN `(4 * rgn_size) << 24`
  shifted, i.e. `rgn_size << 24`. With plain `rgn_size` there the IPP
  (unit 4) faulted at VA `0x200040`; with `rgn_size << 24` no fault.
  (Corrected 2026-11-21, "The 3D pass completes": the plain `rgn_size` is
  right; `<< 24` only hid the IPP's accesses.)
  Block A tail: `0x15358` = 0x1f, `0x14658` = 0, `0x14610` = 0.
- **Background/end-of-tile program words** (Metal driver
  `BlitUSCStateLoader<G10>::setupBlitCommand`, `0x209e25e14`): first word
  = program `+0x780 | +0x798 << 15`, second word = (USC offset of the
  state-load program, 32 bits) `& ~0x3f | program +0x788 & 0x3f`: the
  same shape as the compute launch's header and program word.
- **op 36** (`0xfffffff006b91308`): `+0x04/+0x08` -> command `+0x3b0`/`+0x68`,
  `+0x0c` = desc `+0x808`, `+0x14/+0x18` -> command `+0x860`/`+0x864`,
  `+0x1c` -> command `+0x890`, `+0x24` -> the command itself, `+0x28` =
  command `+0xc`, `+0x34` = desc `+0x7f8` (PM slot), `+0x48/+0x4c` ->
  command `+0x748`/`+0x8c0`, `+0x64` = command `+0x8b4` (chain value),
  `+0x68` = command `+4` (u64), `+0x70` -> a firmware object `+0x6c`.
  (Offsets from the table at `0xfffffff00554c1d0`.)

Status: the TA finishes, op 36 runs, no MMU fault, but "3D done" (`0x201`)
does not arrive yet and the background program does not run.
(Settled 2026-11-21: "The 3D pass completes" below.)

**Where the 3D pass stops** (2026-11-20, later):

- It starts and reads the tilemap: with `0x16040` pointed at an unmapped
  page the IPP (unit 4) faults exactly there. Then it stalls with no fault.
- It never fetches the background or end-of-tile program: pointing either
  program word at an unmapped USC offset gives no fault. The USC's
  `AGX_CR_USC_{VDM,PDM,CDM}_{SERV,DEBUG_STATUS}` (`0x11218/28/38`,
  `0x11240/50/60`, the names from the firmware's hang dump at `0x20cce`)
  stay 0: no pixel work reaches the shader cores.
- The same stall happens with a zeroed tilemap and with the 3D pass alone
  (`try --job 3d`, no TA first), so neither the tiler output nor the shared
  PM slot causes it.
- Status words that move: `GPU+0x16068` idles at `0x8000000f` and reads
  `0x5` after the stall; `GPU+0x147a0` goes `0xff` -> `0xbd`. Neither the
  firmware nor the kernel reads them. `0x15030` reads `0x800001ff` at idle
  too (iOS polls it for that value after 3D done).
- Power-up values of the 3D registers (what they hold before a 3D pass):
  `0x15120/0x15128` = `0x378930a3` (float ~1.6e-5), `0x15130/0x15138` =
  `0x38ddb3d7` (tan 60 / 16384: the merge floats, Mesa: tan 60 / size),
  `0x15140/0x15148` = `0x48800000` (262144.0), zls_ctrl `0x15318` =
  `0x20000000_00022000`, bgobjvals `0x100`. The lab now uses these instead
  of zeros (no change to the stall).
- Ruled out by experiment: isp_ctl 0 / `0xc000`, bgobjvals `0x100` /
  `0x300`, program header words `0`, `3`, `0x8003`, `0xffff0003`,
  tile_config with and without "process empty tiles", op 36 `+0x54`
  (per-cluster `0x15028` = 3 or 6).
- Op 36 handler (`0xe756`): `0x10210` = op `+0x28` << 8 | op `+0x30` & 0x3f,
  `0x177b4(0, op+0x34)` (a 3D pass on its TA's slot takes the shared path:
  `0x14620`/`0x14628`, `0x1700e`), `0x15fa4(op+0x0c, 1)` programs the PB
  registers from op `+0x0c` (so it is the PB Info), per cluster `0x15000` =
  cluster, `0x1502c` = 0, `0x15028` = 3 or 6, then kick `0x10040`.

Next: the real fragment program words. Compile a Metal fragment/blit
program with Apple's compiler (`scripts/host/g10-compile.py` handles
compute today) and read the reply fields iOS copies into the background
program words (`+0x780/+0x788/+0x798`); and the Metal driver's blit
render-pass values for the remaining 3D descriptor fields.
(Done in the next two paragraphs; `g10-compile.py` builds render pipelines
since then.)

**Fragment programs from Apple's compiler**: `scripts/host/g10-compile.py
shaders.metal FRAGMENT --vertex VERTEX` builds a render pipeline (script
`*.mtlp-json` with `render_pipelines`, one BGRA8 attachment) and writes the
vertex and fragment GPU objects. A constant-red fragment shader compiles to
30 bytes: `52 00 00 3c 00 00` / `52 02 00 00 00 3c` (two movs: half 1.0 into
r0/r1 high halves), `48 00 c2 00 48 0c 00 00` (the colour output),
`09 02 00 00 00 00 f0 ff`, `08 01` (stop). The per-stage `__GPU_METADATA`
flatbuffers hold what the Metal driver's program-variant constructors
(`ObjectProgramVariant<G10>` ctor at `0x209eb00e4` etc.) copy into the
program object (`+0x780/+0x788/+0x798` -> background/EOT program words).

**Background/EOT program words from the Metal driver** (2026-11-20):
`BackgroundObjectProgramVariant<G10>` ctor (`0x209eb81cc..0x209eb8268`) and
`BlitFragmentProgramVariant<G10>` ctor (`0x209ebabb4..0x209ebac7c`) fill the
program object from the compiler info (`[obj+0x270]`): `+0x780` = resource
counts: bits 1-3 = ceil(uniform registers / 32) (at least 1; 8 -> 0), bits
4-8 = ceil(texture states / 8), bits 9-11 = ceil(samplers / 4); the blit's
`+0x798` is the same word | `0xffff8000` (fragment: Mesa's "unknown 0xffff"
in the high half); `+0x788` = (code size >> 6) & 3 when the code is under
256 bytes | register chunks << 2. setupBlitCommand: word 0 = `+0x780 |
+0x798 << 15` (32 bits), word 1 = USC offset & ~0x3f | `+0x788` & 0x3f. A
program without uniforms, textures or samplers: word 0 = `0xc0010002`.
With that (and EOT 2 or `0xc0010002`) the 3D pass still stalls the same
way, so the stall is before the program words matter.

Also ruled out: PPP_MULTISAMPLECTL `0x10018` = 0x88. Op 37 (`0xeabe`)
reads `GPU+0x16058` bit 0 as "3D finished"; no register tables in the
kext or firmware (the power-up values come from code or reset).
(The cause of the stall, found 2026-11-21: the values in `0x16048` and
`0x16040`. "The 3D pass completes" below.)

### Capturing iOS's own render pass (2026-11-20)

The phone still has iOS 16.1.1; `.cache/bin/palera1n -l` boots it
jailbroken (rootless), palera1n's SSH server listens on port 44 (root,
password `alpine`). `scripts/host/usbmux-forward.py` reaches it over USB
through macOS's usbmuxd (no libimobiledevice needed), `scripts/host/
ios-ssh.sh` runs commands, `scripts/host/ios-capture.sh NAME [W H] [--draw]`
builds and runs `tools/ios-capture/capture` (a Metal program: clear a W x H
BGRA8 texture, optionally draw a triangle) and pulls its dumps into
`.cache/ios-capture/NAME` (git-ignored: process memory).

- **Metal from an SSH shell** needs the entitlement
  `com.apple.security.iokit-user-client-class` listing
  `AGXDeviceUserClient`, `IOGPUDeviceUserClient`, ... (without it
  `IOServiceOpen(type 1)` fails with `kIOReturnNotPermitted` from the
  sandbox's IOKit check). With it the clear works: pixels `ff4080bf`.
- **Kernel memory reads panic easily**: `task_for_pid(0)` returns a
  working kernel task port on palera1n (also libkrw's tfp0 plugin), but a
  read of an address without memory behind it is a fatal "Kernel data
  abort" (the first probe read `0xfffffff000000000`, the start of the
  reserved kernel-image entry). `mach_vm_region` on the kernel task is
  harmless, but scanning every kernel-map region whose pages are all
  resident (`tools/ios-capture/kscan.m`) panicked too, differently:
  "vm_map_clip: Attempting to clip an atomic VM map entry" (a kernel-task
  read of part of an atomic kernel-map entry). The slide is not
  available from `kas_info` (blocked), libkrw `kbase` (ENOTSUP),
  `TASK_DYLD_INFO` (0) or stackshots (unslid placeholder); panic reports
  (`/private/var/mobile/Library/Logs/CrashReporter/panic-full-*.ips`,
  device identifiers: read, never commit) give the slide of the boot that
  panicked. Only read kernel addresses that are known to be valid.
  (2026-11-28: reads of whole kernel-map entries work without a panic,
  `tools/ios-capture/kscan2.m`, and found iOS's firmware TA and 3D
  commands: G10-CAPTURES-SET4.md, "Kernel reads".)
- The driver's GPU memory is VM tag 100 in the process. GPU addresses are
  `0x15_xxxx_xxxx`; in that run CPU = GPU - `0x15_0000_0000` + `0x100d7c000`
  (the clear-colour state block points at itself).
- **The render record** (dumped right after `endEncoding`, before commit):
  a 0x4000-byte region with only 33 nonzero words. Record base = region
  `+0x18` (region `+0` = `{0x10000, 0x800, 4}`). Background program pair at
  record `+0x508` = `{0x22, 0x74084}` (word 0 = counts 0x22, word 1 = USC
  offset `0x74080` | 1 register chunk << 2); the same pair at record
  `+0x2a0`; render size 64/64 at `+0x658/+0x65c`, tile size 32/32 at
  `+0x6a8/+0x6ac`; GPU buffer addresses at `+0x20`, `+0x80`, `+0x88`,
  `+0x1b0`, `+0x2b0`, `+0x2b8`. Fields that go straight to 3D registers
  (16.7.16 copier `0xfffffff006b5106c`: descriptor -> the struct the 3D
  builder reads, `[descriptor+0x408]`): isp_ctl `0x15020` = 0, `0x15048` =
  0, zls_ctrl `0x15318` = 0, `0x15320` = 0, `0x11f70` = 0, per-cluster
  `0x11890` = 0. The other 3D sources (`+0x7b0..+0x7f0`, `+0x800..+0x838`,
  tile size, scissor/dbias) come from separate setters, not mapped yet.
  (Mapped since: the table "How the kernel fills the 3D descriptor" below,
  the render-target setter under "iOS's 3D registers, derived from the
  16.1.1 kernel", 2026-11-21, and the tiling setup under "Full-screen
  renders", 2026-11-22.)
- Other pieces in the dump: a VDM control stream (`4800c040 00000002
  00068004 ...`), two copies of a ~0x260-byte fragment-state block holding
  the clear colour as floats, and a state program `0x000000f0_0001003f` +
  `08 01` (launch: 3 register chunks, main shader at USC `+0xc0`), the
  same shape as the lab's state programs.
- `tools/re/copymap.py` tracks straight-line struct copies; `XD_KC` makes
  the RE helpers read another kernelcache (the phone's 16.1.1 one is pulled
  to `.cache/ios1611/` with `ios-ssh.sh`).

**Variant captures** (`scripts/host/ios-capture-set.sh`: 64x64 clear,
128x96 clear, 64x64 + one triangle, load instead of clear, store
don't-care; `scripts/host/ios-capture-diff.py` lines the records up):

- Record `+0x658/+0x65c` = render width/height. A draw does not change the
  render record at all (geometry lives elsewhere). The triangle rendered
  (centre pixel `ff00ff00`).
- Record `+0x508/+0x510` (background program) and `+0x2a0/+0x2a8` (the
  other program pair) point at 64-byte USC slots `0x74040/0x74080/0x740c0`
  (clear: both `0x74084`; load: both `0x74044`; don't-care: `+0x2a8` =
  `0x740c4`). The slots are state programs made of 8-byte USC control
  words with 0x15... data addresses (`scripts/host/ios-capture-gpu.py`
  maps GPU addresses through the clear-colour block, which points at
  itself):
  - clear's background program: `17 00 00 c1 44 09 00 15` (load uniforms,
    the clear colour, from `0x15000944c0`), `03 00 60 40 46 09 00 15` (more
    state), `2f 01 09 00 71 0e 00 00` = **fragment launch word**
    `0x00000e71_0009012f` (2 register chunks, main shader at USC `0xe40`;
    the compute launch word plus bits 8, 19 and 32, mode 3), `08 01`.
  - two more programs (`+0x00`, `+0x40` of the page): uniform load, `13`
    (texture/PBE state from the colour block `+0xc0`), `03`, launch
    (3 chunks, main `0x140c0`), `38 00` wait, `40 c0 40 40 01 00` branch.
- The clear's pixel shader: `42 00 04 00 42 02 06 00 42 04 08 00 42 06 0a
  00` (the four colour components from uniforms to the outputs), `09 02 00
  00 00 00 f2 ff` (pixel end; Apple's compiler emits it too), `08 01`.
  Shader-heap programs are 64-byte aligned with a header word (`0x80`,
  `0xc0`) in the slot before. A larger shader ends in a store
  (`21 01 00 41 0f c8 00 80 ...`): the end-of-tile store.
- The lab now builds its background program the iOS way (XD_3D_BG=ios,
  default): state program = fragment launch word (`g10_frag_launch`) +
  stop, pixel shader at USC `0x400` = the marker store + pixel end; header
  word `0x22`.

**How the kernel fills the 3D descriptor** (offline, 2026-11-20). The 3D
builder (16.7.16 `0xfffffff006b919bc`, AGX3DChannelG10 slot `0x160`) is
called from the firmware-command builder (`0xfffffff006b5106c`, x1 = the
firmware 3D command `[descriptor+0x408]`, x2 = the kernel descriptor), so
every 3D register source is a descriptor field. The descriptor is filled
by AGX3DCommandDescriptor virtual methods, each copying one substructure
of the user command record:

| slot | 16.7.16 | 16.1.1 | copies (descriptor <- argument) |
| --- | --- | --- | --- |
| `0xd8` | `0xb52274` | `0xb64244` | `+0x76c`, `+0x768`, `+0x770`, tile-config bytes `+0x78d` <- `+0x10`, `+0x850/0x851` <- `+0x11`, `+0x840`, `+0x848`, `+0x878..` |
| `0xe0` / `0xe8` | `0xb522d0` / `0xb522e8` | `0xb642a0` / `0xb642b8` | tile size `+0x418..+0x420` <- `+0x4c..` / `+0x54..` |
| `0xf0` | `0xb52300` | `0xb64300` | S = AGX3DCommandCommonRec: `+0x460..+0x4d8` <- S`+0..+0x78`, `+0x560/+0x570` <- S`+0x80/+0x90`, **background `+0x580` <- S`+0xa0`**, end-of-tile `+0x6d8` <- S`+0xc0`, scissor/dbias `+0x428/+0x430` <- S`+0xd8/+0xd0`, zls `+0x5c0..` <- S`+0xe8..`, depth/stencil `+0x5e0..+0x6a8`, isp_ctl `+0x6c0` <- S`+0x1b0`, `+0x6d0` <- S`+0x1c0`, `0x11f70` source `+0x6b8` <- S`+0x1a8`, `+0x710` (bgobjdepth/vals) <- S`+0x2c8`, cluster `+0x720..` from the second argument, tile-config bytes `+0x788..+0x796`, `+0x852` <- S`+0x2d0..0x2dd` |
| `0xf8` | `0xb52508` | (same) | calls slot `0xf0` with the same argument, then `+0x438` (oclqry) <- `+0x2f0`, `+0x590..+0x5bf`, `+0x4e0..` |

16.1.1's render path (`0xb64640`, also `0xbbf100`) calls them with the user
record R: slot `0xe0` (R`+0x638`), `0xd8` (R`+0x5d8`), `0xf8` (R`+0x1c0`, so
S = R`+0x1c0`, background at R`+0x260`). The record layouts differ between
16.1.1 and 16.7.16, so the phone's captures must be read with the 16.1.1
code. These offsets do not line up with the page dumped after
`endEncoding` (background pair at its `+0x520` but tile size 32/32 at
`+0x6c0`): that page is most likely the Metal driver's encoder state, and
the record the kernel reads is written at commit. Next: find the record in
the post-commit dump (search for R's layout: background pair, then tile
size at background `+0x424`) or in the submit call's buffer.

**Full-memory capture** (`capture OUTDIR 200 136 --all`: every read/write
region too, 193 MB): the background pair occurs only in the encoder page
(both before and after commit), so the kernel reads that page itself (it
copies the pair as one 16-byte block). The page holds two S-shaped blocks
(program pair at `+0xa0`) at page `+0x218` and `+0x480`; the first has
`0x15000a0000` / `0x1500184000` at S`+0xb0/+0xb8` (descriptor `+0x6f8/+0x700`).
The 16.1.1 S copier (`0xfffffff006b642d0`) matches 16.7.16's (end-of-tile
`+0x6d8` <- S`+0xc0`, bgobj `+0x710` <- S`+0x2b8`, tile-config bytes from
S`+0x2c0..0x2cd`), and 16.1.1 has two record paths: `0xb64640` (tile
R`+0x638`, tile config R`+0x5d8`, S = R`+0x1c0`) and `0xb646c4` (tile
R`+0x348`, tile config R`+0x2e8`, S = R). Neither puts non-zero data in the
end-of-tile, scissor or tile-config fields of this page, and the render size
(page `+0x670`) is at an offset no copier reads. Open: which descriptor
class and path the submit call picks for this command type (record header
`{0x10000, 0x800, 4}`), i.e. IOGPU's command-type dispatch.
(Not answered as asked. The register values were taken from the kernel's
builders instead, "iOS's 3D registers, derived from the 16.1.1 kernel"
below, and on 2026-11-28 iOS's finished firmware 3D command was read from
kernel memory: G10-CAPTURES-SET4.md, "Kernel reads".)

### First GPU-drawn image on the screen (2026-11-21)

`gpu-lab.py try --job fb` runs a compiled Metal compute kernel
(`scripts/host/kernels/fbpattern.metal`, built with `g10-compile.py ...
fbpattern -o .cache/frag/fbpattern.g10p`) with one thread per pixel over the
whole display (1125 x 2346 = 2.6 million threads, groups of 375, 3 register
chunks) and writes straight into the simpledrm framebuffer: physical
`0x8b1687d80`, **XRGB2101010** (red bits 20-29, green 10-19, blue 0-9: the console's grey reads `0x2aaaaaaa`), **stride 4544 bytes = 1136 pixels** (the reserved range is 4544 x 2346 bytes; simpledrm's 4500 shears every row by 11 pixels, which a photo of a calibration image showed as diagonal stripes), mapped at GPU `0x18_0000_0000`
through its own L1 (heap `0x15c000`) and six 1 KiB L2 tables (heap
`0x10d000..`), 646 pages. The microsequence completes (stamps `0x11111111`,
`0x44444444`, `0x22222222`), no MMU fault, and the physical framebuffer holds
the expected gradient + checkerboard in every sampled row; the phone's
screen shows it. `/dev/fb0` reads simpledrm's shadow copy, not the scanout
memory; `dmesg -n 1` keeps kernel messages from scrolling the console over
the picture (`XD_SCREEN=0` turns the lab's own status lines off).

**A triangle**: `XD_FB_KERNEL=fbtriangle XD_MAIN_CHUNKS=4 gpu-lab.py try --job fb`
(`scripts/host/kernels/fbtriangle.metal`) rasterizes one triangle on the GPU
in compute: per pixel, edge functions decide coverage and barycentric
weights blend red, green and blue corners over a dark background. The first version packed 8-bit XRGB and showed a red background with
stripes; with 10-bit channels the centre column runs from red `0x33e/0x3ff`
at the top to equal green and blue at the base. This is shading in compute, not the TA/3D
pipeline, which still stalls (see above).
(The TA/3D pipeline completed later the same day: "The 3D pass completes"
below.)

**Display geometry** (m1n1's boot log): the panel scans out 1125 x 2436,
30-bit, stride 1136 pixels, from `0x8b1624000` ("fb init: 1125x2436 (30)
[s=1136] @0x8b1624000"); m1n1 hides the notch by giving Linux the area from
row 90 on ("Hiding notch, 1125x2436 -> 1125x2346 (+90, 16:34)"), i.e.
`0x8b1624000 + 90 * 4544 = 0x8b1687d80`. A photo of the calibration image
(four quadrants, cross, frame) confirms colours and geometry with stride
1136; the frame's edges disappear under the notch and the rounded corners.

### The 3D pass completes (2026-11-21)

`gpu-lab.py try --job ta3d`: tiler and 3D pass both finish, no MMU fault,
no firmware crash: 3D-done wait passes (`0x44444444`), finalize
(`0x22222222`), completion record (`0x33000033`). What it took, found by
comparing with Orchard's working A10 driver (github.com/OrchardLinux/gpu,
`a10/RENDER.md`):

- **0x16048 = rgn_size (20)**, iOS's descriptor `+0x7b8 >> 2` = Orchard's
  A10 `ISP_RGN` 0x14 ("RTM+0x18 >> 2"). The earlier `rgn_size << 24` only
  hid the IPP's real accesses and left the 3D unit stalled.
- **0x16040 = the parameter manager's macro-tile array** (PB Info `+0xa8`,
  which the tiler fills with 8-byte entries: high word = region-header
  address >> 8, low word = offset | index << 24, 0x80 in the last), not the
  region headers. Pointed at the headers, the IPP read them as macro-tile
  entries (header bytes `b0 00 00 00 | 00 60 ..` -> address 0x600040).
  The PB pages are MLIST (`+0xa0`: physical page numbers of the pages the
  tiler used), macro-tile array (`+0xa8`) and VHEAP table (`+0xb0`), as on
  the A10. They must start zeroed (`XD_PB_FILL=0`).
- **The 3D command's `+0x20`/`+0x24`** (PM slot block, PB Info) are read at
  retirement (fw `0x3422`/`0x3522`); PB Info `+0xbc` must point to a block,
  slot block `+0x60` to a buffer (iOS `0xfffffff006b9fed0`), `+0x74` = 1,
  `+0x78/+0x7c` = counts << 5.

Ruled out on the way: the framebuffer-style YUV<->RGB tables the power-up
path loads into `0x12100..`/`0x13100..` (P `+0x38..`/`+0x338..`, colour
conversion matrices), op 38 (iOS's type-2 3D command, block A with
`0x16030`/`0x14648`, also implemented: `XD_3D_V2=1`), the tilemap contents.
The background program's marker is not written yet.

**After the 3D pass completes** (2026-11-21, later):

- The 3D pass now fetches its programs: tripwires (unmapped USC offsets)
  fault in unit `0x31` (UL1C2) for the background word, the end-of-tile
  word and the background program's fragment launch target.
- But no store from a background pixel shader lands, and a store aimed at
  unmapped memory does not fault: no pixel lane executes it. Tried: my
  marker shader with the pixel-end instruction, Apple's compiled fragment
  store (`XD_3D_BG=fstore`: `45 11 00 09 00 c0` through u0:u1, loaded by
  the state program from STATE_BASE as for compute), ISP_BGOBJDEPTH 1.0
  (Orchard's A10 value, now the default), BGOBJVALS 0x100/0x300/0x400/0x700,
  tile_config load-action bits 0x080/0x100/0x140/0x180 (with 0x10000).
- Next: pixels the way iOS clears: the background pixel shader writes the
  tile buffer (iOS's clear shader: four `42` moves from uniforms, pixel end)
  and the end-of-tile program stores tiles through the PBE with an image
  descriptor (iOS's end-of-tile state program: uniform load, `13` image state
  from the colour block `+0xc0`, launch of the store shader `... 21 01 00 41
  0f c8 00 80 ...`, wait, branch). The descriptor format is the A10's
  (`fb05050a 00007e01 <address> ...`, Orchard RENDER.md).


**Pixels out of the 3D pipeline: the end-of-tile PBE store** (2026-11-21):

- iOS's end-of-tile pair is in the post-commit render record at `+0x4f0`
  (header `0xffff8212`, program `0x74004`); the partial-render pair is at
  `+0x288`. The background pair `{0x22, 0x74084}` follows each.
- State-program data loads are 8-byte words `opcode | dest << 9 | count <<
  21 | (address >> 2) << 26` with a full 40-bit address: `0x03` uniforms
  (any stage; dest counts 32-bit uniforms), `0x17` texture/image state,
  `0x13` sampler state (corrected 2026-11-23: fragment uniforms loaded
  with `0x17` never arrive, with `0x03` they do). iOS's end-of-tile program: `0x17` 4 dwords
  of image descriptor, `0x13` from block `+0xc0` (`000e0000 00000340`),
  `0x03` 4 dwords from `+0xc8` (pointer to `+0xd0` = `2, 1`, then the clear
  colour as f32), fragment launch of agc.eot (3 chunks), `38 00`, jump to a
  program that only stops. agc.eot = `02 00 04 00` + `71 01 00 41 00 74`
  (emit the tile through the PBE) + `08 01`. It runs once per tile: one
  lane. Without the `71` instruction nothing is stored.
- **Image descriptor address = `{w3:w2} << 4`** (tripwire w2 `0x20000`, w3
  5: PBE2, unit `0x32`, page fault at `0x50_0020_0000`). w0 = `0xfb` (width
  − 1 low bits) | swizzle << 16 | format << 8 | layout `0x0a` (twiddled),
  as on the A10; w1 = `(w−1) >> 5 | (h−1) << 9`.
- `scripts/host/gpu-lab.py` (`XD_3D_EOT=ios`, default): the program and data
  block at GPU data page 16, the 64x64 target at page 17 (pre-filled 0xa5).
  The 3D pass completes and the PBE writes the first 32x32 tile (4 KiB).
- **The background pixel shader runs on every pixel and writes the tile
  buffer** with its pixel-end instruction `09 02 00 00 00 00 fX ff` (a tile
  store, AGX `st_tile`-like): `f2` converts r0..r3 (f32) to four halves,
  `f0` stores r0:r1 as four f16 halves. Device stores from fragment shaders
  never land (neither form, background or end of tile).
- **PBE reads**, with format byte `0x05` (iOS's BGRA8): source 0 = tile half
  `sel`, source 1 = half `sel + 2` (sel = first word of the `+0xd0` block;
  iOS 2), source 2 = source 0 again, source 3 = 1.0; f16 converted to unorm8.
  Swizzle byte = 2-bit source index per output byte: `05` = (1,1,0,0), `44`
  = (0,1,0,1), `e4` = (0,1,2,3). Format byte `46` (A10 RGBA16F) and `06`
  store zeros. So far two colour channels plus alpha: the full RGBA8 layout
  is open.
  (Settled later on 2026-11-21: "Full colour from the 3D pipeline" below.
  What was missing were the descriptor's channel selects.)
- iOS's clear colour lives only in the end-of-tile block, and the clear
  shader's uniforms (8 dwords at `+0x4c0`) hold a descriptor, not the colour.
- **On screen** (2026-11-21): `XD_3D_PBE_FB=x,y` points the descriptor at
  the framebuffer (mapped at FB_VA through L1 `0x16c000`), linear layout
  `0x02`, **row pitch = (bytes / 16) − 1 at w3 bit 12** (with 70 << 15
  the rows landed 8976 = 561 * 16 bytes apart), dword 5 `0xc0000000`.
  The background shader `52 00 00003c00` (r0 = halves 1.0, 0), `52 02 0`,
  tile store `09 02 00 00 00 00 f0 ff`; PBE selector 0, format `0x05`,
  swizzle `0x15` (bytes 0-2 from source 1 = 0, byte 3 from source 0 =
  1.0) gives `0xff000000` per pixel, red in XRGB2101010: a 32x32 red square
  at (500, 1100), verified by reading the framebuffer back. Only the first
  tile of the 64x64 render is stored: tiles without geometry are skipped
  (as Orchard saw on the A10), so the next step is geometry through the
  tiler.
  (Explained 2026-11-22, "Clears without geometry" below: these passes had
  no working tiler stream. With the PPP terminate of iOS's clear stream the
  tiler writes region headers for every tile, and every tile is stored.)
- Format byte scan (low nibble only matters: `15`, `45` = `05`): `04`
  16-bit-looking values, `07` zeros, `0c` 8-byte pixels of zeros, `0d`
  8-byte pixels `20 50 20 ff`.
- Colour control: with tile halves (1.0, 0) the swizzle picks each output
  byte: `0x15` red `ff000000`, `0x45` green `00ff0000`, `0x50` blue
  `0000ffff`, `0x00` white; four 3D passes drew the four squares in a row
  at y = 1150 (read back from the framebuffer).
- Only tile 0 of the render is stored. The region headers are 5-byte
  pointers, not flags: a hand-made macro-tile array (`XD_3D_RGN_FILL`) with
  every header `b0` (the tiler's tile-0 value) still stores one tile, `60`
  and `70` fault in IPF2 (unit `0x3a`, type 6), `f0` hangs the pass. The
  tiler only writes a real stream for tile 0, so the other tiles need
  geometry: a VDM draw.
- iOS's draw (v-draw64) uses AGX-style VDM blocks (top 3 bits: 2 VDM state
  `0x4800c040`/`0x48004000`/`0x5000c060`, 1 barrier `0x20000160`, 3 index
  list `0x6e440600` with 3 vertices). VDM state words are followed by
  (count | address bits 32-39 << 8, address low) pairs naming state blocks
  (`0x15_0016_c000` ...) that the capture did not dump (outside the tags
  it saves): a `--draw --all` capture is needed for them.
- Empty tiles (Orchard A10: ISP_CTL bit 17 `process_empty_tiles`; a render
  without draws stores one tile). On the G10 the same: a linear 64x64
  target (`XD_3D_PBE_LIN=va,pitch`) gets only tile 0; tiles 1-3 are not
  stored anywhere (no PBE fault for tiles placed over an unmapped page).
  Not the switch: 0x15020 / 0x15048 = `0x20000`, `0x100000`, `0x23000f`;
  tile_config `0x10038` already has `0x10000`. iOS stores every tile of a
  clear with isp_ctl 0, so its switch is elsewhere (to find in the kernel's
  3D builder, offline).
  (Found: tile_config `0x10038` bit 16, which the lab already set, and a
  PPP terminate in the tiler's stream. "Clears without geometry",
  2026-11-22.)

**iOS's triangle, fully captured** (2026-11-21, `v-draw64all`,
`v-draw128all`, `v-c64all`: `ios-capture.sh NAME W H --draw --all`):

- The VDM stream is **Rogue's** (Mesa `csbgen/rogue/vdm.xml`) and the PPP
  state **plain Rogue PPP** (`ppp.xml`), as Orchard found on the A10. The
  draw's stream: `20000160`; VDM_STATE0 `48004000` (vs_data_addr_present) +
  `2`, vertex state-program word (USC `0x68040` | 1 chunk << 2), `4`; seven
  PPP_STATE0/1 pointers {word count | address bits 32-39, address}:
  varying words `000c0000 0 0`; PDS-state pointers 0/1 `000000c0 ffff8002
  000740c4 0 0` (the fragment program pair, same form as the end-of-tile
  pair); OUTPUT_SEL `00020000 04010000`; ISP `0000001f 00040000 002e0f00
  0e000000 002e0f00 0e000000`; region clip + viewport `00000c00 80000001
  00000001 32.0 32.0 32.0 -32.0 0 1.0`; W clamp + PPP_CTRL `00210000
  1e3ce508 000004a0`; ISP depth bias/scissor `00000020 0`; INDEX_LIST0
  `6e440600` (no index buffer, topology 6) `3 0 0 0xaa`. A PPP terminate
  `02000000 <clip right << 18 | bottom> 0` ends the stream (128x128:
  `000c0003`).
- The heap is mapped in 32 KiB chunks with different CPU offsets: locate
  blocks by content (the viewport floats, the ISP words), then the chunk's
  GPU base from a pointer to it.
- USC programs: vertex state program (USC page `0x68000` + `0x40`) `1f 00 01
  00 d0 00 00 00` `08 01` = launch of vmain (USC `0xc0`), 1 chunk, mode 1;
  fragment state program (page `0x74000` + `0xc0`) `1f 05 09 00 41 00 00 00`
  `58 f3 02 00` `08 01` = launch of fmain (USC `0x40`). fmain: `d2 00 00 00
  00 3c` (half 1.0) ... `09 02 00 00 00 00 f0 ff` `08 01`.
- iOS's clear executes no draw (post-commit the kernel links the stream head
  past the template blocks to one PPP terminate and STREAM_TERMINATE), yet
  stores every tile: the G10 does have an empty-tile switch, not yet found.
  (Found 2026-11-22: that PPP terminate is what does it, with tile_config
  bit 16. "Clears without geometry" below.)
- `gpu-lab.py XD_TA_DRAW=1` builds this stream (`ta_draw_stream`,
  `draw_programs`; iOS's vmain byte for byte, our fragment main writing half
  0 = 1.0). Lab pages moved to heap `0x1b0000+` (the preempt buffers cover
  `0x160000-0x1a0000`).
- **First triangle through the tiler and the 3D pipeline** (2026-11-21):
  `XD_TA_DRAW=1 XD_3D_PBE_FB=500,1100 XD_3D_PBE_W0=0xfb15050a
  XD_3D_PBE_SEL=0,1 XD_3D_BG=clear XD_3D_BG_PX=<r0..r3 = 0, tile store>
  gpu-lab.py try --job ta3d`: the TA runs iOS's vertex shader on 3 vertices,
  bins the triangle, the 3D pass runs our fragment main on its pixels and
  the PBE stores the render into the framebuffer. Read back (64x64 at
  (500, 1100)): rows y 0-15 black, then red spans growing one pixel per
  side per row (8 px at y = 24 from x = 28, 16 at y = 31, 24 at y = 40
  from x = 20), black again from y = 48: exactly (-0.5,-0.5) (0.5,-0.5)
  (0,0.5) through the viewport, across all four tiles.
- Render size follows `XD_SIZE` in the 3D job and the image descriptor too
  (w0 bits 27-31 = (w − 1) & 0x1f, w1 = (w − 1) >> 5 | (h − 1) << 9): the
  same triangle at 256x256 (rows 64-191, 128 px base) and 512x512 (rows
  128-383, 256 px base, at (300, 800)) reads back exact. Above 512 pixels
  the macrotiles grow (Orchard: ISP_RGN must follow; the lab still forces
  `0x16048` = 20).
  (Done 2026-11-22: "Renders above 512 px" and "Full-screen renders"
  below.)

**Open items, worked on** (2026-11-21, later):

(All three are settled since: full colour later on 2026-11-21, "Full colour
from the 3D pipeline"; empty tiles on 2026-11-22, "Clears without
geometry"; sizes above 512 pixels on 2026-11-22, "Full-screen renders".)

- **Full colour.** Mesa's `pbestate.xml` (Rogue PBE: pack modes, source
  format f16/8-bit per channel, source position, per-channel swizzles,
  `emptytile`) explains the vocabulary but not the A10/G10 image-state
  codes. Format byte (low nibble only): `00` one byte per pixel (U8 of half
  `sel`), `04` 16-bit, `05` two 16-bit channels (h[sel], h[sel + 2]), `08`
  8-byte pixels, `0c`/`0d` 8-byte pixels, `03`/`0b`/`0f` overrun the page
  (PBE fault: larger pixels), `01 02 06 07 09 0a 0e` zeros. iOS's own
  fragment main with iOS's PBE settings does not give green here either,
  so the BGRA8 path needs an iOS capture per target format (RGBA8, RGBA16F,
  BGR10A2) to diff.
- **Empty tiles.** iOS records differ between clear / load / don't-care at
  record `+0x5c8` (1 1 0 1 for clear, load, don't care ... 0 only for load)
  and `+0x608` (1 for clear and draw, 0 for load and don't care: exactly
  Orchard's `process_empty_tiles` policy). Which register they reach is not
  mapped (the 16.1.1 record-to-descriptor layout is still open). Ruled out
  as the switch: op 36 `+0x54`, tile_config `0x30280`, `0x50280`,
  `0x90280`, `0x10380`, `0x10a80`; ISP_CTL bit 17 (A10) in 0x15020/0x15048.
- **Above 512 pixels.** `0x16048` (rgn_size) and `0x16038` (tiles per
  macrotile side, x | y << 16) now follow the size (macrotiles grow to 8x8
  tiles from 768 px). 768 and 1024 renders draw the triangle exactly
  (1024: 256 px at y = 512, 512 px at y = 767) but the firmware then panics
  "OoO SKU completions where it should not be" (fw `0x13aac`, from the
  completion handler `0x13814` via the message handler at `0x109a6`): a
  completion arrives out of order. Without a draw, 1024 completes. Not the
  cause: the macro-tile array space (now 32 KiB of its own, MTILE_PAGE;
  the tiler writes 16 entries, 4x4 macrotiles, 0x120 bytes apart at 768),
  op 36 `+0x54`, a second cluster entry. Next: an iOS draw at 1024 to see
  what iOS sets differently.

**Capture set 2** (2026-11-21, `scripts/host/ios-capture-set2.sh`, plus
`fc-*` with `capture --fcolor`):

- Image descriptor word 0 per target format (the PBE state block is the same
  for all): BGRA8 `fb05050a`, RGBA8 `fb44050a`, RGBA16F `fb44464a`, BGR10A2
  `fb0504ca`, R8 `fcb4000a` (1024x1024 BGRA8: `fb05050a 0007fe1f`). Byte 0 =
  layout | format bits 6-7, byte 1 format, byte 2 channel order.
- Other per-format words in the end-of-tile/background block: `+0x238` /
  `+0x498` (`83` 8-bit, `8c` f16, `93` 10-bit, `23` R8), the background
  state word `+0x64c` (`10020300`, `10020c00`, `10021300`, `04020300`) and
  the background's descriptor `+0x4c0` (`1fe3050a`, `1ff2050a`, `1ff2464a`,
  `1fe304ca`, `1f80000a`). The render record does not change with format.
- **Fragment output** (Apple's compiler, `fc-a`: half4(0.25, 0.5, 0.75, 1)):
  `52 00 <G:R as f16>`, `52 02 <A:B>`, `48 00 c2 00 48 0c 00 00` (pack),
  tile store, `08 01`. Tile store per format: 8-bit `09 02 00 00 00 00 f0
  ff`, RGBA16F `89 00 ... f0 ff`, BGR10A2 `09 00 ... f1 ff`, R8 `09 02 ...
  10 ff`; the clear shader (f32 r0..r3) stores `09 02 ... f2 ff` (8-bit) /
  `09 00 ... f3 ff` (10-bit): byte 6 = channel mask << 4 | 10-bit (bit 0) |
  f32 source (bit 1). BGR10A2 = the framebuffer's XRGB2101010 (iOS clear
  `d00802ff`: B bits 0-9, G 10-19, R 20-29).
- In the lab (`XD_3D_FMT`, `XD_DRAW_COLOR`, `XD_3D_CLEAR`; `PBE_FMT`,
  `colour_pixel_shader`, `clear_pixel_shader`) the stores land as iOS's
  would: with the one-byte format (`00`) the PBE selector picks tile channel
  `sel` (0.1, 0.2, 0.3, 0.4 read back as 1a 33 4d 66 at sel 0-3, stale from
  4). But format `05` still reads two channels (sel, sel + 2) widened to
  16 bits each, with iOS's exact descriptor and data block, and BGR10A2
  gives the top bits only. The difference must be in 3D registers the
  kernel fills on iOS (not visible in user captures). Not it: 0x11f70 = 4,
  isp_ctl 0x4000, 0x15048 0x100000 (the record words at +0x388/+0x390/
  +0x3a0), utile_config `0x5000`/`0xa001`/`0xa010`/`0xa100`.
  (It was not a 3D register: the descriptor's channel selects, "Full
  colour from the 3D pipeline" below.)

**iOS's 3D registers, derived from the 16.1.1 kernel** (2026-11-21, late):

- 16.1.1 3D builder: `0xfffffff006ba0384..0xfffffff006ba05fc` (16.7.16
  `0xfffffff006b919bc`), same descriptor offsets. `tools/re/kemu.py` runs
  kernel functions under Unicorn (outside the sandbox: Unicorn's JIT needs
  executable memory) with buffers as arguments; with the captured record
  (`R` = record `+0x20`, `S` = `R + 0x1c0`) the 16.1.1 S copier
  (`0xfffffff006b642d0`) gives the descriptor fields.
- **The program registers are the other way round from M1's names**:
  `0x15368/70` (block B `+0x08`) = desc `+0x580` = the end-of-tile pair
  `{0xffff8212, 0x74044}`; `0x15378/80` (block A `+0`) = desc `+0x6d8`
  narrowed to 32 bits = the background pair `{0x22, 0x74084}`. With M1's
  assignment (what the lab had) our "end of tile" ran at the start of each
  tile and stored the previous tile's buffer, which made uniform colours
  look right. Fixed (`XD_3D_PROG_SWAP=1`, default): tiles 1-3 of a drawn
  render are stored, and the triangle's own pixels read back exactly
  (`ff000000` = orange's R/B through the two-channel readout).
  (Wrong, taken back later the same day: "Background clear works with
  M1's program assignment" below. `0x15368/70` is the background program,
  `0x15378/80` the end-of-tile program.)
- Builder formulas: `0x10008` = 32x32 utiles `0xa000` | samples code
  (desc `+0x41c/+0x420/+0x7c0`); `0x10018` = desc `+0x7b0`; `0x15108/00` =
  desc `+0x428` pair & ~3; `0x15020` (isp_ctl) = desc `+0x6c0` = `0x4000`
  on iOS; `0x15048` = desc `+0x6d0` = `0x100000`; `0x11f70` = desc `+0x6b8`
  = 4; `0x15300/08` = desc `+0x710` (1.0, `0x300`); `0x15310` = desc
  `+0x438` & ~0xf; `0x15318`/`0x15320` = desc `+0x5c0`/`+0x5d8` (0); `0x16040`
  = desc `+0x810`; `0x16038` = desc `+0x7c8`; `0x15120..` = desc `+0x7d0`,
  `+0x7e0`; `0x16048` = (desc `+0x7b8` >> 2) & 0x3fffffff; **`0x10038`** =
  (desc `+0x850` == 2 ? 0 : == 3 ? 0x100 : 0x200) | (desc `+0x851` == 2 ? 0 :
  == 3 ? 0x40 : 0x80) | **desc `+0x78d` << 16**, and desc `+0x78d` comes from
  record `+0x608` (1 for clear and draw, 0 for load and don't care): bit
  16 is process-empty-tiles, already set by the lab (`0x10280`). Cluster
  words (`+0x100..`) = desc `+0x720` + i * desc `+0x72c` | desc `+0x730` <<
  1 | 1 when desc `+0x72c` != 0.
- Still open: with the programs in their real slots the background pixel
  shader runs (a tripwire launch target faults in UL1C2) but writes no
  tile data (no lanes pass the background object), and format `05` still
  reads two channels. iOS's own background shader reads descriptor words
  as its "colour", so on iOS the clear colour most likely comes from the
  PBE state block (`2, 1, r, g, b, a`) for pixels nothing wrote. isp_ctl
  `0x4000` with `0x15048` `0x100000` stores whole one-byte tiles but stale.
  (Settled later the same day, below: the channel selects, and the
  background clear with M1's program assignment.)
- **Tile buffer and PBE readout** (programs in their real slots, triangle
  pixels as the probe): RGBA16F output (`fb44464a`, iOS's f16 store `89 00
  ... f0 ff`) copies tile data raw: the tile pixel holds R, G, B, A as f16 at
  byte offsets 0, 2, 4, 6 (8 bytes). **The PBE selector (first PBE word)
  counts bytes** (sel 1 shifts the output by one byte), and the PBE reads
  channel f at byte offset sel + 4 * f, i.e. it expects 32-bit channel
  slots: sel 0 gives (R, B, next pixel's R, B), sel 2 gives (G, A, ...).
  Every store variant gives the same tile (f16 pack + `09 02 f0`, no pack,
  `89 00`, f32 `09 02 f2` / `09 00 f2`). The `0x01000000` flag of iOS's
  second PBE block, iOS's isp_ctl / 0x15048 / 0x11f70 trio and 0x11f70
  alone do not change this.
- The remaining render-target registers come from a kernel object (16.1.1
  setter `0xfffffff006b64790`: desc `+0x798..+0x7a8` = buffer addresses,
  `+0x7b0` <- obj `+0xb0` (0x10018), `+0x7b8` <- obj `+0x20` (0x16048 << 2),
  `+0x7c0/+0x7c8` <- obj `+0xb8/+0xbc` (0x16038), `+0x7d0..+0x7e4` <- obj
  `+0xc0..+0xd4` (0x15120..0x15148)); a second setter
  `0xfffffff006b64740` copies the same fields from a struct at `+0x70..`.
  The object's fields are not in the user captures and their writer is not
  found yet. Zeroing 0x15120..0x15148 (M1 has 0 in the matching job
  fields) changes how the PBE walks the tile (one 16-byte pattern repeated
  over the page), so this group is the prime suspect for the channel
  stride.
  (The writer of these fields was found on 2026-11-22: "iOS's tiling
  setup, found" under "Full-screen renders". The channel layout had
  another cause, the channel selects, below.)
- Also ruled out for the channel stride (with per-run colours so stale
  tile data cannot pass for a result): the fragment state program's `58 f3
  02 00` (variants `58f30000`, `58f30400`, `58f00200`: writes land, layout
  unchanged). Device stores from a fragment shader do not land even with
  the programs in their real slots: Apple's compiled `fragment void
  f(..., device uint *fb)` (`.cache/frag/fbwrite.metal`: position from
  special registers `e2 04 10 04` / `e2 00 11 04`, store `45 19 00 01 00
  c0`, end `48 01 00 00 41 fe 10 23`) with u0:u1 = a framebuffer address
  loaded by the state program writes nothing.

**Full colour from the 3D pipeline** (2026-11-21, late, from AGXMetalA11):

- `AGX::PBEStateEncoderGen4<kAGXRevG10>::StateFields` (`0x209df5004` in the
  16.7.16 dyld cache) builds the image descriptor. Word 0 (64-bit, w0 | w1
  << 32): bits 0-2 layout (from the format's type and write type), bit 3,
  bits 5-11 format code (BGRA8 40, RGBA16F 50, BGR10A2 38), 12-14, **three
  2-bit channel selects at bits 15-16, 17-18, 19-20** (swizzle component R ->
  0, G -> 1, B -> 2, zero/one -> 3), more from a table, width - 1 at bit 23
  (14 bits), height - 1 at bit 37, bit 51 samples > 1, 52/53 flags, 54-55,
  56-57. Word 1: address >> 4 (36 bits), bits 36-38, a 3-bit field at
  39-41, bit 42, row pitch (bytes / 16 - 1, 16 bits) at 44, bit 60, bit 63
  with a second address (>> 4, own pitch) in word 2.
- The tile store's second byte picks the tile format: `09 02 ... f0 ff`
  writes packed RGBA8 (bytes R, G, B, A), `89 00` f16 x4, `09 00` 10-bit.
  The PBE selector counts bytes; the PBE reads the channels in order.
  iOS's captured descriptors select (2, 2, 0); for the lab's tiles the
  right selects are (2, 1, 0) (BGRA8 `fb03050a`, BGR10A2 `fb0304ca`) and
  (0, 1, 2) (RGBA8 `fb12050a`), selector 0. Earlier "two channels at a
  double stride" was these selects plus a misread of the format byte.
  (On iOS's own selects see the note of 2026-11-24 further down, "The
  end-of-tile descriptor on iOS": that descriptor is a texture image state,
  read here as a PBE word.)
- Result: `XD_3D_FMT=bgr10a2 XD_DRAW_COLOR=1.0,0.5,0.25,1.0 XD_TA_DRAW=1
  XD_3D_PBE_FB=x,y` puts the triangle into the 10-bit framebuffer with
  exact pixels (`fff80100`: R 0x3ff, G 0x200, B 0x100); BGRA8 reads
  `ffff8040`. The tiler's utile_config samples code is now 0 (1 sample),
  as the kernel builder computes it.
- Open: the background clear (background pixels stay stale with our clear
  shader and with iOS's exact one; iOS's isp_ctl 0x4000 / 0x15048
  0x100000 / 0x11f70 4 do not change that). Next source: the driver's
  `Framebuffer` constructor, `getBGOProgramVariant` and
  `RenderUSCStateLoader::emitBackgroundObjectArguments` (`0x209f1ca58`,
  calls `CommonUSCStateLoader::emitCommon<BackgroundObjectProgramVariant>`),
  and `EndOfTileEmitter::emitEndOfTileArguments{Early,Late}` (the end-of-tile
  block = image-state qwords, then 32-bit uniforms from the
  EndOfTileDriverArgumentTable).
  (Settled in the next item.)
- **Background clear works with M1's program assignment** (0x15368/70 =
  background, 0x15378/80 = end of tile; `XD_3D_PROG_SWAP=0`, default
  again). The "swap" read from the emulated record was wrong. With the
  channel-select fix: a 512x512 neon pink triangle (R 1.0, G 0.06, B 0.75)
  on a black clear at (306, 1000) reads back exact (72 px at y = 200 from
  x = 218, 172 at y = 300, 256 at y = 383, everything else `00000000`), and
  a 64x64 test with a dark-blue clear reads `86633600` (R 0x066, G 0x0cd,
  B 0x200) around a green triangle `000ffd33`. Alpha in the 10-bit output
  is not exact yet (the screen ignores it). The background's lanes do run
  in either slot (a load from an unmapped address in its shader faults).
- **Alpha**: descriptor word 0 bits 21-22 select the alpha source, decoded
  from the driver's table (`0x209f70af0`, indexed by swizzle component ^ 4,
  then masked to bits 0-22): R -> 0, G -> 1, B -> 2, A (and the constants)
  -> 3. The lab's descriptors had 0 there (alpha copied red). With 3
  (BGRA8 `fb63050a`, RGBA8 `fb72050a`, BGR10A2 `fb6304ca`, now the
  defaults) alpha reads back exact: 10-bit triangle (0, 1, 0.3, 0.7) ->
  `800ffd33`, clear (0.1, 0.2, 0.5, 0.4) -> `46633600`; BGRA8 clear
  `661a3380`, triangle `b300ff4d` (the hardware rounds the f16 0.69995 and
  0.30005 up).

**Renders above 512 px** (2026-11-22):

- iOS's 3D program (16.7.16 kernel encoder `0xfffffff006b91308`, the
  version whose firmware the lab loads): op 0x24 (start, 0x74 bytes), the
  3D-done wait, **op 0x25** (3D end, 0x48 bytes: `+0x04` command `+0x8b4`,
  `+0x08/+0x0c` command `+0x8a0/+0x8a4` = the stamp address and value op
  0x18 writes, `+0x10` PB Info, `+0x14` desc `+0x800` (PM slot block),
  `+0x18` 1, `+0x1c` launch records, `+0x20/+0x24` command `+0x890/+0x860`,
  `+0x28` = op 0x24 `+0x20`, `+0x2c` the command, `+0x30` its `+0xc`,
  `+0x34` command `+0x748`, `+0x38` desc `+0x792`, `+0x44` the address just
  after the op), then **op 0x18** (`0x40000018`, end of program: retires the
  command via fw `0x13814`). The lab used op 43 instead (a finalize that
  also retires). Now `XD_3D_END=ios` (default): stamps `0x25252525` (after op
  0x25) and `0x18181818` (op 0x18's store) land, no crash.
- fw `0x13814` checks that a command completes in order within its
  scheduling entry (expected index at `0x5db10 + q * 40`, entries 44 bytes);
  the entry comes from bits 8-14 of the command's token (TA `+0x550`, 3D
  `+0x8a4`). Both were `0x33000033` (entry 0); the 3D token is now
  `0x33000133` (`XD_3D_TOKEN`). Only scheduler slot 0 is set up (ring entry
  `+0x0c` = 1 crashes at bind).
- ~~The real limit is parameter (PM) memory~~ (wrong, see "Full-screen
  renders" below: with 48 MiB of PM pages 768 px still failed; the cause
  was the 3D command overtaking the TA). Shrinking the PM heap to 16 pages
  does stall the TA at 512 px, which is what misled.
- **Larger lab heap**: the gfx-kf patch (0003) now allocates 64 MiB
  (`HEAP_SIZE SZ_64M`, from CMA: boot with `cma=160M`; the default 32 MiB
  CMA cannot hold it). The lab places the PM heap with `XD_TA_HEAP` /
  `XD_TA_HEAP_SIZE` and maps it with one L2 table per 2 MiB (written whole;
  extra tables from heap `0x1d0000`). With the new kernel: e.g.
  `XD_TA_HEAP=0x400000 XD_TA_HEAP_SIZE=0x3000000` (48 MiB, 3072 PM pages).

**Full-screen renders** (2026-11-22, kernel with the 64 MiB lab heap;
`out/` payload rebuilt on the Mac with `build-payload.py` so the ramdisk
carries `firmware/apple/gfx-t8015.bin` again):

The triangle now renders at 512, 768, 1024 and over the whole panel,
**1125x2436 including the areas left and right of the notch**
(confirmed on the glass: cyan to every edge and beside the notch), exact by
readback (cyan clear `c00d9bff` in every pixel of rows 0-2435, neon pink
`fff0f7c2` centred). The display scans out the full panel from
`0x8b1624000` ("Display geometry" above); m1n1 only hides rows 0-89 from
Linux (the device tree's framebuffer is 1125 x 2346 from `0x8b1687d80`,
stride 4544 bytes, `x2r10g10b10`). The lab now maps the whole scanout
buffer (`XD_FB=full`, default: `FB_PA` = `0x8b1624000`, 2436 rows, ending
at `0x8b20b2700` like Linux's part, after which there is no RAM;
`XD_FB=linux` keeps the old view).

```
XD_TA_HEAP=0x400000 XD_TA_HEAP_SIZE=0x3000000 XD_SIZE=1125x2436 \
  XD_3D_FMT=bgr10a2 XD_DRAW_COLOR=1,0.06,0.94,1 XD_3D_CLEAR=0,0.85,1,1 \
  XD_TA_DRAW=1 XD_3D_BG=clear XD_3D_PBE_FB=0,0 XD_SCREEN=0 \
  scripts/host/gpu-lab.py try --job ta3d --settle 3
```

(First `echo 0 > /sys/class/vtconsole/vtcon1/bind` on the phone: the text
console otherwise scrolls the lab's kernel messages over the image, and
`dmesg -n 1` keeps printk off the serial line the lab reads.)

What it took, each from an existing source:

- **The 3D command must not start before the TA has retired.** Orchard
  (RENDER.md, "the fragment job overtook its geometry job"): the firmware
  does not order a TA/3D pair; their driver makes each fragment job depend
  on the last geometry job. The lab queued both rings at once; once the
  tiler took longer (a big triangle above 512 px, about more than 16 tiles
  of one macrotile touched) the 3D job ran early, the firmware's recovery
  path retired the TA and its op 0x18 then panicked "OoO SKU completions".
  `job_ta3d` now holds ring 1's producer index back (`XD_3D_AFTER_TA=1`);
  `try` waits for the TA's retirement stamp (`0x22222222`), then writes it
  and rings the doorbell (`send 0x21 0x83000000000000`).
- **iOS's TA program tail** (encoder `0xfffffff006b953c8`): op 0x23 with
  `+0x28/+0x2c` = TA command `+0x54c/+0x550` (stamp address, value) and
  `+0x30` = the address after the op, then op 0x18 (`0xfffffff006ba9b34`),
  no op 43 (`XD_TA_END=ios`, default).
- **iOS's tiling setup, found** (`0xfffffff006b94f60`, Orchard's lead: the
  counterpart of Mesa's `pvr_hwrt.c`, "(w + 0x1f) >> 5"): from the render
  size at obj `+0x40` it computes mt = `(3 + ceil(tiles / 4)) & ~3` per
  axis, `+0x100` PPP_SCREEN, `+0x104` TE_SCREEN, `+0x108` TE_MTILE1/2 =
  `3m | m << 10 | m << 18` (shift table `0xfffffff00554c250`), `+0x110`
  TE_MTILE = mt_x * mt_y, `+0x20` = 5 * mt_x * mt_y (region bytes per
  macrotile; `0x16048` = that >> 2, the plain rgn_size the lab uses, not
  `<< 24`), `+0x10` region headers = 80 * tiles per macrotile, `+0x138` TPC
  = 128 * tiles per macrotile, `+0xf0/+0xf8` utile_config / multisample.
  It then calls `0xfffffff006b94c88` with (mt_x, mt_y, W, H), which fills
  `+0xbc` -> **`0x16038` = mt_x << 16 | mt_y** (the lab had x | y << 16:
  identical for squares, gaps in non-square renders) and `+0xc0..+0xd4` ->
  **`0x15120..0x15148` = tan 15 deg / W, / H, tan 60 deg / W, / H, 16 W,
  16 H** (the lab had iOS's W = 0 constants in four of them).
- **Image descriptor size** (AGXMetalA11 `PBEStateEncoderGen4<kAGXRevG10>`,
  `0x209df51b0`): width - 1 at bits 23-36, height - 1 at bits 37-50, flags
  from bit 51. The lab's placement (27 / 41) put 16x the size there, which
  worked up to 2048 rows; at 2336 the height reached bit 52 and every
  channel read 1/16 with alpha 0 (a 16-sample resolve). iOS's captured
  1024 px descriptor holds about 16370 in both fields, i.e. iOS sets the
  store extent near its maximum. `XD_3D_PBE_DIM=old` keeps the old form.
  (On iOS's captured descriptor see the note of 2026-11-24 further down,
  "The end-of-tile descriptor on iOS": it is a texture image state, with
  the size at bits 27 and 41, not a PBE word.)
- **The PBE clips to the descriptor's size.** Orchard's A10 notes: for a
  100x60 target "the image state just holds the real size" and linear
  NPOT targets render correctly. With the size in the right bits the same
  holds here (1125x2000 at (0,0): exactly 1125 pixels per row stored,
  columns 1125-1135 and rows 2000+ untouched), so partial edge tiles need
  no padding. The earlier overrun past the framebuffer (GPU MMU fault, unit
  0x12, at `FB_VA + 0xa31c4a`) came from the old 16x size placement.
- `XD_SIZE=WxH` for non-square renders (`render_size`, `mtile_dims`,
  `rgn_words`); the TPC and region headers moved to 128 KiB each
  (`XD_TA_BIG`, pages 40-55, heap `0x3800000`; full screen needs 30 / 19
  KiB); `XD_DRAW_VP_SCALE` shrinks the triangle about the centre.

**Own geometry from a vertex buffer** (2026-11-22, step 2):

`XD_DRAW_VERTS=1` (or `XD_DRAW_VERTS="x,y,x,y,..."`, NDC, triangle list)
draws a six-pointed star (two triangles) in the middle of the panel and a
200x200 px square at (60, 60) (two triangles) from a vertex buffer
(confirmed on the screen). Read back exact: the square fills rows and columns 60-259; the star is
symmetric about x = 562.5, 1 px at both apexes (rows 914, 1521), full
width (525 / 527 px) at the two triangles' horizontal edges (rows 1067,
1369), 353 px at the centre row.

```
XD_DRAW_VERTS=1 XD_TA_HEAP=0x400000 XD_TA_HEAP_SIZE=0x3000000 XD_SIZE=1125x2436 \
  XD_3D_FMT=bgr10a2 XD_DRAW_COLOR=1,0.06,0.94,1 XD_3D_CLEAR=0,0.85,1,1 \
  XD_TA_DRAW=1 XD_3D_BG=clear XD_3D_PBE_FB=0,0 XD_SCREEN=0 \
  scripts/host/gpu-lab.py try --job ta3d --settle 3
```

- **Vertex shader**: Apple's compiler (`g10-compile.py
  scripts/host/kernels/vbuf.metal fmain --vertex vbuf -o .cache/frag/vbuf`):
  `position = buffer(0)[vertex_id]`. Its code for iOS's capture shader is
  byte for byte the captured vmain, and iOS runs the same `vbuf` code
  (capture `v-vbuf64`, below). It reads buffer(0)'s address from u0:u1
  (`c2 00 00 00`, `c2 02 02 00`), adds the vertex index (`0e`), loads
  (`05 .. c4`), waits (`38 00`) and writes the outputs as vmain does.
- **iOS's vertex state program for it** (`ios-capture.sh v-vbuf64 64 64
  --vbuf --all`; `capture --vbuf` binds a real `MTLBuffer` and prints its
  `gpuAddress`, here `0x150001e100`): `03 00 40 90 83 17 00 15` = **load
  opcode `0x03`**, dest u0, count 2, from GPU `0x15_00178390`, the qword
  holding the buffer's address (iOS keeps it right before the draw's
  region-clip/viewport PPP chunk); then the launch `1f 00 01 00 c0 00 00
  00` with **mode bit 36 clear** (the buffer-less vmain's launch has it
  set), then `08 01`. The VDM stream is otherwise iOS's triangle stream
  (`20000160 48004000 2 00068044 4 ...`, INDEX_LIST2 = vertex count).
- A first attempt with the `0x17` uniform load (the end-of-tile program's
  image-descriptor load) and the mode bit set faulted in UL1C1 (USC L1,
  cluster 1) at a garbage address: the vertex stage did not see u0:u1.
- Lab: the vertices sit at stream page `+0x1000` (float2), their address
  at `+0x3e8`; INDEX_LIST2 = number of vertices; `default_verts()` builds
  the star and square for the render size.

**Per-vertex colours and textures** (2026-11-22, step 3; iOS captures
`v-vary64` and `v-tex64`: `ios-capture.sh NAME 64 64 --vary|--tex --all`):

Both render exactly, with Apple's compiled shaders
(`scripts/host/kernels/vcol.metal`, `vtex.metal`) and the draw state
iOS's driver writes for them, word for word.

- **Per-vertex colour** (`XD_DRAW_VARY=1 XD_DRAW_VERTS=1`, 6 floats per
  vertex): the star and square with a colour per corner. Read back: square
  corners white, orange (1, 0.5, 0), dark green (0, 0.4, 0), violet (0.5,
  0, 1), its centre (0.50, 0.45, 0.00) = halfway along the orange - dark
  green diagonal; star corners red, green, blue, cyan, magenta, yellow, the
  centre (0.67, 0.67, 0.67) = the down triangle's average.
- **Texture** (`XD_DRAW_TEX=1 XD_DRAW_VERTS=1`, x y u v per vertex): a
  900x900 px square sampling a 4x4 RGBA8 texture with nearest filtering:
  all 16 texel blocks read back exact (and show on the screen), both with iOS's capture texture
  (`XD_TEX_PATTERN=ios`: texel (x, y) = 0x10 (x + 1), 0x20 (y + 1), 0x5a,
  0xff; too low in contrast to see the blocks on the screen, it looks like
  one green rectangle) and with 16 saturated colours (default `vivid`: red,
  green, blue, yellow / cyan, magenta, white, black / orange, violet, pink,
  lime / navy, teal, grey, brown).

What one varying changes, from the captures (plain draw -> vec4 colour /
vec2 uv):

| Piece | Plain | Colour (vec4) | uv (vec2) |
| --- | --- | --- | --- |
| VDM vertex output count (word after the state-program word) | 4 | 8 | 6 |
| Varying chunk (Rogue VARYING0, f32 linear components) | `000c0000 0 0` | `.. 4 0` | `.. 2 0` |
| PDS-state chunk | `c0 ffff8002 <fs> 0 0` | `.. <varying block> 2` | `c0 ffff8212 <fs> <varying block> 2` |
| OUTPUT_SEL (vertex size) | `04010000` | `08010000` | `06010000` |
| Varying block (USC memory; G10's counterpart of the A10's DOUTI program) | - | `05 05 00 00 0c 00 00 00 1f 01 01 00` x3 | `03 03 00 00 0c 00 00 00 1d 01 01 00` x3 |
| Fragment launch | `0x9051f` | bit 15 set | bit 15 set |

- **The varying block decoded** (2026-11-23, from iOS's
  `ProgramVaryingTable::updateVaryingTable` `0x209ef3e3c`; checked on the
  GPU with up to eight varyings): header (bits 0-6 and 8-14: 1 + varying
  components), then one word per fragment iteration: the position's w
  `0x0c` (slot in bits 16-22); z `0x10c`/`0x12c` | slot << 16 (iOS picks
  by a device value below or from `0xd0000`, the GPU generation: `0x10c`
  before G13, so the A11's; checked on the GPU 2026-11-24). A z input
  adds one to both header counts and moves every varying's coefficient
  source up by one (z is coefficient 1), and needs OUTPUT_SEL's
  tsp_unclamped_z_pres (bit 21), as Mesa's PowerVR driver sets it: the
  TSP's data is then w, z, the varyings. A point sprite's coordinate
  (gl_PointCoord) is `0x4d | slot << 16` (two components, smooth,
  point-sprite bit 6, no coefficient) and adds 2 to the header's slot
  count only (iOS's input type 5; checked on the GPU 2026-11-24); a varying = components - 1 (bits 0-1) | shade model (bits
  2-3: 3 = smooth, flat = the provoking vertex 0-2) | perspective (bit 4)
  | coefficient register (bits 8-14) | slot (bits 16-22). Three copies,
  one per provoking vertex (`fillVITBuffer`); the PDS-state chunk's last
  word is the entry count (words after the header). Header bits 8-14 =
  the components + 1 for the w entry, which exists only with perspective
  varyings. The source field is 1 + the varying's offset in the vertex's
  varyings, which Apple's compiler groups perspective, flat,
  noperspective (`VertexShaderOutIterator` field 2 = that offset in
  halves, field 3 = interpolation: 1 flat, 2 noperspective); the slot is
  the fragment program's (declaration order). Flat and noperspective
  checked on the GPU (2026-11-23, `gpu-vary-check.py`).
- **ISP words for depth and blending** (Rogue's `STATE_ISPA`, checked on
  the GPU 2026-11-23): iOS's `0x002e0f00` = depth compare ALWAYS (bits
  17-19), depth write disabled (bit 21), point/line width 0x0f; a depth
  test is the compare mode with bit 21 clear, against tile depth cleared
  to ISP_BGOBJDEPTH (1.0) per tile; blending draws are pass type 1
  (bits 24-26, translucent). The viewport's z words (a2, m2) map clip z
  to depth.
- **PPP varying words** (iOS's vertex variant constructor `0x209eac6f8`
  from six byte fields of the vertex metadata): word 0 = 32-bit
  perspective | flat << 8 | noperspective << 16 components; word 1 = the
  other three fields in bits 8-31 (presumably the 16-bit counts; 0 here,
  16-bit varyings travel as 32-bit).
- The vertex launch's bit 36 follows the shader (set for vmain and vcol,
  clear for vbuf and vtex; iOS sets bits 36-37 from the program's size in
  64-byte lines, capped at 3, at `0x209ec8290`); bits 38+ are the main offset (vcol and vtex at
  USC `0x140`, found in the dumps).
- **Texture binding**: the fragment state program first loads the texture
  state (`17 00 10 00 | addr >> 2 << 26`) and the sampler (`13 00 10 18 |
  addr >> 2 << 26`); iOS's words copied, only the address replaced. Texture
  state (iOS's for the 4x4): `1b44050a` (RGBA8 `0x44050a`, twiddled
  `0x0a`, width - 1 at bit 27), `00000600` (height - 1 at bit 41: the
  texture unit keeps the older size placement, unlike the PBE), `{w3:w2}` =
  texel address >> 2 (iOS: `0x5_40007880` = `0x15_0001_e200 >> 2`), 0, 0;
  sampler at +0x18: `000e0000 00c00780` (nearest, clamp; the A10's too).
  Texels are twiddled, Morton order with the y bit first (iOS's upload in
  the dump, as Orchard found on the A10).
- **Textures and samplers decoded** (2026-11-23, from AGXMetalA11, offline;
  checked on the GPU by `gles-test tex`, 61 cases):
  - *Formats*: `AGX::G10::TextureFormatTable::chooseTextureFormatOBJC`
    returns 96-byte records per `MTLPixelFormat`; they carry Asahi's channel
    codes (R8G8B8A8 `0x28`, R5G6B5 `0x0b`, R4G4B4A4 `0x0c`, R5G5B5A1 `0x0e`,
    R8 `0x00`, R8G8 `0x0a`; channel 0 in the lowest bits) and a type (unorm
    0, snorm 1, float 4).
  - *Image state* (`ImageStateEncoderGen3<G10>::ImageStateFields`, 24
    bytes): word 0 = dimension (bits 0-2: 2 2D, 3 2D array, 5 3D, 6 cube)
    \| twiddled << 3 \| channels << 5 \| type << 12 \| swizzle R, G, B, A
    << 15, 18, 21, 24 (0-3 a channel, 4 one, 5 zero) \| width - 1 << 27 \|
    height - 1 << 41 \| levels - 1 << 59 \| mipmapped << 63. Word 1 =
    address >> 2 (16-byte aligned) \| layers - 1 << 46 (twiddled) or row
    pitch / 16 - 1 << 46 (linear, with bit 63 and word 2 = the layer stride /
    16) \| bit 62 (layers 16 KiB aligned) \| sRGB bits 44-45. iOS's
    `0x0344050a` for RGBA8 is channels `0x28`, type 0, swizzle 0 1 2 3,
    twiddled, 2D.
  - *Twiddled levels* (`getLevelOffset`): level l is the level-0 size padded
    to powers of two and halved l times (at least 1), levels back to back at
    128-byte alignment. Inside a level the y and x address bits interleave,
    y first, while both have bits, then the longer side's bits go on top
    (the masks `agxsTwiddleAddressCommon` builds). A cube's faces each hold
    the levels; a face is aligned to 16 KiB from 16 KiB up (word 1 bit 62),
    else to 128 bytes (`getPlaneSize`: the layer size times 6).
  - *Sampler* (`SamplerStateEncoderGen3<G10>`, 8 bytes): min and max LOD in
    1/64 (bits 0-9, 10-19, at most 14), max anisotropy log2 20-22, mag
    linear 23, min linear 25, mip nearest 27 / linear 28, wrap S, T, R at
    29, 32, 35 (0 clamp to edge, 1 repeat, 2 mirrored repeat, 3 clamp to
    border), pixel coordinates 38, compare function 39-41 (6 when unused),
    compare enable 42: Asahi's M1 layout. A plain sampler's upper word is
    `0x300`; the end-of-tile program's `0x340` adds pixel coordinates.
  - *Samplers as Metal writes them* (iOS capture `cube-t48`, 2026-11-25):
    `120e0000 00c00780` for trilinear. The compare field is 7 with
    enable set, which is Metal's default compare function "never" and is
    ignored by plain sampling. `-[AGXA11FamilySampler initWithDevice:
    samplerDescriptor:...]` clears bits 43-55 after the encoder and sets
    54-55 (other values with a QoS override).
  - *No per-face cube filtering on the A11.* `newSamplerStateWithDescriptor:`
    reads the private `forceSeamsOnCubemapFiltering` into its descriptor
    (bit 24), but `SamplerStateEncoderGen3<G10>` never uses that bit (the
    M1's seamful bit 57 does nothing here either), and iOS's OpenGL ES
    (`AppleMetalGLRenderer`) never sets it. Cube maps always filter across
    faces, as OpenGL ES 3 requires; ES 2's per-face clamping cannot be
    had.
  - *Loads* (`ESLStateLoadEncoder::addImageStateDMA` and the sampler's):
    `opcode | first << 8 | count << 20 | address >> 2 << 26` (count 0 = 64),
    `0x17` image states 24 bytes apart, `0x13` samplers 8 bytes apart.
  - *Twiddled levels, corrected* (2026-11-23, K4g): inside level l the
    twiddle follows the level's own size padded to powers of two (iOS hands
    its twiddle copy and its PBE the level's size); the level offsets still
    pad level 0 and halve it.
  - *The end-of-tile descriptor on iOS* (captures `g-*`, 2026-11-24) is a
    texture image state (ImageStateEncoderGen3's layout: RGBA8 64x64 =
    `fb44050a 00007e01 40000000 5`), read with PBE selector 2; only the
    background descriptor (`+0x4c0`) uses the PBE layout below. The lab's
    "iOS selects (0, 2, 0, 2)" were this image state read as a PBE word.
    In our job the hardware reads the PBE layout there (the image state
    hangs it), as a byte copier: for a two-byte format, byte 0 = tile byte
    selector + R's select, byte 1 = selector + G's; it converts nothing
    (docs/GPU-DRIVER.md K4h).
  - *PBE* (`PBEStateEncoderGen4<G10>`): word 0 = dimension \| twiddled << 3
    \| channels << 5 \| type << 12 \| swizzle 2 bits per component from bit
    15 \| width - 1 << 23 \| height - 1 << 37; word 1 = address >> 4 \| row
    pitch / 16 - 1 (linear) or layers - 1 (twiddled) << 44. No level field:
    a level's address and own size.
- Apple's fragment shaders end with the store for the pipeline's format
  (`g10-compile.py` compiles for BGRA8: `09 02 .. f0 ff`); the lab keeps
  the iterate/sample code and uses the store for the target format
  (BGR10A2 `09 00 .. f1 ff`), as for its own colour shader. With the 8-bit
  store into the 10-bit target the colours came out scrambled.
- Fragment code: colour `51 00 01 80 00 00 10 00` (iterate the vec4 into
  the colour halves); texture `51 03 81 00` (iterate uv), `21 01 00 40 0f
  c8 00 80 00 20` (sample), `38 00` (wait).

**Clears without geometry** (2026-11-22, step 4):

A render pass with no draw now clears every tile of the panel (confirmed
on the screen, edges and notch area included; read back:
rows 0-2435, all 1125 pixels, the clear colour; nothing of the previous
image left).

- **iOS's clear stream** (capture `v-c64all`, post-commit: the kernel links
  the stream head past the template blocks): `20000160` (VDM barrier),
  `00000315 0016c02c` (one PPP state block = the PPP terminate `02000000
  <clip right << 18 | bottom> 0`), `c0000000`. The lab sends exactly that
  for renders without a draw (`XD_TA_CLEAR=1`, default).
- **What did it**: the PPP terminate. With the lab's old no-draw stream (a
  PPP W-clamp block and terminate, `XD_TA_CLEAR=0`) the same pass changes
  only tile 0 (a 32x32 block at the top left), as in every earlier
  clear-only run. With the PPP terminate the tiler writes region headers for
  every tile (Orchard saw the same on the A10: "region headers written for
  every tile"), and the 3D pass, with tile_config `0x10038` bit 16
  ("process empty tiles", from the record's clear/draw flag `+0x608`,
  already set by the lab) runs the background program on all of them. The
  earlier "only tile 0 is stored" notes came from passes without a working
  tiler stream, not from a missing empty-tile switch.
- `scripts/host/fb-read.py rows Y... | px X,Y...` reads the framebuffer back
  (full scanout buffer, decoded x2r10g10b10).

**A rotating cube: 3D animation on the GPU** (2026-11-22):

`scripts/host/gpu-cube-demo.sh [FRAMES [FPS]]` renders a cube with six
coloured faces that turns once on the phone's screen (120 frames at 30 fps
by default; seen rotating on the screen). Each frame the GPU transforms the 36 vertices by a new
perspective/rotation matrix (vertex shader `scripts/host/kernels/vcube.metal`),
culls the back faces, interpolates and fills the full 1125x2436 panel.

- **Frame 0** is `try --job ta3d` with `XD_DRAW_CUBE=1 XD_PPP_CULL=1`.
  Verified against the Mac's reference (`scripts/host/cube-ref.py T X,Y...`:
  nearest triangle under each pixel): 10 of 10 sample pixels at t = 0.6.
  Back-face culling: PPP_CTRL bits 0-1 = 1 keeps the near faces for
  triangles counter-clockwise in NDC (Orchard: cull mode in those bits).
- **Frames 1..N without a firmware restart** (`gpu-lab.py anim [--phone]
  --frames N --t0 --dt --fps`): per frame the lab commands zero the stamps,
  write the new matrix, restore frame 0's parameter-manager state (zeroed
  macro-tile array, slot block, PB cur_id = -1), then submit the TA: token
  scheduling entry k (bits 8-14), `cmdring[k]`, work-ring entry k with write
  index k + 1, producer k + 1, doorbell `send 0x21 0x83000000000000`; after
  its retirement stamp the same for the 3D pass (entry k + 1); the next frame
  waits for the 3D retirement record (Orchard's watermark). Verified: after
  100 frames the TA record holds entry 100 (`0x33006433`), the 3D record
  entry 101 (`0x33006533`), and the image matches the reference for t = 6.6
  (10 of 10 pixels).
- **Speed**: unpaced, the phone's shell loop runs 100 frames in 0.31 s,
  about 3 ms per frame (some 320 fps) including the shell's polling;
  `--fps 30` paces with `usleep`.
- **Endless, at 60 fps** (`gpu-cube-demo.sh loop [FPS]`, `gpu-lab.py anim
  --loop N` with `XD_CUBE_XRATE=1`): a shell loop on the phone reads one turn
  of 360 precomputed matrices from `/tmp/cube.mats` over and over and paces
  itself to 60 fps (the sleep is corrected every 60 frames from
  `/proc/uptime`, logged to `/tmp/anim.fps`). Ran past frame 3480 at a steady
  60 fps with no firmware crash: the work rings and command rings wrapped
  about 13 times, the event ring about 27 times. What it needed (Orchard's
  A10 driver notes, same firmware family):
  - **Work rings of 256 entries** (8 KiB): the lab's one 4 KiB page per ring
    would have let ring 0's entry 128 land on ring 1. Rings 0 and 1 now get
    8 KiB of their own (`RING_ENT_BIG`, heap `0x94000` / `0x96000`, pointed
    at from X+0x04 / +0x0c).
  - **Indices mod 256**: ring entry slot, the entry's command write index,
    the producer index and the `cmdring` slot (the firmware advances its
    consumer `+1 & 0xff`); token scheduling entries mod 128.
  - **The event ring acknowledged every frame** (consumer = producer, index
    block `HEAP_PAGES + 0x2340`): the firmware posts an event per completed
    command and stops taking work once its 256-entry ring is full (Orchard
    hung at job 256; the lab's 120-frame runs stayed just under that with
    241 events).
- The vertex launch's bit 36 (AGXMetalA11 start-word encoder
  `0x209ec8264`: bits 36-37 = min(program field `+0x348` >> 6, 3), a size
  in 64-byte units) does not change the result for these shaders (the star
  reads back identical with it set); the cube uses all 16 register chunks
  (field 0). The cube shader indexes its matrix with `vertex_id >> 30` so
  Apple's compiler does not hoist the matrix load into a uniform preamble,
  which the lab does not run yet.
- **Edge glitches in the animation: tearing.** Seen on the screen as
  occasional small steps at the cube's edges. The GPU renders straight into
  the buffer the display scans out, with no vsync (the 60 fps is a sleep),
  so a scan can show part of the new frame and part of the old one, also
  tile by tile (32x32) while the PBE stores. Only the silhouette differs
  between frames (flat-coloured faces, constant background), so only the
  edges show it. The fix belongs to the display side: double buffering with
  a page flip at vblank, i.e. a display (KMS) driver that owns the scanout
  address and the vblank interrupt (today Linux has only m1n1's static
  framebuffer through simpledrm). Not a GPU bug; single frames read back
  exact.
  (Done 2026-11-22: the KMS driver `apple-h10p` flips at vblank and the
  cube runs full screen at 60 fps without tearing. GPU-DRIVER.md, K3.)
- **Retirement before the next dispatch** (found 2026-11-22, after the
  kernel cube crashed the firmware at frame 93068, 26 minutes): a command's
  stamp is written before the firmware retires it; its event on the host
  event ring comes after the retirement (OrchardLinux, A10 kernel notes,
  rule 4). Dispatching the next command right after the stamp can land in
  between, and that command never leaves the firmware's in-flight count
  (`X+0x69c8`, u32; per priority a u16 at `X+0x69d4` + 2 x priority; up at
  fw `0xc54c` per submission, down at `0xcab0` per retirement). Measured: +42
  a second at 60 fps (commands minus completion messages); the u16 wraps
  after 65536 and the next retirement panics "Underflow of
  perpriority_inflight_commands[0] = 0x0 num_commands 0x1" (fw `0xcc46`).
  So: stamp, then the event (producer `+0x20` of the event ring's index
  block reaches the command's number), then the next dispatch. The lab's
  short `anim` runs never got near the wrap.
  (In the kernel since phase 1 patch 0010,
  `kernel/phase1-patches/README.md`.)
