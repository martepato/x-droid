# A11 GPU kernel driver: plan and status

Goal: the kernel drives the A11 (T8015, G10) GPU itself, without the Python
lab (`scripts/host/gpu-lab.py`): first for an in-kernel self-test render,
then for userspace through a DRM interface, then as the kernel side of
x-droid's Mesa driver under Android, next to a KMS driver for the A11's
display pipe (`apple-h10p`). The hardware and firmware protocol it
implements is in [GPU.md](GPU.md); everything there was proven on the phone
through the lab first.

**Status (2026-12-07):** every milestone below runs on the phone.
- **The GPU driver** boots Apple's GPU firmware, gives each client its own
  GPU address space and runs compute and render jobs for Mesa's driver
  through the powervr UAPI: render targets up to 4096x4096 in the formats
  OpenGL ES 3.0 needs, depth and stencil, several colour targets, 2 and 4
  samples, occlusion queries (K4a-K4l, patches 0056-0059). Android's
  SurfaceFlinger and apps render on it in OpenGL ES 3.0
  ([MESA-G10.md](MESA-G10.md), [ANDROID-GPU.md](ANDROID-GPU.md)); on the
  build's own images dEQP-GLES3 passed 44570 cases with 0 failures
  (2026-11-28).
- **Faults and hangs:** a job that faults or hangs restarts the firmware in
  about 1.1 s; its client fails and the others carry on (K4k, K4n). The
  module unloads and loads again (K4m).
- **Power:** the GPU's clock follows the load (devfreq, 326 to 1140 MHz),
  the thermal zones cap it, and after 1 s without a job the firmware is
  stopped and the GPU's power domain goes off; the next job boots it again
  in about 12 ms ([POWER.md](POWER.md) "Thermal protection", "GPU idle
  power").
- **The display driver** flips at vblank at 60 Hz without tearing, on two
  layers, with iBoot's double sRGB encode bypassed (K3d-K3f). Android's
  drm_hwcomposer uses both layers.
- **Patches:** the build carries phase-1 patches 0001-0063, 0070 and 0071
  (`kernel/phase1-patches`; the numbers 0064-0069 are not used). Android
  runs the same sources as the module `kernel/powervr-t8015` (0050), with
  the display driver (phase-1 0024-0031, 0042, 0045) and the GPU's
  device-tree nodes in `kernel/android-patches` 0007-0009.

**Open (2026-12-07):**
- **No preemption.** One job runs at a time, tiler then 3D, each waited
  for; a long job delays every other client (K4n "Preemption").
- **No GL reset reporting.** After a hang the kernel refuses the client's
  jobs, but Mesa does not report `GL_GUILTY_CONTEXT_RESET` (K4n "For
  Mesa").
- **Two fixes are in the build but not checked by their own test:** 0061's
  refusal of a context that hung, and 0062's rmmod after an idle
  power-down (K4n).
- **Hangs not tried:** one that is not a fault (an endless shader loop),
  and a firmware crash (K4k, K4n). iOS's pause and resume of the firmware,
  instead of a restart, is not mapped (K4n). A job longer than
  `apple_job_timeout_ms` (5 s) fails.
- **The GPU core stays on between jobs during use.** iOS's firmware powers
  it off 40 ms after it went idle; the init-data fields for that are not
  found. The host's power-off after 1 s costs a firmware boot at the next
  job (POWER.md "GPU idle power").
- **One GPU address space at a time**, in all 32 MMU slots; the field that
  selects a job's GPU context is unknown (K2c-1). One job per `SUBMIT_JOBS`
  and no implicit synchronisation through buffer reservations (K2c-4).
- **No scratch memory** for shaders that would spill registers (K4a).
- **Multisampled RGB565 pbuffers** come out wrong: eight dEQP-EGL cases
  (K4n "dEQP-EGL"). Multisampled targets keep only their resolved image
  between passes (MESA-G10.md "Performance", "Not done").
- **Display:** the panel and the display pipe stay powered with the screen
  off (K3d; POWER.md "The panel off with the screen"); colours show in the
  panel's native gamut, because the ColorManager's degamma does not take
  effect (K3f); the layer scaler and YCbCr layers are not used
  ([DISPLAY-LAYERS.md](DISPLAY-LAYERS.md)).
- **60 frames per second under Android is not confirmed.** The last rate
  on record is about 43 while Settings scrolls (2026-11-25). The frame
  time then fell to a median of 8.3 ms with the clock fixed at its fastest
  state (2026-11-26), and nothing was measured since the clock scales by
  itself (0054; ANDROID-GPU.md stage 3).

## Shape (from Orchard's A10 driver)

Orchard's A10 driver (OrchardLinux/gpu, `a10/DRIVER.md`) is an Apple
firmware variant of mainline's PowerVR driver (`drivers/gpu/drm/imagination`):
the protocol-free parts (ioctls, GEM, `drm_gpuvm`, the Rogue MMU) are reused,
Apple-specific files add the firmware boot (RTKit on the GFX IOP), Fender
power, the init data, rings, job submission and completion. The A11 runs a
firmware of the same family, uses Rogue's VDM/PPP formats and Rogue-style
page tables (16 KiB pages, 128 entries per 2 MiB), so the same shape fits.
Its shader ISA is Apple's own (close to the M1's AGX); that matters for
userspace (the compiler), not for the kernel.

## Milestones

| | What | Status |
| --- | --- | --- |
| K1a | Init layout in C (`kernel/gfx/xdroid-gfx-layout.c`), byte for byte the lab's (`tools/gfx-layout-test/run.sh` against `gpu-lab.py golden`) | **done** (identical, 2026-11-22) |
| K1b | Render job in C (`kernel/gfx/xdroid-gfx-render.c`): TA + 3D for a full-panel clear, checked word for word against `gpu-lab.py golden --job ta3d` (15,438 words, float register values from integer arithmetic) | **done** (identical, 2026-11-22) |
| K1c | In-kernel self-test in the gfx-kf driver: layout, firmware init, clear the panel (patch 0005, `xdroid_gfx_kf.selftest=1`), then the endless cube from a kernel thread (rings mod 256, events acknowledged) | clear: **passes on the phone** (2026-11-22, at boot); endless cube + whole panel: **runs on the phone** (patches 0006-0007 + `m1n1-patches/0001`, 2026-11-22) |
| K2 | Apple variant of `drivers/gpu/drm/imagination` with the powervr UAPI (as Orchard): GEM, VM, contexts, `SUBMIT_JOBS` translated into Apple commands; steps K2a-K2d below | **done** (2026-11-22): K2a-K2d run on the phone; renders from userspace through contexts and syncobjs |
| K3 | Display: page flip at vblank (tearing, see GPU.md "Edge glitches"); steps K3a-K3d below, then K3e (a second layer) and K3f (the colour stages) | **done** (2026-11-22): the A11's pipe is iOS's block-structured UP pipe, not the A9/A10's ADBE; KMS driver `apple-h10p`, the cube full screen at 60 fps without tearing. K3e 2026-11-22, K3f 2026-11-24; under Android since 2026-11-22 (`kernel/android-patches` 0007) |
| K4 | The interface Mesa's driver needs, starting with compute (`docs/MESA-G10.md` stage 2): K4a-K4n below, listed under "K4: what Mesa's driver needs" | **runs on the phone** (2026-11-23): all 86 test kernels match through the UAPI and through Mesa's gallium driver. **Done for OpenGL ES 3.0** (2026-11-28): render jobs with every target, depth and stencil form Mesa uses, hang recovery, module reload, clock scaling and idle power-off; dEQP-GLES3 on the build 44570 pass, 0 fail (`docs/MESA-G10.md`) |

## K2: the DRM interface

### Design

Mainline's powervr driver (`drivers/gpu/drm/imagination`, in our pinned
Hoolock 7.2 tree) gives the DRM device, the powervr UAPI, GEM objects
(shmem), `drm_gpuvm` and the Rogue MMU code. Its firmware side (KCCB,
firmware objects, firmware memory contexts) talks to Imagination's
firmware, which the A11 does not run. As Orchard did for the A10
(`gpu/tools/a10/kernel/0002-drm-imagination-apple-t8010.patch`), an Apple
variant keeps the first part and replaces the second:

- **Probe and power.** `apple,t8015-gpu` selects `pvr_device_data_apple`:
  its power sequence (`pvr_power_sequence_ops_apple`) allocates the window
  and heap, loads the firmware and boots it with the gfx-kf sequence (window,
  timebase sync, run bit, RTKit, endpoints, Fender state 1). No interrupt
  (the GPU's goes to the firmware's coprocessor), no core clock.
  `pvr_device_gpu_init` takes an Apple branch: static device information,
  the kernel VM context, then `pvr_apple_fw_init` (init data, init message)
  instead of `pvr_fw_init`.
- **Shared code.** The init data and render jobs stay in `kernel/gfx/`,
  checked against the lab on the Mac; patch 0008 builds the kernel copies
  once (`CONFIG_XDROID_GFX`) for both the gfx-kf test driver and powervr.
- **GPU page tables: powervr's MMU fits as is.** Checked against
  `pvr_mmu.c` with our 16 KiB kernel pages (`PVR_DEVICE_PAGE_SIZE =
  PAGE_SIZE`): PC entries `((PD PA >> 12) << 4) | 1` (32-bit), PD entries
  `PT PA | page size 16 KiB << 1 | 1` = `| 3`, PT entries `PA | 1` plus
  flags, 40-bit VAs split 10/9/7 bits: exactly the format the lab proved
  (`gpu_map()`, iOS's `AGXGartG10`). PT bit 62 (powervr's PM/FW protect) is
  the bit the lab sets on parameter-manager pages. The firmware takes a
  context's root by physical address at `T+0x914c` (per context), so
  `pvr_vm_get_page_table_root_addr()` goes there and the generation word at
  `T+0x9148` is bumped for a TLB invalidation (Orchard's
  `pvr_apple_switch_vm()`).
- **What is refused for now.** `CREATE_CONTEXT`, `CREATE_FREE_LIST`,
  `CREATE_HWRT_DATASET`, `CREATE_VM_CONTEXT` (a user VM gets an Imagination
  firmware memory context) and `SUBMIT_JOBS` return `-EOPNOTSUPP`, and the
  firmware-trace debugfs files are not created. `DEV_QUERY`, `CREATE_BO`
  and mmap work. powervr's watchdog and MMU flush already skip work while
  `fw_dev.initialised` is false, which it stays.
- **Power.** Powering Apple's firmware down and back up is not
  implemented, so after init the driver holds a runtime PM reference (the
  GFX power domain would otherwise go off under a running firmware).

(Since: this is K2a's design of 2026-11-22. `CREATE_VM_CONTEXT`,
`CREATE_CONTEXT` and `SUBMIT_JOBS` work since K2c; `CREATE_FREE_LIST` and
`CREATE_HWRT_DATASET` are still refused, and the firmware-trace files
still do not exist, because the A11's jobs need no Imagination firmware
objects. The firmware is stopped and booted again in place since
2026-11-24 (K4k, patch 0047), and since 2026-11-28 the driver drops the
runtime PM reference after 1 s without a job, so the GFX domain goes off
(patches 0070-0071, POWER.md "GPU idle power").)

### Steps

| | What | Status |
| --- | --- | --- |
| K2a | powervr probes the A11, boots the firmware, sends the init data; the gfx-kf self-tests (clear, endless cube) run from powervr (patches 0008-0009, `CONFIG_DRM_POWERVR_APPLE`) | **runs on the phone** (2026-11-22): probe, firmware init, endless cube, `renderD128` |
| K2b | Jobs on powervr's page tables: the kernel VM context's root at `T+0x914c`, the self-test's memory mapped through powervr's MMU code instead of the heap's own tables (patches 0011-0012) | **runs on the phone** (2026-11-22) |
| K2c | `CREATE_VM_CONTEXT`, `CREATE_CONTEXT` and `SUBMIT_JOBS` (geometry + fragment) translated into Apple TA/3D commands, completion through the firmware's events and `drm_sched` fences; steps below | **done** (2026-11-22): K2c-1..4 run on the phone (patches 0013-0017) |
| K2d | A userspace test: allocate, map, submit a clear and the cube through the UAPI | **done** (2026-11-22): `pvr-test` (VMs, buffers, mappings) and `pvr-cube` (renders, synchronous and queued with syncobjs) pass on the phone |

### Compile check on the Mac

The pinned kernel builds far enough on macOS to compile single drivers
(`make ... drivers/gpu/drm/imagination/` with Homebrew's LLVM and GNU make),
given glibc's `elf.h`, small `byteswap.h`/`endian.h` shims, `HOSTCFLAGS=-D_UUID_T
-D__GETHOSTUUID_H` and `arch/arm64/include/generated/asm/kernel-hwcap.h`
regenerated with `sed -E` (its generator uses GNU sed's `\+`). Patches
0008-0009 compile there without warnings at `W=1`, with the Apple option on
and off, the D221 device tree compiles, and the whole series applies with
`git am` on the pinned commit.

### Running K2a

The kernel with patches 0001-0009 (`CONFIG_DRM_POWERVR_APPLE=y` comes from
`kernel/d221.config`), booted without `xdroid_gfx_kf.enable` (the test
driver drives the same hardware) and with:

```
powervr.apple_enable=1 powervr.apple_selftest=2 cma=160M
```

Expected in `dmesg`: `powervr 204000000.gpu: GFX firmware running, Fender
power state 1`, `Apple GPU: CORE_ID 0x7e1, ...`, `GFX firmware initialized`,
`self-test: cube frame 0: ...`, the cube turning on the whole panel, a
status line every minute ending in `0 in flight` (or 1; a growing number is
the leak above), and `/dev/dri/renderD128`. With
`powervr.apple_selftest=1`: the panel violet and `self-test passed: ...
pixels e66337ff e66337ff e66337ff`.

## Method

Each structure is ported from the lab with its proven values (the lab's
`XD_*` experiment knobs resolved to their defaults) and checked against the
lab's golden output on the Mac before any phone run, as Orchard did with
their `tools/layout-test`.

- `scripts/host/gpu-lab.py golden OUTDIR [--job NAME]` writes what the lab
  would put into the firmware window and the heap (`win.bin`, `heap.bin`,
  `job.words`, `deferred.words`) for fixed example physical addresses.
- `tools/gfx-layout-test/run.sh` builds the C code on the Mac and compares.

## Running the self-test (K1c)

The kernel with patch 0005, booted with the usual `xdroid_gfx_kf.enable=1
xdroid_gfx_kf.fender_state=1`; then on the phone:

```
echo 1 > /sys/module/xdroid_gfx_kf/parameters/selftest
echo 204d20000.gfx-kf > /sys/bus/platform/drivers/xdroid-gfx-kf/unbind
echo 204d20000.gfx-kf > /sys/bus/platform/drivers/xdroid-gfx-kf/bind
dmesg | grep selftest
```

Expected: `gfx-kf: selftest passed: tiler N us, 3D N us after the doorbell;
pixels e66337ff e66337ff e66337ff`, and the screen (Linux's part of the
panel) violet.

**First result (2026-11-22, kernel 7.2.0 with patch 0005, booted with
`xdroid_gfx_kf.selftest=1`):** the self-test passes at boot, 0.07 s after the
firmware's RTKit boot, with no lab involved:

```
gfx-kf: selftest: clearing 1125x2346 at 0x8b1687d80 (stride 1136 px)
gfx-kf: selftest passed: tiler 574 us, 3D 1098 us after the doorbell; pixels e66337ff e66337ff e66337ff (want e66337ff)
```

Note for building: the build machine's `out/bootargs.txt` is the default
command line and its payload has no `firmware/` (Apple's files are not in
git); rebuild the payload on the Mac with the GPU arguments:
`scripts/host/build-payload.py --bootargs "earlycon console=tty0
console=ttySAC0,115200 loglevel=7 pd_ignore_unused xdroid_gfx_kf.enable=1
xdroid_gfx_kf.fender_state=1 xdroid_gfx_kf.selftest=1 cma=160M"`.

**The endless cube from the kernel (patch 0006, `selftest=2`).** The cube's
job, its fixed-point matrices and the per-frame resubmission are checked on
the Mac (`tools/gfx-layout-test/run.sh`): cube frame 0 and animation frames 1
and 300 (past the ring wrap) identical to the lab's words; the Q30 matrices
within 6e-8 of double precision over all 360 degrees. The whole panel needs
x-droid's m1n1 (`m1n1-patches/0001`: `x-droid,hidden-rows` on the
framebuffer node); without it the target is Linux's part of the panel.
Payload command line: as above with `xdroid_gfx_kf.selftest=2`.

**First run of the kernel cube (2026-11-22, patches 0005-0006, new m1n1).**
The thread starts and runs at 60 frames/s (the firmware's per-command
messages arrive every 8 ms, two per frame), but the driver logged each of
those messages at info level: 120 lines a second on the 115200-baud serial
console kept the CPU printing and starved userspace (the shell no longer
answered). Patch 0007 counts them instead.

**K1 done: the kernel cube (2026-11-22, patches 0005-0007, x-droid m1n1).**
Booted with `xdroid_gfx_kf.selftest=2`, the driver renders the cube on the
whole panel (m1n1 passes `x-droid,hidden-rows` = 90) and keeps it turning
from its kernel thread (confirmed on the screen: white to every edge and
beside the notch); the shell stays responsive:

```
gfx-kf: selftest: cube on 1125x2436 at 0x8b1624000 (stride 1136 px)
gfx-kf: selftest: cube frame 0: tiler 573 us, 3D 1150 us; turning at 60 frames/s
gfx-kf: cube frame 3600, 60 frames/s (last: tiler 150 us, 3D 1124 us), 5878 completion messages
```

About 1.3 ms of GPU time per full-panel frame.

**The cube crashed the firmware after 26 minutes (2026-11-22).** At frame
93068 the firmware panicked "Underflow of perpriority_inflight_commands[0] =
0x0 num_commands 0x1" (firmware `0xcc46`). The firmware counts each submitted
command into `X+0x69c8` and a 16-bit per-priority copy at `X+0x69d4`
(`0xc54c`) and subtracts on retirement (`0xcab0`). Read on the phone during
the cube, both grew by about 42 a second: the command rate (120/s) minus the
completion messages (about 78/s). 65536 / 42 s is the 26 minutes. Cause, from
OrchardLinux's A10 driver ("rule 4": the stamp is written before the
firmware retires the command, the event after): the cube dispatched the next
command as soon as the stamp appeared, sometimes before the retirement, and
such a command never left the count. Fix (patches 0009 and 0010): after each
stamp, wait for the command's event (the event ring's producer, one per
retired command), then acknowledge it. The status line now ends with the
count, which must stay near 0. Fewer completion messages
than commands: the firmware can announce several retirements with one
message (Orchard saw the same).

**K2a on the phone (2026-11-22, patches 0001-0010, booted with
`powervr.apple_enable=1 powervr.apple_selftest=2 cma=160M`).** powervr
probes the A11 and the cube turns from its self-test; the in-flight fix
holds:

```
xdroid-gfx-kf 204d20000.gfx-kf: gfx-kf: not started (boot with xdroid_gfx_kf.enable=1)
powervr 204000000.gpu: apple/gfx-t8015.bin (381728 bytes) in window ..., heap ...
powervr 204000000.gpu: GFX firmware running, Fender power state 1
powervr 204000000.gpu: [drm] Apple GPU: CORE_ID 0x7e1, CORE_REVISION 0x0 (ID 0.0.7.225, not checked)
powervr 204000000.gpu: self-test: cube on 1125x2436 at 0x8b1624000 (stride 1136 px)
powervr 204000000.gpu: GFX firmware initialized (209 us)
powervr 204000000.gpu: self-test: cube frame 0: tiler 0 us, 3D 1086 us; turning at 60 frames/s
[drm] Initialized powervr 1.0.0 for 204000000.gpu on minor 1
powervr 204000000.gpu: self-test: cube frame 3600, 60 frames/s (last: tiler 153 us, 3D 1071 us), 7201 completion messages, 0 in flight
```

- `/dev/dri/card1` and `/dev/dri/renderD128` exist (simpledrm is card0).
- The firmware reports taking the init data (`T+0xb188` = 1) 209 us after
  the init message. Frame 0's "tiler 0 us": the tiler had finished during
  that wait.
- With the retirement-event wait the firmware's in-flight count stays 0,
  and it now sends one completion message per command (7201 for frame 0's
  two commands plus 3600 frames of two), where it sent about 0.65 per
  command before: each retirement is handled on its own.

### K2b: the GPU on powervr's page tables

The firmware takes each GPU context's page-table root by physical address
from the array at `T+0x914c`. K2a pointed all of them at the lab's root in
the heap (`GFX_HEAP_GPU_ROOT`); K2b points them at the kernel VM context's
root (`pvr_vm_get_page_table_root_addr()`, `gfx_layout_set_gpu_root()`) and
builds the self-test's mappings with powervr's MMU code.

- **Same translations as the lab, by construction.** The render job keeps
  writing the lab's tables in the heap (the golden check stays as it is);
  `gfx_job_mappings()` reads them back as runs, and each run is mapped into
  the kernel VM context. The host test lists the cube job's 12 runs (3928
  pages): the tiler heap (48 MiB at `0x1600000000`, parameter-manager bit),
  the shader page at `0x1100000000`, the data pages at `0x1500000000`, the
  framebuffer at `0x1800000000`. It also shows two quirks of the lab's
  tables that run on the phone today and are therefore kept: GPU VA 0-2 MiB
  maps the framebuffer's first 2 MiB (the VA 0 table and the framebuffer's
  first L2 table share heap `0x10d000`, and the framebuffer is written
  last), and the 3D job remaps data pages 11 and 12 (the tiler's scissor and
  depth-bias bases) onto the pages behind data pages 2 and 3.
- **Mapping memory that is no GEM object.** The heap and the scanout buffer
  are not GEM objects, so `pvr_vm_map_contig()` hands powervr's MMU a
  one-entry sg table with the physical address (the GPU has no IOMMU here).
  PTE flags: none for `PA | 1`, `DRM_PVR_BO_PM_FW_PROTECT` for bit 62.
  Pieces stay within 2 MiB of GPU address: `pvr_mmu_op_context_create()`
  sizes its table preallocation from the sg offset, not the address.
- **TLB.** The mappings exist before the init message, whose generation
  words force a full invalidation; frames reuse them unchanged.
- **Open for K2c:** switching between VMs after init (a user VM per
  client). Orchard's A10 writes the root and bumps the context's generation
  (`T+0x9148`); on the A11 the firmware programs the GPU MMU (`0x17030` /
  `0x17038`) from `T+0x914c` on its power-up path. Whether it reloads a
  changed root on a generation change is still to be read from the firmware.
  (Answered the same day, K2c-1 below: it does not; the host writes the
  MMU's root registers itself.)

Running: as K2a. Expected in addition: `GPU page-table root: the kernel VM
context's at 0x...` and `self-test: 12 GPU mappings (3928 pages) through
powervr's page tables`, then the cube as before (status line `0 in
flight`). `powervr.apple_heap_tables=1` gives K2a's behaviour for
comparison.

**K2b on the phone (2026-11-22, patches 0001-0012, same command line as
K2a).** The GPU runs on powervr's page tables at the first try:

```
powervr 204000000.gpu: GPU page-table root: the kernel VM context's at 0x0000000801558000
powervr 204000000.gpu: self-test: cube on 1125x2436 at 0x8b1624000 (stride 1136 px)
powervr 204000000.gpu: self-test: 12 GPU mappings (3928 pages) through powervr's page tables
powervr 204000000.gpu: GFX firmware initialized (213 us)
powervr 204000000.gpu: self-test: cube frame 0: tiler 0 us, 3D 1080 us; turning at 60 frames/s
powervr 204000000.gpu: self-test: cube frame 3600, 60 frames/s (last: tiler 187 us, 3D 1058 us), 7201 completion messages, 0 in flight
```

The root lies in ordinary kernel memory (powervr's page-table pages,
written cached and cleaned with `dma_sync`), not in the firmware heap: the
GPU walks powervr's tables, with the same speed as the lab's.

### K2c: jobs from userspace

**Shape (Orchard's A10 driver, `bringup-driver-with-selftests.patch`).**
Orchard keeps powervr's whole job path (contexts, queues, `drm_sched`,
HWRT datasets, free lists, sync objects) and replaces only what touches
Imagination's firmware: Apple-specific command-stream definitions (which
register fields userspace may set, `pvr_apple_cmd_geom_stream` /
`_frag_stream`), a queue backend that writes Apple commands into the work
rings instead of the kernel CCB (`pvr_apple_queue.c`), contexts and VMs
without firmware objects, a "reserved" mapping helper for the driver's own
pages in every VM (`pvr_vm_map_reserved()`: GPU VA 0 and the data page),
and their rules 1-9 for ordering (A11 has already confirmed rule 4, the
retirement before the next dispatch, and rules 8-9).

**First question: per-client page tables on the A11.** From the firmware
(this session's reading, patch 0013's message):

- the GPU MMU has 32 context slots; `T+0x914c` holds a root per slot,
  `T+0x9150..` masks of valid slots; the firmware writes them into the GPU
  MMU (context number -> GPU `0x17030`, root >> 12 -> `0x17038`, fw
  `0x19abe`) on its GPU power-up path (fw `0x1c290`, called from the
  scheduler at `0x21154` / `0x222c8`);
- its TLB invalidation (`0x7ff` -> `0x18030`, wait for bit 0 of `0x18038`,
  fw `0x16288`) also copies changed generation words (`T+0x9148`) to the
  acknowledged copies at `X+0x100`;
- its own page-table walker (fw `0x19e20`, for its accesses to GPU memory)
  rereads a slot's root each time and notices a change;
- the parameter manager runs in context 2 (GPU.md), so a job's memory and
  the PM's heap must be reachable from the slots its units use.

Two models follow: one slot per client VM (as iOS presumably does: a root
per process), or one VM at a time in every slot, switched while the GPU is
idle (Orchard's rule 6 on the A10). Both need to know whether the GPU MMU
picks up a changed root between jobs. Self-test 3 measures that on the
phone instead of guessing.

| | Step | Status |
| --- | --- | --- |
| K2c-1 | VM switch probe (`powervr.apple_selftest=3`): which means make the GPU take a new root | **done** (2026-11-22): only the host's MMU register writes + TLB invalidation; model: one VM at a time |
| K2c-2 | User VMs: `CREATE_VM_CONTEXT` without an Imagination memory context, A11 heaps, `pvr_apple_switch_vm()` (patch 0014); checked from userspace with `pvr-test` | **passes on the phone** (2026-11-22) |
| K2c-3 | `SUBMIT_JOBS`: a client's render (its stream, target, colour) run through the kernel's TA/3D commands in its VM, synchronously (patches 0015-0016); checked with `pvr-cube` | **renders on the phone** (2026-11-22) |
| K2c-4 | Render contexts, sync objects, `drm_sched`: queued renders, fences signalled after the firmware's retirement events (patch 0017); checked with `pvr-cube queue` | **runs on the phone** (2026-11-22) |

**Running K2c-1:** as K2b, with `powervr.apple_selftest=3`. Expected: a
`vm probe:` line per step until one says `ran on VM B`, then `back to VM
A ... on VM A`, then the cube turning as before.

**K2c-1 result (2026-11-22, phone, `powervr.apple_selftest=3`):**

```
vm probe: VM A (kernel) root 0x0000000801b1c000, VM B root 0x00000008014bc000, hw root 0x801b1c000, mapping 0
vm probe: roots: frame 0, scratch 00000000 -> still VM A (hw root 0x801b1c000 before the frame, 0x801b1c000 after)
vm probe: roots after 2 s idle: frame 0, scratch 00000000 -> still VM A (hw root 0x801b1c000 before the frame, 0x801b1c000 after)
vm probe: roots + generations: frame 0, scratch 00000000 -> still VM A (hw root 0x801b1c000 before the frame, 0x801b1c000 after)
vm probe: roots + generations + MMU registers: frame 0, scratch ffffffff -> ran on VM B (hw root 0x8014bc000 before the frame, 0x8014bc000 after)
vm probe: back to VM A with "roots + generations + MMU registers": frame 0, scratch 00000000 -> on VM A (hw root 0x801b1c000)
self-test: cube frame 3600, 60 frames/s (last: tiler 152 us, 3D 1092 us), 7201 completion messages, 0 in flight
```

- The GPU MMU never reloads a root by itself: neither a changed root array,
  nor 2 s of idle (the firmware does not power the GPU down and up between
  jobs, so its power-up path never reruns), nor bumped generations.
- Writing the GPU MMU's root registers from the host (context -> `0x17030`,
  root >> 12 -> `0x17038`, for every context) and invalidating its TLB
  (`0x7ff` -> `0x18030`, bit 0 of `0x18038` acknowledged) switches at once,
  in both directions; the next frames run normally. The host also keeps the
  root array (`T+0x914c`, for the firmware's own walker and a later
  power-up) and the generations in step.
- **Model for K2c:** one GPU VM at a time in all 32 slots, switched from the
  host while the GPU is idle (Orchard's rule 6), with exactly these writes.
  One slot per client would need the field that selects a job's GPU
  context, which is still unknown; it can come later without changing the
  UAPI side. (Still so on 2026-12-07: the driver puts the running client's
  root in all 32 slots. Since patch 0034, K4b, the switch also invalidates
  the MMU's page-table caches for every slot.)

### K2c-2: user VMs

- `CREATE_VM_CONTEXT` builds powervr's page tables for the client and skips
  the Imagination firmware memory context (Orchard does the same).
- **A11 heaps** (`pvr_apple.h`, reported by `DEV_QUERY` and enforced by
  `VM_MAP`):

  | Heap | Base | Size |
  | --- | --- | --- |
  | general | `0x20_0000_0000` | 64 GiB |
  | USC code | `0x11_8000_0000` | 2 GiB |
  | region headers | `0x31_0000_0000` | 256 MiB (reported as 0 without quirk 63142, as upstream) |
  | vis test | `0x31_1000_0000` | 2 MiB |
  | transfer frag | `0x32_0000_0000` | 16 GiB |
  | PDS code/data | `0x36_0000_0000` | 4 GiB |

  Shader code must lie in the 4 GiB from the USC base (`P+0x10` =
  `0x11_0000_0000`); the kernel keeps that window's first 2 GiB (its shader
  page). Everything stays below 2^38, the A10's data-address limit (Orchard),
  until the A11's is known, and clear of the kernel's GPU addresses (VA 0,
  `0x15_...` data pages, `0x16_...` tiler heap, `0x18_...` scanout buffer),
  which K2c-3's commands will map into client VMs as reserved pages.
  (Since K4a, 2026-11-23, patch 0033: the PDS code/data heap is at
  `0x17_0000_0000`, as the state data heap. The other heaps are unchanged,
  and the A11's data-address limit is still not known.)
- `pvr_apple_switch_vm()`: one VM at a time, with K2c-1's writes; a VM that
  goes away while active hands the GPU back to the kernel VM context. Used
  by K2c-3's job submission.
- **`pvr-test`** (`tools/regread/pvr-test.c`, in the payload as
  `/usr/bin/pvr-test`): queries the GPU, the heaps and the static data areas,
  creates a VM and a 64 KiB buffer, writes it through its CPU mapping, maps
  it in the general and USC heaps, checks that mappings at the kernel's GPU
  addresses are refused, unmaps, checks that `CREATE_CONTEXT` is still
  refused, and frees everything. Its UAPI definitions
  (`tools/regread/pvr-uapi.h`) were checked against the pinned kernel's
  installed headers.

**Running K2c-2:** as K2b (`powervr.apple_selftest=2`), then on the phone
`pvr-test`: every line `ok`, last line `pvr-test: all checks passed`.

**K2c-2 on the phone (2026-11-22, patches 0001-0014, `powervr.apple_selftest=2`).**
`pvr-test` passes every check while the cube turns; the cube's next status
line still reads 60 frames/s, 0 in flight:

```
  ok    DEV_QUERY gpu info
        gpu_id 0x00000000000700e1, phantoms 0x01
        heap 0x0 general: base 0x2000000000 size 0x1000000000
        heap 0x1 pds code/data: base 0x3600000000 size 0x0100000000
        heap 0x2 usc code: base 0x1180000000 size 0x0080000000
        heap 0x3 region headers: base 0x3100000000 size 0x0000000000
        heap 0x4 vis test: base 0x3110000000 size 0x0000200000
        heap 0x5 transfer frag: base 0x3200000000 size 0x0400000000
  ok            none on Apple's firmware
  ok    CREATE_VM_CONTEXT
  ok    CREATE_BO 64 KiB / GET_BO_MMAP_OFFSET / mmap / written and read back
  ok    VM_MAP at the general heap's base
  ok    VM_MAP at the USC code heap's base
  ok    VM_MAP at GPU VA 0x15_0000_0000 (kernel data pages, outside the heaps): error -0x16
  ok    VM_MAP at GPU VA 0x11_0000_0000 (kernel shader page, outside the heaps): error -0x16
  ok    VM_UNMAP general heap / USC code heap
  ok    CREATE_CONTEXT (not translated yet): error -0x5f
  ok    GEM_CLOSE / DESTROY_VM_CONTEXT
pvr-test: all checks passed
```

The GPU ID packs the logged ID registers (0.0.7.225); one phantom from the
three clusters (powervr's `ROGUE_REQ_NUM_PHANTOMS`).

### K2c-3: renders from userspace

**What the client supplies, what the kernel keeps.** The cube's draw is
self-contained: a VDM stream with PPP state and vertices, two shaders, all
addressed through the stream's GPU address and USC offsets. Everything else
in the proven job is the kernel's: the tiler's parameter-manager state and
heaps, the background clear and end-of-tile programs, the PBE descriptor.
An A11 client has no compiler for the latter (Mesa's powervr driver emits
Imagination's ISA), so version 1 of the job format keeps them in the kernel:

- `SUBMIT_JOBS` with one job of type `DRM_PVR_JOB_TYPE_GEOMETRY` (no context,
  flags, sync operations, HWRT dataset) whose command stream is a `struct
  pvr_apple_render` (`pvr_apple.h`, 64 bytes): magic `XDR1`, the VM handle,
  the stream's and the target's GPU addresses in that VM, width, height,
  row pitch (x2r10g10b10, up to 1152x2464: the tiler's region-header and TPC
  areas are sized for the panel), the clear colour.
- The ioctl runs it synchronously and returns when both commands have
  retired. Contexts, sync objects and `drm_sched` fences are K2c-4.

(Since: this is the job format of 2026-11-22. The same command has grown
by optional fields, each shorter form still accepted: 80 bytes with a
depth buffer (K4d), 96 with scissor and depth-bias tables (K4i), 104 with
occlusion query results (patch 0056), 152 with the client's own background
and end-of-tile programs, several targets and 2 or 4 samples (patch 0057;
`kernel/phase1-patches/README.md`). Targets go up to 4096x4096 (K4j) in
eight formats (`pvr_apple.h`). The client now has a compiler, x-droid's
Mesa driver (`docs/MESA-G10.md`). Since patch 0051, 2026-11-25, no
self-test is needed: without one the first job clears a 64x64 buffer of the
driver's own.)

**How a client frame runs.** Rebuilding a whole job per render would also
rewrite the queue structures, whose fields the firmware updates; the proven
resubmission (the cube's frames) never does. So a client frame reuses the
kernel's job in the heap (from the boot self-test, hence
`powervr.apple_selftest=1`) and rewrites only the per-render part
(`gfx_client_frame()`: TA screen and tiling registers and program, the
stream base; 3D sizes, PBE descriptor, clear colour), then queues it like
`gfx_frame_ta()`. Host-tested: for the kernel's own stream and target it
gives exactly the frame path's bytes; with another target its screen
registers follow.

**Client VMs** map the kernel's pages at their fixed GPU addresses (shader
page `0x11_0000_0000`, data pages `0x15_...`, tiler heap `0x16_...`), read
back at init from a client job's tables; GPU VA 0 gets the zero page without
the parameter-manager bit, as in the kernel's jobs that run on the phone
(K2b). The scanout buffer is not mapped. Before each render the GPU switches
to the client's VM (K2c-1's writes) and its TLB is invalidated (powervr's own
flush after `VM_MAP`/`VM_UNMAP` needs Imagination's firmware).

**`pvr-cube`** (`tools/regread/pvr-cube.c`, in the payload): compiles the
kernel's render library in, creates a VM with a stream buffer, a shader
buffer (USC heap) and a target, builds the proven cube draw relocated to
those addresses (`gfx_cube_draw()`), submits two renders (30 and 75 degrees)
and checks the pixels: corners = the clear colour `0xe66337ff`, centre = a
cube face, no poison left. `pvr-cube show` also copies the image to the
middle of `/dev/fb0`.

**Running K2c-3:** boot with `powervr.apple_enable=1 powervr.apple_selftest=1
cma=160M`, then on the phone:

```
echo 0 > /sys/class/vtconsole/vtcon1/bind
pvr-cube show
```

Expected: two lines ending in `ok`, then `pvr-cube: the GPU rendered the cube
for userspace`, and the cube (75 degrees) on a violet square in the middle of
the screen.

**K2c-3 on the phone (2026-11-22, patches 0001-0016, `powervr.apple_selftest=1`).**
The GPU renders the cube for userspace at the first try, in the client's VM,
from the client's buffers:

```
pvr-cube: 0x0100 x 0x0100 target, buffers mapped in a new VM
  render at 0x1e degrees: corner 0xe66337ff, centre 0xc00003ff, clear 0x00afbc cube 0x005044 untouched 0x000000  ok
  render at 0x4b degrees: corner 0xe66337ff, centre 0xc00fffff, clear 0x00b61a cube 0x0049e6 untouched 0x000000  ok
  shown in the middle of /dev/fb0
pvr-cube: the GPU rendered the cube for userspace
```

Every pixel written (clear + cube = 65536), the centre a blue face at 30
degrees and a cyan one at 75. Also passing: 640x480, the panel's 1125x2436
into a client buffer (11 MB), and an odd 100x37. Each run creates a VM and
three buffers and destroys them after (the reserved mappings come and go
with the VM); the GPU stays on the last client VM until the next switch.

**The first `show` was blue, not violet: a bug in the tool, not the GPU.**
`/dev/fb0` is simpledrm's fbdev emulation, a shadow buffer in XRGB8888
(`FBIOGET_VSCREENINFO`: red at bit 16, green 8, blue 0, 8 bits each; stride
4500 = 1125 x 4, not the scanout's 4544) that simpledrm converts to the
panel's x2r10g10b10. The tool copied the GPU's x2r10g10b10 pixels unchanged,
so `0xe66337ff` read as R `0x63` G `0x37` B `0xff`: blue. `show` now converts
to the framebuffer's reported bitfields. `pvr-cube dump FILE` writes the raw
render; the 75-degree cube at 128x128, pulled to the Mac: exactly three
colours, the clear colour (11654 px), a cyan face (4621 px) and the green
neighbouring face nearly edge-on (109 px, the thin strip on the cube's right
edge).

**Checked against the lab's reference renderer** (`scripts/host/cube-ref.py`,
double precision, nearest triangle per pixel), on every second pixel of the
256x256 dumps (16384 samples):

| Angle | Reference (bg / cyan / green / blue) | GPU | Mismatches |
| --- | --- | --- | --- |
| 75 | 11653 / 4621 / 110 / 0 | 11654 / 4620 / 110 / 0 | 1 (an edge pixel) |
| 45 | 11204 / 2591 / 1278 / 1311 | 11204 / 2591 / 1278 / 1311 | 0 |

At 75 degrees the green face is genuinely a 3-4 pixel strip (about 0.2 mm
on the panel), too thin to see; `pvr-cube show at 45` shows three nearly
equal faces (confirmed on the screen, 2026-11-22).

### K2c-4: contexts, sync objects, fences

Orchard keeps powervr's whole job path for the A10 (job parsing, HWRT
datasets, free lists, queues) because Mesa drives it; their backend is a
`drm_sched` per queue whose `run_job` returns an Apple job's fence. powervr's
geometry jobs require an HWRT dataset (Imagination firmware objects) and
Imagination's command-stream format, which the A11's version-1 render job
does not use, so the A11 keeps powervr's pieces that fit and adds its own
scheduler:

- **Contexts:** `CREATE_CONTEXT` (type render, no static context state or
  call stack) builds a powervr context without firmware objects or queues;
  the handle, the per-file list and teardown stay powervr's. The context
  gets one entity on a device-wide `drm_sched` instance (the GPU does one
  render at a time). Releasing the context flushes its queued jobs.
- **Submission:** `SUBMIT_JOBS` with a context handle (the render's
  `vm_context_handle` 0: the VM is the context's) queues the job and
  returns. powervr's `pvr_sync.c` helpers, which work on any
  `drm_sched_job`, turn its sync operations into dependencies (WAIT) and
  attach its finished fence to syncobjs (SIGNAL, binary or timeline), in
  powervr's order: collect, add dependencies, arm, update fences, push, push
  fences.
- **Completion:** `run_job` runs the render with K2c-3's path (TA, then 3D,
  each waited for until retired: stamp, then event) and returns a fence that
  is already signalled, with the render's error if it failed; a failed
  dependency skips the render. Without a context handle `SUBMIT_JOBS` stays
  synchronous (K2c-3, `pvr-cube`).
- Not yet: implicit synchronisation through buffer reservations, more than
  one job per `SUBMIT_JOBS`, renders overlapping on the GPU (the next render
  is queued only after the previous one has retired, so a job waits in the
  scheduler, not on the GPU). (All three still not done on 2026-12-07.
  Mesa queues its renders on such a context since Mesa `0070`, 2026-11-26,
  and gives Android native fences from the syncobj; ANDROID-GPU.md stage
  3.)

**`pvr-cube queue`**: a VM, a render context and syncobjs A and B; two renders
(30 and 45 degrees, own stream and target each) queued at once, the second
waiting for A (signalled by the first) and signalling B; the tool waits for B
(5 s at most) and checks both targets.

**Running K2c-4:** as K2c-3 (`powervr.apple_selftest=1`), then `pvr-cube
queue`: both renders `ok`, last line `pvr-cube: queued renders done, in order,
signalled`.

**K2c-4 on the phone (2026-11-22, patches 0001-0017, `powervr.apple_selftest=1`).**

```
pvr-cube: 0x0100 x 0x0100 targets, queued through a render context
  queue: both submitted after 0x00001f us, B signalled after 0x00035e us
  queued render at 0x01e degrees: corner 0xe66337ff, centre 0xc00003ff, clear 0x00afbc cube 0x005044 untouched 0x000000  ok
  queued render at 0x02d degrees: corner 0xe66337ff, centre 0xc00fffff, clear 0x00af10 cube 0x0050f0 untouched 0x000000  ok
pvr-cube: queued renders done, in order, signalled
pvr-cube: 0x0465 x 0x0984 targets, queued through a render context
  queue: both submitted after 0x000009 us, B signalled after 0x000a86 us
  ...  ok / ok
```

- Both `SUBMIT_JOBS` return in 9-31 us; B is signalled 0.86 ms (256x256)
  or 2.7 ms (full panel size) after the first submission, about 1.35 ms per
  full-size render, as the kernel's own cube.
- Each queued render matches the synchronous render at its angle pixel for
  pixel in the counts (30 degrees: `0xafbc` / `0x5044` at 256x256,
  `0x23c31e` / `0x060df6` at 1125x2436, as in K2c-3).
- The plain synchronous `pvr-cube` still passes on the same boot.
- The first run showed the 45-degree cube in both targets: the tool's two
  draws shared one shader block, whose vertex state program holds the
  address of its stream's vertex pointer, so the second draw redirected the
  first. Each draw now has its own block (a client rule, not a kernel bug).

## K3: the display (page flip at vblank)

Goal: the GPU renders into buffers the display scans out, and the driver
switches the scanout address at the frame boundary (no tearing, real 60 Hz
pacing). Today Linux has only m1n1's static framebuffer through simpledrm,
and the GPU renders straight into the buffer being scanned out (GPU.md
"Edge glitches"). (That was the state before K3d; the KMS driver has
replaced simpledrm since 2026-11-22.)

### What is known (2026-11-22)

- **Hardware (the phone's Apple device tree, `.cache/ios/adt.bin`):** no
  display coprocessor (DCP) on the A11; the AP drives `disp0`
  (`disp0,t8015`): registers at arm-io + `0x18000000` (`0x2a6000` bytes),
  `+0x18708000` (`0x1000`) and `+0x320b8000` (`0x1000`), interrupts 220,
  226, 217, 218, 219; its IOMMU `dart-disp0` (`dart,t8015`) at
  `+0x18700000` / `+0x18704000`; the panel link `mipi-dsim`
  (`mipi-dsim-1,synopsys`) at `+0x18400000`; the display PMU
  (`display-pmu,acorn`) on i2c3. The scanout buffer is at `0x8b1624000`
  (1125 x 2436, stride 4544 bytes, x2r10g10b10; GPU.md).
- **Orchard's A9/A10 display driver** (`drivers/gpu/drm/adbe/adbe_drv.c` in
  OrchardLinux's kernel, the tree pinned for Android): a KMS driver that
  adopts iBoot's mode and flips through the ADBE pipe's parameter FIFO
  (FIFO port `0x10c0`, plane base `0x4030`, stride `0x4038`, "packet
  applied" status bit 10 = flip done), at the same offsets as upstream's M1
  Touch Bar driver (`drivers/gpu/drm/adp`, in our tree). **Not the A11's
  layout:** read on the phone (read-only, `regread`), `disp0` + `0x1014`
  is not the FIFO version `0x13`, the "plane base" `0x4030` is not the
  scanout address, and the "frame counter" `0x1034` does not move.
- **iOS's A11 display driver** is `com.apple.driver.AppleMobileDispH10P`
  (`IOMobileFramebuffer`, `AppleCLCD`), Apple's block-structured "UP" pipe
  (`UPPipe_H10P`) of about twenty blocks: `UPBlock_GenPipe_v2` (the kext
  says "ADP is generic pipe": most likely the plane pipe), `UPBlock_VFTG_v1`
  (the timing generator: vblank), `UPBlock_Blend_v1`, `UPBlock_DPB_v3`,
  `UPBlock_Dither_v3`, `UPBlock_ColorManager_v1`, `UPBlock_AAP_v8`, ...
  Register writes go to the hardware as streams (`AppleRegisterStream`,
  "generic packets") through a PIODMA engine that applies them at frame
  boundaries (the counterpart of the A9's parameter FIFO), and an M3
  coprocessor is reached over a mailbox (`MailboxChannel`,
  `init_m3_timing_parameters`, "M3 TimeBase").

### Steps

| | What | Status |
| --- | --- | --- |
| K3a | From the kext: each block's offset in `disp0`, the GenPipe layer's base and stride registers, the VFTG's frame/vblank status. Confirmed read-only on the phone: the live layer base reads the scanout address, its stride 4544 | **done** (2026-11-22): GenPipe 0 at `disp0` + `0x50000`, base `0x50020` = scanout - `0x800000000`, stride `0x50028` = 4544 |
| K3b | Vblank: the frame counter or interrupt at 60 Hz, read-only first | **done** (2026-11-22): status bits 20/21 of `+0x45818` at 60/s, interrupt on AIC 217 (disp0's third) with them enabled in `+0x4581c` |
| K3c | A page flip from the kernel: the layer base switched between two buffers at the frame boundary (directly at vblank, or through PIODMA as iOS does); the cube without tearing | **flip works** (2026-11-22, probe v3): the layer registers are double-buffered; `+0x4602c = 0x1000 \| tag << 8` commits them at the next frame, `+0x46030` bits 11:8 report the tag. The cube through it: with K3d |
| K3d | A KMS driver that adopts iBoot's mode (as Orchard's `adbe`), its planes scanning out the GPU's buffers, vblank events | **done** (2026-11-22): `drivers/gpu/drm/h10p` (patch 0024) replaces simpledrm, one XRGB8888 plane, flips at 60 Hz with events; the cube full screen at 60 fps, rendered by the GPU straight into the scanout buffers (patch 0025, `pvr-cube kms`); XRGB2101010 too, 10-bit confirmed on the panel |

### K3a: the layer registers (2026-11-22)

**Method.** The kext has no RTTI; its blocks are found through their
kalloc_type allocation sites: the string `site.UPBlock_GenPipe_v2` is the name
of a kalloc type view, the code that passes that view to the allocator is in
`UPPipe_H10P::init` (`0xfffffff005c73c50`), and the constructor right after
stores the vtable (GenPipe: `0xfffffff006dfcfb0`, two instances, index at
object `+0x38`, kept at pipe `+0x1b90`; VFTG: `0xfffffff006e01260`, at pipe
`+0x1be0`). Register accesses go through small helpers on the register
stream: read `0xfffffff005c6752c` (`mmio[(stream->off + reg) & ~3]`), write
`0xfffffff005c6755c(stream, reg, value)`.

**GenPipe (the layer).** GenPipe method 27 (`0xfffffff005c6ab3c`) reads the
live surface back (iBoot's boot surface) from absolute offsets in `disp0`'s
first window: `0x50004` bit 31, per plane `0x50020 + 4i` (base) and
`0x50028 + 4i` (stride), `0x5001c` (format, decoded against a table at
`0xfffffff004f7d8e0`). Read on the phone (`regread 0x218050000 16`):

| Register | Value | Meaning |
| --- | --- | --- |
| `+0x50004` | `0x80000001` | bit 31: layer enabled |
| `+0x5001c` | `0x03dc8001` | pixel format (x2r10g10b10 for iBoot's surface) |
| `+0x50020` | `0xb1624000` | plane 0 base: the scanout `0x8b1624000` minus the DRAM base `0x800000000` (a 32-bit bus address, as Orchard found on the A9) |
| `+0x50024` | `0xb20b4000` | plane 1 base, `0xa90000` above plane 0 (the plane size rounded to 16 KiB) |
| `+0x50028` | `0x11c0` | plane 0 stride: 4544 bytes |
| `+0x5002c` | `0x440` | plane 1 stride |
| `+0x50038`, `+0x5003c` | `0x04650984` | 1125 x 2436 (source and destination size) |

**VFTG (the timing generator)** at `disp0` + `0x48000`: iOS reads `0x48024`
bit 30 (timing running; reads `0xe0004088`), polls `0x48050` until its upper
half is non-zero (reads 0), and `0x4870c` (reads `0x100`). Nothing there
counts frames in a second's read; the kext's M3 timing parameters
(`vbi-advance-lines`, `m3_event_callback_gated`) suggest that vblank on the
A11 is signalled through the M3 coprocessor's mailbox: K3b.

### K3b: the vblank interrupt (2026-11-22)

**From the kext.** The display driver creates a filter interrupt source on
disp0's interrupt 0 (AIC 220; `0xfffffff005c779d0`, filter
`0xfffffff005c75074`, action `0xfffffff005c751e8`). The filter reads disp0
+ `0x45818`, writes the set bits back except bit 0 (write one to clear),
ORs them into a pending word for the action, and for bit 20 takes a
timestamp (a vtable call whose result goes to object `+0x1c90`). The action
handles bits 11, 19, 20, 30 and 31. Elsewhere
(`0xfffffff005c74e40`) iOS writes disp0 + `0x4581c` with its value ORed with
`0xc0180c08` (bits 3, 10, 11, 19, 20, 30, 31): the enable mask. Nearby,
iOS writes `0x80000` (bit 19) to `0x45820` and 1 to `0x4580c`; their roles
are open.

**On the phone, read-only** (`regread 0x218045800 16`): status `0x45818` =
`0x00300600` (bits 9, 10, 20, 21: set and never acknowledged under Linux),
`0x45820` and `0x45828` hold the same value, enable `0x4581c` = `0x8`
(iBoot leaves only bit 3). In a scan of the 22 registers the kext both
reads and writes, only VFTG `0x48024` changed between two reads (low bits
`0x88` -> `0x82`).

**The probe** (patch 0018, `xdroid_disp_probe.enable=1`) settles it with
two writes only (acknowledging the status, enabling bit 20 for a second):
it counts each status bit's returns in a second of polling and the
interrupts with bit 20 enabled. A bit that comes back 60 times a second is
the frame boundary; the interrupt count shows whether AIC 220 delivers it.

**Running K3b:** add `xdroid_disp_probe.enable=1` to the command line (any
GPU settings), then `dmesg | grep disp0`. Expected: `bits back: ... bit 20:
60` (or 59-61), and `bit 20 enabled for a second: ~60 interrupts`.

**First probe run (2026-11-22, patch 0018):**

```
disp0: status 0x300600, enable 0x8 (layer base 0xb1624000, stride 4544)
disp0: polled the status 1667 times in a second, bits back: bit 10: 60 bit 20: 60 bit 21: 60
disp0: bit 20 enabled for a second: 0 interrupts, 0 with bit 20, bits seen 0x0
```

- **The frame boundary is in the status register:** bits 10, 20 and 21 each
  come back exactly 60 times a second (the panel's 60 Hz). A vblank wait can
  already poll bit 20 (acknowledge, then wait for it).
- **No interrupt arrived** on AIC 220 with bit 20 enabled, not even for bits
  10 and 21 (enabled by iBoot? bit 3 only), so something else gates the line,
  or disp0's frame interrupt is one of its other four (226, 217, 218, 219).
  The kext writes 1 to `0x4580c` and bit 0 of `0x45818` in a power or mode
  sequence (`0xfffffff005c6074c`); its role is open.

**Probe v2** (patch 0019) takes all five interrupts and counts each with
iOS's enable bits and with `0x4581c` cleared, and with
`xdroid_disp_probe.flip=1` tries a first page flip: a copy of the scanout
with a green band across the middle, put on the layer at the frame
boundary (`0x50020` = the copy's bus address), three seconds, then back.

**Running probe v2:** command line with `xdroid_disp_probe.enable=1
xdroid_disp_probe.flip=1` (`powervr.apple_selftest=1` makes the screen
violet first), then `dmesg | grep disp0`. On the screen: a green band across
the middle for three seconds about 4 s after the kernel starts, if the base
write takes effect by itself.

**Probe v2 (2026-11-22, patch 0019, `xdroid_disp_probe.flip=1`):**

```
disp0: interrupts in a second, enable 0xc0180c08 (iOS's bits added): [0] 64 (bits 0x400) [1] 0 (bits 0x0) [2] 64 (bits 0x300000) [3] 0 (bits 0x0) [4] 0 (bits 0x0)
disp0: interrupts in a second, enable 0x0 (cleared): [0] 0 ... [4] 0
disp0: flip: layer base 0xb1624000 -> 0xc400000 (buffer 0x000000080c400000), reads 0xb1624000 after the next frame
disp0: flip back: layer base reads 0xb1624000
```

- **The vblank interrupt is AIC 217** (disp0's third, index 2): with iOS's
  enable bits it fires with status bits 20 and 21 (`0x300000`), 64 times in
  the slightly-over-a-second window; AIC 220 (index 0) carries bit 10. The
  first probe listened on AIC 220 only. `+0x4581c` is an enable (cleared:
  nothing fires). Interrupt 1, 3 and 4 stayed silent.
- **A plain write of the layer base does not take:** `+0x50020` reads
  iBoot's address again after the next frame (no green band on the
  screen). The pipe takes new layer state another way: a pending copy and a
  commit, or iOS's register streams through the PIODMA engine. K3c reads
  that from the kext (GenPipe's swap programming, `program_swap`,
  `swap_flush_stream`).

### K3c: the swap commit (2026-11-22)

**From the kext** (iOS 16.7.16, `AppleMobileDispH10P`):

- **Register streams.** Every block writes through `AppleRegisterStream`
  (write `0xfffffff005c6755c` -> `0xfffffff005c6758c`): the address is the
  stream's base (`+8`) plus the register. With the stream in direct mode
  (`+0x28`) that is an MMIO write into disp0, otherwise it is queued for the
  PIODMA engine (`+0x10`), which replays it in order. During normal
  operation the base is `0x200000` (`push_black_frame`,
  `0xfffffff005c766d0`, sets it back after writing with base 0). Read on the
  phone, disp0 + `0x200000` mirrors the live registers (the same layer
  values, frame counters that keep moving), so the second window looks
  like an alias of the same registers (probably the address PIODMA
  uses), not a separate pending copy.
- **`UPPipe_H10P::program_swap`** (`0xfffffff005c7698c`, vtable slot
  `0x1c8`) asks each block to program its part of the swap. For a GenPipe
  that is `0xfffffff005c6c6d4`: its registers sit at `0x50000 + 0x8000 *
  index`, and the enable word `+0x04` is written last.
- **The commit.** `program_swap` ends with
  `UPPipe_H10P::swap_flush_stream` (`0xfffffff005c76f78`, slot `0xa18`).
  When the pipe's run state (`+0x1c60`) is at least 2, it writes disp0 +
  `0x4602c` = `0x1000 | (tag & 0xf) << 8`, then flushes the stream.
  - The tag is a 4-bit swap number: `UnifiedPipeline` takes it from `+0x16ac`
    and counts it up mod 16 per swap (`0xfffffff005cd3074`).
  - In run states 3 and 4, the swap is also queued for the M3 coprocessor.
  - `push_black_frame` clears `0x4602c` (and `0x46140`).
- **Done.** The swap-done path reads the last applied tag from `0x46030`
  bits 11:8 (`0xfffffff005c77e18`). Run mode is `0x46020`: iOS checks for
  `0x41`/`0x42`. Frames are counted at `0x46038`.

**Probe v3** (patch 0022, `xdroid_disp_probe.enable=1
xdroid_disp_probe.flip=1`) flips with that commit:

```
disp0: flip: run mode 0x42, done 0x0, commit reg 0x0, frame 53000; buffer 0x0000000812400000
disp0: flip: base 0x12400000 (reads 0xb1624000 before the commit), commit 0x1100: tag reported after 20095 us, done 0x100, commit reg 0x1100, 1 frames, base reads 0x12400000
disp0: flip: base reads 0x12400000 a frame later
disp0: flip back: base 0xb1624000 (reads 0x12400000 before the commit), commit 0x1200: tag reported after 24005 us, done 0x200, commit reg 0x1200, 1 frames, base reads 0xb1624000
```

- **The layer registers are double-buffered.** A write goes to a pending
  copy, and readback shows the live value until a commit. Without a commit,
  the pending copy is dropped (probe v2: the base "reverted").
- **A commit takes effect at the next frame boundary.** One frame later the
  live base is the new buffer, `0x46030` shows the tag, and the base stays
  there. The flip back works the same way. A flip from the kernel is
  therefore: write the plane registers, write `0x4602c`, wait for the tag
  in `0x46030` (or the vblank interrupt, AIC 217).
- **Seen on the screen.** A second run (tags 3 and 4, 28 ms and 32 ms)
  was watched: the green band showed across the middle for three seconds,
  then the screen returned to the original image. The tag counter survives
  a kexec (it carried on from 2), so a driver starts from the value in
  `0x46030`, not from 0.
- **Frame counter.** It read 53000 at 4 s into this kernel: the display has
  been running since iBoot, through the kexecs.

### K3d: the KMS driver (2026-11-22)

**XRGB8888 on the layer.** iOS builds the GenPipe format word (`0x5001c`)
from its pixel descriptor (table at `0xfffffff004f86e30`: fourcc, type 3
= RGB, class, bytes per pixel, component order). The function is
`0xfffffff005c6ae60`; the fields are:
- bits 25:24 from `0xfffffff005c6ac78` (BGRA: 1)
- bits 27:26 from `0xfffffff005c6ad24` (BGRA: 1)
- bits 22 and 21 set for every RGB surface
- bit 23 for two planes
- channel order (bits 13-20) and low bits as iBoot left them (`0x1c8001`)

That gives `0x057c8001` for 'BGRA' (DRM XRGB8888). The same rules
reproduce iBoot's two-plane 'b3a8' (`0x03dc8001`, the surface m1n1 hands
Linux as x2r10g10b10) except bit 21. Probe v4 (patch 0023) showed it on the
screen:
- A first word with bits 22:21 clear showed red for violet; the top byte
  is not alpha.
- `0x057c8001` and `0x055c8001` both showed a red/green/blue/white test
  pattern correctly.

**The driver** (`drivers/gpu/drm/h10p`, `CONFIG_DRM_APPLE_H10P`, patch 0024,
modelled on Orchard's `adbe`):
- **Adopting iBoot's mode.** It checks the run mode (`0x46020`), the layer
  enable, iBoot's format, a moving frame counter, and that m1n1's
  framebuffer lies inside the live layer. It never touches timings, the
  DSI link or the panel, and replaces simpledrm through the aperture
  helpers. The mode is the layer's size (1125x2436, 60 Hz, 62 x 135 mm).
  fbdev runs on the plane (140x152 characters, the full panel; simpledrm's
  window was 2346 rows).
- **Bus addresses** are physical minus DRAM's base `0x800000000`. That is
  the upper half of the boot framebuffer's address, not the memory node's
  start, which m1n1 moves to `0x800dc0000`; the first boot failed on that.
  Buffers are plain DMA allocations (the DART stays in bypass), 64-byte
  aligned.
- **Flips.** Format, stride and base, then the swap commit (`0x4602c`).
  Vblank is bit 20 on AIC 217. A flip completes at **bit 10 on AIC 220**,
  the frame boundary, where iOS completes swaps (its interrupt action
  `0xfffffff005c751e8` calls the swap-done path on bit 10 when `0x45004 &
  0x70` is 0).
- **Measured** with a trace of the first flips:
  - A swap committed in frame N is latched at the boundary to N + 1: the
    live base and format read the new values at that bit 10.
  - `0x46030` reports the tag only later in N + 1.
  - So the flip completes at the first bit 10 where the live base and
    format are the committed ones. The tag, three frames and 100 ms are
    fallbacks.
  - Completing on the tag instead halved the rate to 30 flips/s.
- **Commit tail:** `drm_atomic_helper_commit_tail_rpm()` with
  `wait_for_flip_done` in place of `wait_for_vblanks`. Old buffers are
  released only after the pipe has moved off them. With the stock tail, a
  page flip right after `SETCRTC` got `-EBUSY`.
- **Disable and shutdown** put iBoot's surface back (cleared to black, in
  iBoot's format), so a kexec'd kernel adopts the pipe as iBoot left it.
  Kexec from a kernel running the driver works.
- **Device tree:** the display-pipe node gets `apple,t8015-display-pipe`
  (the probe's compatible second) and the four display power domains the
  boot framebuffer holds. That needed one full boot; the probe now needs
  `h10p_drv.enable=0`.

**Checks on the phone:**
- `kms-flip` (two dumb buffers, a bar moving 64 rows per frame): 300 flips
  at 59.96 flips/s, no vblank sequence skipped, no tearing seen.
- `pvr-cube kms`, the cube on the whole screen:
  - Two scanout buffers exported (PRIME) into powervr and mapped into the
    GPU's VM; every frame the GPU renders straight into the back buffer.
  - Render format 1: the library's target format, patch 0025, with the
    lab's BGRA8 descriptor, state words and tile stores from iOS captures.
  - Result: 600 frames at 59.96 fps, 1.4 ms of GPU time per frame. The
    screen showed the cube spinning correctly.

**10-bit (XRGB2101010) on the plane.** iOS's only single-plane 10-bit
layer format, 'w30r' (word `0x017c8001` by the rules above), is
CoreVideo's wide-gamut extended-range encoding (0.0-1.0 at about codes
384-895), not DRM's XRGB2101010. The standard-range 10-bit format is
iBoot's own 'b3a8': 30-bit RGB in plane 0 plus an 8-bit alpha plane.
- **The alpha plane is ignored:** iBoot's alpha plane (`0x50024` =
  `0xb20b4000`, stride `0x440`, in iBoot's carve-out) is all zeros, and the
  image still shows.
- **The driver** offers XRGB2101010 with iBoot's word `0x03dc8001` and
  never programs plane 1, which keeps iBoot's registers. fbdev stays on
  XRGB8888 (fbdev has no depth 30).
- **On the phone:**
  - `pvr-cube kms10`: the GPU renders x2r10g10b10 (render format 0) into
    XRGB2101010 scanout buffers, 300 frames at 59.96 fps, 1.4 ms per
    frame.
  - `kms-flip grad` shows four bands: dark and full grey ramps in 10-bit
    and the same rounded to 8-bit steps. The 10-bit bands looked smoother
    than the 8-bit ones, so the 10 bits reach the panel (with the pipe's
    dither stage in between).

**For Android (2026-11-22, patches 0026-0027):**
- **Cached buffers.** Without a GPU driver, Android's apps and SurfaceFlinger
  render with the CPU, which reads write-combined memory very slowly. The
  driver's own buffers are now cached (`map_noncoherent`). The damaged rows
  are written back before each plane update, framebuffers carry the dirty
  hook (fbdev's drawing becomes commits), and new dumb buffers are written
  back once, so the allocator's zeroing cannot later land on a GPU render.
  On the phone: flips at 59.96/s, the GPU cube at 59.96 fps, no warnings.
- **Display off.** Disabling the CRTC (Android's screen off, fbdev blank)
  commits the layer control word (`0x50004`) as 0, as iOS's GenPipe does
  for a swap with no surface for the layer (`0xfffffff005c6c8f8`). The pipe
  stops reading the 11 MB frame 60 times a second. Each commit writes the
  control word read at probe (iBoot's `0x80000001`) with the next buffer.
  Shutdown puts iBoot's layer back (its surface, cleared, its format), so
  a kexec'd kernel adopts the pipe. On the phone: blank 0 -> layer
  `0x00000000`, unblank -> `0x80000001`; blank, kexec, and the next kernel
  adopts the pipe and flips at 60/s. The saving could not be measured:
  the SMC exposes no system power on this kernel, and the battery's
  charge current is held constant by the charger.
- **The panel stays on.** iOS's panel driver (`AppleSummitLCD`, ADT
  `lcd,summit` under `mipi-dsim`) switches the panel off in `_lcdEnable`
  by cutting its supplies (`function-vdd`, `function-vci`), asserting
  reset and turning off high-speed mode and the DSI interface. Powering
  on replays the cold start (supplies, reset, DSI PHY, vendor commands
  such as `0x15` `B2 AC` and `53 20`). It never sends the DCS sleep
  commands (`0x28`, `0x10`). The DSI PHY and PLL are set up by iBoot, so
  a full panel power-off is out of reach until that sequence is derived.
  With the layer off the panel shows black, and on an OLED black pixels
  draw almost nothing; brightness to 0 (Orchard's DSI backlight driver,
  Android's lights HAL) does the rest.

**Open:** Mesa on top (no milestone yet), the full panel power-off (the
cold-start sequence above), and runtime power management of the pipe's
power domains.

(Since: Mesa on top is done. OpenGL ES through x-droid's Mesa driver has
drawn on this driver's buffers since 2026-11-23 (K4c: `gles-test demo` on
the panel; `docs/MESA-G10.md`), and under Android since 2026-11-25
(`docs/ANDROID-GPU.md` stage 3). The other
two are still open on 2026-12-07. For the panel, the off half is derived
and the on half, the DSI host's PLL and PHY setup and the panel's init
commands, is not (POWER.md "The panel off with the screen", 2026-11-29).
The pipe's power domains stay on, also over suspend
(`kernel/android-patches` 0019).)

### K3e: a second layer (2026-11-22)

Why: SurfaceFlinger composes every frame on the CPU (SwiftShader, about
32 ms per frame on the full panel). With a second hardware layer,
drm_hwcomposer can put the app's buffer on one layer and SurfaceFlinger's
composition of the rest (status and navigation bars, cached while they do
not change) on the other. Most frames then need no composition at all, and
later, with a GPU, they still save power. (Since 2026-11-25 SurfaceFlinger
composes on the GPU, `docs/ANDROID-GPU.md` stage 3; the second layer is
still used for direct scan-out.)

**From the kext** (iOS 16.7.16, `AppleMobileDispH10P`, read from the
kernelcache file):

- **Two GenPipes.** `UPPipe_H10P::init` (`0xfffffff005c73c4c`) builds two
  `UPBlock_GenPipe_v2` (index at object `+0x38`, kept at pipe `+0x1b90` and
  `+0x1b98`), and every GenPipe register is `0x50000 + 0x8000 * index +
  reg`. GenPipe 1 is at `disp0` + `0x58000`, with the same layout.
- **GenPipe registers** (surface programming, `0xfffffff005c6ae60` and the
  helpers after it):

| Register | Value |
| --- | --- |
| `+0x04` | control: bit 31 enabled (written last in a swap; 0 = no surface) |
| `+0x0c`, `+0x10` | written 0 |
| `+0x1c` | format word (K3d) |
| `+0x20 + 4i`, `+0x28 + 4i` | plane i base (64-byte aligned bus address) and stride |
| `+0x30 + 4i`, `+0x38 + 4i` | plane i source rectangle: `x << 16 \| y`, `w << 16 \| h` (chroma planes divided by their subsampling) |
| `+0x40` | source `w << 16 \| x` |
| `+0x44`, `+0x48` | destination rectangle on the screen: `x << 16 \| y`, `w << 16 \| h` (`0xfffffff005c6b460`, the layer's second rectangle) |
| `+0x5c` | `0x100 \| ` mask of the planes programmed below |
| `+0x60 + 4i`, `+0x70 + 4i` | per plane: origin and size again, adjusted for horizontal (flag bit 2) and vertical (bit 1) flips (`0xfffffff005c6b3c4`) |
| `+0xb0`-`+0x130` | the scaler (source size different from destination size), not used yet |

(Corrected on 2026-11-26 by `docs/DISPLAY-LAYERS.md`, "Corrections to
K3e": `+0x60 + 4i` and `+0x70 + 4i` are up to four active regions of the
source, not per-plane copies. `+0xb0`-`+0x12c` are the layer's colour
stages, not the scaler; the scaler is `+0x88`-`+0xac` with coefficient
RAM at `+0x5818` and `+0x5c98`.)

- **The Blend block** (`UPBlock_Blend_v1`, vtable `0xfffffff006dfd2d0`, at
  pipe `+0x1ba0`) is at `disp0` + `0x60000`. Its reset (`0xfffffff005c6d1e0`)
  writes `0x60008`-`0x60010` = 0, `0x60004` = 0, `0x60014` = `0x3ffffc00`,
  `0x60018` = `0x3ffffc01`. Per swap (`0xfffffff005c6d270`):
  - `0x60014 + 4k`: layer slot k's control word, `0x3ffffc00 | k` with the
    blend mode in bits 5:4: `0x30` for RGB without alpha, `0x20` for RGB
    with premultiplied alpha, `0x10` for everything else (YUV, alpha not
    premultiplied, or the single-layer case below). Read as: bit 4 =
    ignore alpha (opaque), bit 5 = premultiplied blending. Bits 29:10 stay
    all ones (most likely the layer's opacity).
  - `0x60004`: 1 when there is a single opaque layer (blending bypassed),
    else 0.
  - `0x60008`-`0x60010`: three 24-bit values (most likely the background
    colour), `0x6001c`: a flag.

**On the phone** (phase 1, `regread`, iBoot's state):
- The blend block runs bypassed: `0x60004` = 1, slot 0 = `0x10`, slot 1 =
  `0x01`. GenPipe 0 matches the table above (destination size at `+0x48`,
  `+0x5c` = 1, sizes again at `+0x70`/`+0x74`).
- GenPipe 1 is idle (control 0, format `0x001c8000`, `+0x5c` = `0x100`).
  Its power domain `disp0_gp1` (pmgr `+0x80838`) is on, as is
  `disp0_gp0`; Linux's device tree has both disabled, so they stay as
  iBoot leaves them. (`disp0_gp`, `+0x802c8`, listed as their parent,
  reads 0.)
- iBoot's 1:1 scaler state on GenPipe 0: `+0x90`, `+0x94`, `+0xa8`, `+0xac`
  = `0x00100000` (1.0 in 12.20), `+0xb0` = 1. GenPipe 1's reset values
  there are 0 (and `+0xb0` = `0x1111`): the first overlay test showed the
  buffer's top rows stretched into a wide rectangle until these were set.

**The overlay plane** (patch 0031, Android 0007): GenPipe 1 as a DRM
overlay above the primary, a source rectangle and a position, no scaling,
XRGB/ARGB/XBGR/ABGR8888, premultiplied alpha (blend slot 1 `0x3ffffc21`,
slot 0 `0x3ffffc30`, bypass 0); immutable zpos 0/1 and the pixel blend mode
property for drm_hwcomposer. Off: control 0 and iBoot's blend values, also
when parking for a kexec (read back after one: unchanged from iBoot's).

**Seen on the panel** (`kms-flip overlay`, 2026-11-22): a 512x512 ARGB8888
square moving over a striped background, its opaque red half, its 50 %
green quarter with the stripes dimmed behind it and its transparent
quarter all as drawn, so slot 1 is on top and blends premultiplied. 600
position updates in 10 s (59.96/s); primary flips unchanged (59.96/s).

**Next:** Android (drm_hwcomposer assigns layers to both planes), then
the scaler (from iOS's code, `+0xb0`-`+0x134`) if drm_hwcomposer wants
scaled layers.

(Since: Android is done. With patch 0031 folded into Android 0007,
drm_hwcomposer put moving content on the overlay the same day, and on the
build machine's kernel on 2026-11-23: both planes on the CRTC, 89 % of all
pixels scanned out directly (`docs/ANDROID-BUILD.md`, "DRM display stack on
the phone"). The scaler is still not used on 2026-12-07; its registers
are read from iOS in `docs/DISPLAY-LAYERS.md`, section 5.)

### K3f: the colour stages (2026-11-24)

**Symptom.** Under phase 1 the panel showed colours paler than the same
frame read back offscreen and viewed on the Mac (`gles-test showcase`).
The GPU's pixels were right. The difference is in the display pipe:
patches 0024-0031 program only the layers, and the colour stages stay
as iBoot leaves them.

**The pipe's blocks** (iOS 16.7.16, `AppleMobileDispH10P`, read from the
kernelcache file). `UPPipe_H10P::init` (`0xfffffff005c73c4c`) allocates
each block from its kalloc type view (`site.UPBlock_*` at
`0xfffffff006e0a2c0` + `0x40 * k`) and keeps it in the pipe object. The
register ranges come from the constant offsets each block's methods pass
to the stream helpers (read `0xfffffff005c6752c`, write
`0xfffffff005c6755c`, bulk write `0xfffffff005c6758c(stream, reg, words,
count, 1, 1)`):

| Block | Pipe object | disp0 + | iBoot's state (phone, `regread`) |
| --- | --- | --- | --- |
| Dither_v3 | `+0x1bd8` | `0x4c000` | `0x4c004` = 0 |
| GenPipe_v2 x2 | `+0x1b90`, `+0x1b98` | `0x50000`, `0x58000` | K3a, K3e |
| Blend_v1 | `+0x1ba0` | `0x60000` | K3e |
| ColorManager_v1 | `+0x1ba8` | `0x64000`, 3D LUT RAM `0x68000` | control `0x64004` = **`0x1`** |
| AAP_v8 | `+0x1bb8` | `0x70000`, `0x72000` | off (`0x70004` = 0) |
| DPB_v3 | `+0x1bc0` | `0x74000` | off (`0x74004` = 0) |
| WPC_v4 | `+0x1bc8` | `0x78000`, 2D gains `0x7a000` | control `0x78004` = `0xb` |
| PRC_v2 | `+0x1bd0` | `0x7c000`, `0x7e000` | off (`0x7c004` = 0) |

ABG_v4 (`+0x1bb0`), VFTG (`+0x1be0`), CDFD, DSC, SPLR, SPLC, BICS and
SPUC are not colour stages.

**ColorManager** (`UPBlock_ColorManager_v1`, vtable
`0xfffffff006e00728`, code `0xfffffff005c877fc`-`0xfffffff005c890e8`). Its
swap programming (`0xfffffff005c8804c`) writes the control word
`0x64004` and then each enabled stage. Register order matches the order
the stages run in:

| Bit of `0x64004` | Stage | Registers |
| --- | --- | --- |
| 0 | the block (0: bypassed) | |
| 3 | matrix A | `0x64008` 3 pre-offsets (1.0 = 2^24), `0x64014` 3x3 (1.0 = `0x1000`), `0x64038` 3 post-offsets |
| 4 | degamma | `0x6404c` + `0x284 * c`: 161 entries per channel c, out 1.0 = 2^30 |
| 5 | 3D LUT | `0x64044` = 1, then `0x1e7b` words into `0x68000` |
| 6 | matrix B | `0x647d8` 3 pre-offsets (1.0 = 2^30), `0x647e4` 3x3 (1.0 = `0x1000`, signed), `0x64808` 3 post-offsets |
| (always, with bit 0) | engamma | `0x64814` + `0x380 * c`: 224 entries per channel, out 1.0 = `0x4000`; end points `0x65294` + 4c |

- **The control word** (`0xfffffff005c87f1c`) depends on the pipe's
  colour mode (pipe vtable `+0x928`). Mode 0, the normal one, gives
  **`0x31`** (`0x71` while a matrix handler is active, `0x9` or `0x1` in
  a special case). Mode 1 gives `0x30` or `0x31`, mode 2 gives `0x31` or
  `0x21`.
- **Matrices** are built in floats, then converted by
  `0xfffffff005cbae24`. The format word is `frac_bits << 16 | int_bits`:
  the coefficients use `0xc0004` (1.0 = `0x1000`), the offsets `0x180002`
  (A) or `0x1e0002` (B). Negative values are written as 32-bit two's
  complement.
- **LUTs** are built by `0xfffffff005ccd4d4` from a transfer function and
  a segment table. Each segment table lists (first index, input) pairs,
  with input 1.0 = 2^20. The builder (`0xfffffff005ccd10c`) interpolates
  the input for each entry, evaluates the function, and stores
  `f(x) * max + 0.5`, clamped to `bits`. The functions sit in a table at
  `0xfffffff006e06840`. Emulated under Unicorn (`tools/re`, ten
  functions):
  - 0 = sRGB encode, 1 = sRGB decode (both extended past 1.0);
  - 2 = identity, 8 = gamma 2.2, 9 = gamma 2.4;
  - 3/4 and 7 = other curves, 5/6 = PQ.
- **The degamma** is function 1 over 161 entries (segments `0 -> 0`,
  `0x80 -> 1.0`, `0x9f -> 32.0`, `0xa0 -> 64.0`; max `0x40000000`, 31
  bits). Entries 0-128 cover 0..1 in steps of 1/128. Entries 129-160
  saturate at `0x7fffffff`. iOS loads it once (`0xfffffff005c882f8`).
- **The engamma** is function 0 over 224 entries plus an end point, on a
  floating-point-like grid: 64 steps of 2^-11 up to 1/32, then 32 steps
  per octave up to 1.0. iOS does not compute it: `read_engamma`
  (`0xfffffff005c87d18`) reads iBoot's table back at boot and keeps it.
  In one mode (`0xfffffff005c87fb8`) it writes `0x4000 - v`.
- **The 3D LUT** (`0xfffffff005c882f8`) is 17^3 points of 4 x 16 bits.
  Each grid point goes through a float 3x4 matrix (`0xfffffff005c88a98`),
  then is looked up in one of the kext's static per-panel tables. The
  table is picked by `color-accuracy-index`, through a list at
  `0xfffffff006e009f8`. So in mode `0x31` the chain is sRGB decode ->
  gamut map with panel correction -> sRGB encode.

**WPC** (`UPBlock_WPC_v4`, code from `0xfffffff005c81c14`): the panel
calibration after the ColorManager. Control `0x78004`:
- bit 0: the block;
- bit 1: a 3x3 matrix, `0x78214` 3 pre-offsets, `0x78220` 9 coefficients
  (1.0 = `0x1000`), `0x78244` 3 post-offsets;
- bit 2: temperature compensation, `0x78250` and `0x78260`;
- bit 3: 2D uniformity, grids at `0x78334` and 18 x 18 gains at
  `0x7a000`, `0x7a510`, `0x7aa20`.

Two single-channel LUTs are always used with bit 0:
- a degamma at `0x78010`: 128 entries plus an end point at `0x78210`,
  1.0 = `0x40000`;
- an engamma at `0x78450`: 224 entries plus an end point at `0x787d0`,
  1.0 = `0x3fff`.

`read_gamma` (`0xfffffff005c81d64`) reads both back from iBoot, like the
ColorManager's engamma. Read on the phone:
- the degamma is the sRGB decode (1/128 -> 159, 0.5 -> 56139 = 0.2142),
  with an end point of 262289 (1.0006);
- the engamma is the same sRGB encode as the ColorManager's;
- the matrix is `0xf7e 0x8 0x7a / 0x26 0x1016 -0x3c / 0x2 0x11 0xfed`:
  close to identity, a white-point correction, not a gamut map;
- the offsets are 0, and 2D uniformity is on.

So **the WPC expects sRGB-encoded input** and returns sRGB-encoded output
for the panel.

**Where the panel calibration comes from:**
- iBoot's WPC state: the gamma tables, the white-point matrix and the
  uniformity gains. iOS keeps it.
- The ADT property `primary-calibration-matrix` is the string
  `syscfg/DPCl` in the IPSW's device tree. iBoot fills it from the
  phone's syscfg, and `MatrixHandler` uses it.
- `gamma-calibration-lut` belongs to the PRC (`0x7c000`, off under iBoot).
- `color-accuracy-index` picks the ColorManager's 3D LUT table.

**What iBoot leaves.** ColorManager control `0x1`. The engamma table is
loaded with iOS's sRGB encode: it matches function 0 at the grid points
within 1 LSB (`0x64818` = 103 = 12.92 x 2^-11 x 0x4000, end point
`0x3fff`). The degamma LUTs are 0 and their bit is clear.

So every sRGB pixel is encoded a second time before the WPC decodes it
once: 0.5 arrives as 0.735, and the showcase's background (8, 8, 13) out
of 255, read back from the scanout buffer, as about 49/255. That gives
grey blacks and pale colours. iBoot's own boot screen (white on black)
does not show it.

**On the panel** (2026-11-24, `gles-test showcase`, each state held and
judged by eye):

| Control `0x64004` | Seen |
| --- | --- |
| `0x51`, matrix B set to swap red and blue | colours clearly wrong: the block is in the visible path and direct writes take effect |
| `0x1` (iBoot's) | grey background, pale colours |
| `0x11` and `0x51`, with iOS's sRGB decode in the degamma LUTs | about the same as `0x1` |
| **`0`** (block bypassed) | **background black, colours full** |

So the double encode is real, but the degamma stage as loaded here
(three 161-entry LUTs at `0x6404c`, 1.0 = 2^30, read back correctly)
does not take effect. Something more is needed, perhaps `0x64044` or
`0x64048`, or the 3D LUT path, which iOS always runs with it (`0x31`).
Until that is known, the ColorManager stays bypassed. iOS itself writes
values with bit 0 clear (`0x30`, mode 1).

**Patch 0042** (`h10p_drv.colour_bypass`, default on):
- At probe, write `0` to `0x64004` when it holds iBoot's `0x1`, so the
  WPC gets the buffer's values.
- The register is double-buffered like the layers: on the phone, a
  write read back as the old value until the next swap commit. The
  first commit after probe takes it.
- Parking (shutdown, kexec) restores `0x1`, so the next kernel adopts
  iBoot's state. A kernel that finds `0` (an earlier kernel that did not
  park) treats `0x1` as iBoot's value.

**What is lost:** with the block bypassed, sRGB values go straight to the
WPC and the panel, so colours appear in the panel's native (P3-class)
gamut, slightly more saturated than on an sRGB display. iOS maps them
through the 3D LUT. Doing the same needs a working degamma (below), and
then matrix B (sRGB -> P3, `3369 727 0 / 136 3960 0 / 70 297 3729` at
`0x647e4`) or the 3D LUT.

**PRC is not a colour stage** (checked from the kext while looking for
the cause). `UPBlock_PRC_v2` (code from `0xfffffff005c713dc`):
- Control `0x7c004`; a 64-word default table at `0x7c010` (from
  `0xfffffff004f81970`); four 384-word tables at `0x7e000`, `0x7e618`,
  `0x7ec48`, `0x7f248`, each with 6 words after it; `0xc3` and `0x21`
  words at `0x7fa60` and `0x7fb6c`.
- The data is a versioned blob (version 2, `set_LUTs`/`get_LUTs`) taken
  from the panel's EDT dictionary under the key `gamma-calibration-lut`.
- The same code reads `first-frame-response-threshold` and
  `FFR_table_index`, and logs "Disabling overdrive (missing EDT data)".

So PRC is the OLED's overdrive (first-frame response): it changes pixel
transitions, not static colours. Under iBoot it is off.

**Open:**
- Why the degamma LUTs do not take effect, which iOS colour management
  (P3 mapping) needs.
- The 3D LUT: the static tables, which index this panel has, and the
  matrix chain `0xfffffff005c88e10` composes.
- `DPCl` from the live ADT.
- The same patch for the Android kernel. (Done 2026-11-25: Android 0007
  carries 0042 and 0045, and the colours were seen right on the panel
  under Android the same day, `kernel/android-patches/README.md`. The
  three items above are still open on 2026-12-07.)

## K4: what Mesa's driver needs

### Steps

This table was added on 2026-12-07. The steps without a letter have no
section in this file; the patch table in `kernel/phase1-patches/README.md`
and the file named in the row describe them.

| | What | Status |
| --- | --- | --- |
| K4a | Compute jobs from userspace (patches 0032-0033) | **runs on the phone** (2026-11-23): all 86 test kernels match |
| K4b | The MMU's page-table caches invalidated before a job (0034) | **runs on the phone** (2026-11-23): the 86 kernels through Mesa |
| K4c | Render jobs that load the target (0035) | **runs on the phone** (2026-11-23) |
| K4d-K4f | Depth buffer, stencil plane, 16-bit depth (0036-0038) | **runs on the phone** (2026-11-23) |
| K4g, K4h, K4l | Targets: twiddled textures and RGBA8, the 16-bit formats, one byte (0039, 0040, 0049) | **runs on the phone** (2026-11-23 to 2026-11-25) |
| K4i | Scissor and depth-bias tables (0041) | **runs on the phone** (2026-11-24) |
| K4j | Targets up to 4096x4096, depth tiles in the twiddle order (0044, 0046) | **runs on the phone** (2026-11-24) |
| K4k | The firmware restarted after a hung job, a 5 s timeout (0047, 0048) | **runs on the phone** (2026-11-24) |
| | The same sources as the standalone module `powervr-t8015` (0050); the first job without the screen (0051) | **runs on the phone** under Android (2026-11-25, `docs/ANDROID-GPU.md` stage 2) |
| | Performance states from m1n1's table, the clock scaled with the load by devfreq (0052, 0054, 0055) | **runs on the phone** (2026-11-26, `docs/ANDROID-GPU.md` stage 3) |
| | Occlusion query results (0056); client tile programs, several targets, 2 and 4 samples (0057); the tiler's sample positions (0059) | **runs on the phone** (2026-11-28, `docs/MESA-G10.md` "OpenGL ES 3.0: what is missing") |
| | The GPU as a thermal cooling device (0058) | **runs on the phone** (2026-11-28, `docs/POWER.md` "Thermal protection") |
| K4m | Unloading and reloading the module (0060) | **runs on the phone** (2026-11-28) |
| K4n | Hangs found sooner (0061, 0063); a context that hung refused (0053, repaired in 0061); no Fender access at removal after a power-down (0062) | fault detection **runs on the phone** (2026-11-28); the refusal and 0062 are in the build but not checked |
| | The GPU powered down when idle (0070, 0071) | **runs on the phone** (2026-11-28, `docs/POWER.md` "GPU idle power") |

### K4a: compute jobs from userspace (2026-11-23)

Stage 2 of `docs/MESA-G10.md`: compiled kernels run through the driver
instead of the lab. Everything comes from the lab's proven compute job
(`gpu-lab.py job_dispatch` / `job_xdtest`, 85 of 86 g10test kernels on the
GPU), except the microsequence's tail, which follows iOS's encoder (below).

- **What the client supplies** (as for renders, K2c-3): the CDM control
  stream (launch words, `0xc0000160`, the terminate `0x80000000`), the
  state programs and kernels in its USC code heap, the uniform data, the
  buffers. **What the kernel keeps:** the firmware's compute command on
  work ring 2 (queue, type-3 command, the microsequence: stamp, op 41 CDM
  start, wait for compute done `0x101`, stamp, op 42 CDM end, op 0x18 end
  of program, completion record). The command needs no GPU pages of the
  kernel's.
- **Job format:** `SUBMIT_JOBS`, type `DRM_PVR_JOB_TYPE_COMPUTE`, command
  stream `struct pvr_apple_compute` (32 bytes, `pvr_apple.h`): magic
  `XDC1`, the VM, the stream's GPU address. Synchronous without a context,
  queued on a compute context (`CREATE_CONTEXT` type compute) with sync
  operations otherwise, on the scheduler renders use (one job at a time).
- **Work ring 2** gets 256 entries (8 KiB at heap `0x98000`) as rings 0
  and 1, because the firmware wraps every work ring at 256 (Orchard); the
  init layout gave it one 4 KiB page, enough only for the lab's single
  command. The compute command lives at heap `0x9a000-0xaa200`, free
  firmware-mapped heap between the tiler's and the 3D command's areas.
  Run k uses ring slot k mod 256 and scheduling entry k mod 128 (bits 8-14
  of the completion value), as the tiler's frames do.
- **The state data heap:** a state program's indirect uniform load names a
  32-bit word offset from `0x17_0000_0000` (GPU.md session 13). The A11
  has no PDS, so powervr's PDS code/data heap moves there (4 GiB): a client
  puts its uniform block in it and loads it as the lab did.
- **Host-tested** (`tools/gfx-layout-test`): the compute command at the
  lab's placement is word for word `gpu-lab.py golden --job dispatch`;
  runs 1-299 change only the per-run words and wrap; the init layout with
  ring 2 moved is identical to the lab's (which moved it too).
- **`pvr-compute`** (`tools/regread/pvr-compute.c`, in the payload) runs a
  bundle of kernels, each with its own buffers in one VM (state program,
  uniform block, stream, buffers at client addresses, laid out as the
  lab's xdtest job), synchronously or all queued on a compute context.
  `scripts/host/pvr-xdtests.py [--queue]` builds the bundle from
  `g10test.py`'s kernels (x-droid's compiler), serves it over the USB
  network, runs it and compares each output with the emulator's.
- **Open:** scratch memory for spilling (the compute command does not set
  it up; no test kernel spills since `0017`), whether the CDM reads past
  the terminate (the lab mapped the rest of the stream's 2 MiB; clients
  keep mapped memory after the stream), jobs longer than the 1 s
  completion timeout. (On 2026-12-07: the timeout is 5 s and a parameter,
  `apple_job_timeout_ms`, since patch 0048, K4k; a job longer than that
  still fails. Scratch memory is still not set up, for compute or render
  jobs; Mesa's compiler avoids spilling instead, `docs/MESA-G10.md`
  "Skia's GMs". The terminate question is still open.)

**Running K4a:** the kernel with patches through 0033, booted with
`powervr.apple_enable=1 powervr.apple_selftest=1 cma=160M nr_cpus=1`, then
on the Mac:

```
scripts/host/pvr-xdtests.py           # one job per kernel
scripts/host/pvr-xdtests.py --queue   # all queued on a compute context
```

Expected: every kernel `MATCHES THE EMULATOR`, and `pvr-test`, `pvr-cube`
and `pvr-cube queue` still pass.

**K4a on the phone (2026-11-23, patches 0001-0033, Mac-built kernel, the
DFU boot then kexec):**

- **The first compute job through the driver ran at once** (t_fma, 219 us),
  **the second never started.** The timeout dump showed why it was not a
  mapping or shader problem: no stamp at all (not even the program's
  first), ring 2's index at 2 (the firmware had taken the entry), no MMU
  fault, nothing in flight. The lab had always ended the program with op
  43 and restarted the firmware before each kernel, so it never ran two
  compute commands on one boot. iOS's encoder ends it with **op 42** (CDM
  end, 0x2c bytes: op 41's launch records, `+0x10` word, `cmd+0x10`, zero
  word, `+0x34` and kill flag again, the stamp address and value at
  `+0x1c/+0x20`, the address after the op at `+0x24`) and **op 0x18**, the
  same start/end/end-of-program shape the tiler's command already uses.
  With that tail (lab and C alike, host test identical) every later
  command runs: op 43 retires the command but leaves the compute channel
  taken.
- **All 86 g10test kernels match the emulator through the driver**, one
  synchronous job each (`== 86 match, 0 do not (run, through the
  driver)`), and again all queued at once on a compute context, the last
  signalling a syncobj: signalled after 16.8 ms for the 86 jobs.
- spill160 matches too: since `0017` it does not spill (no scratch
  accesses in its code). Its zero output in the lab session that morning
  has another, lab-side cause, not looked into.
- After 170+ compute jobs, `pvr-test` (now also checking render and compute
  contexts and the state data heap), `pvr-cube` and `pvr-cube queue` pass on
  the same boot: compute and render jobs share the firmware and the
  scheduler.
- The phone's busybox `wget --post-file` sends an empty body, so
  `pvr-xdtests.py` reads the results back through the console (base64,
  about 20 s for 155 KB).

### K4b: page-table caches (2026-11-23)

Mesa's gallium driver (`docs/MESA-G10.md`) maps buffers between jobs, which
no earlier test did (`pvr-compute` and `pvr-cube` map everything before the
first job). Through it, only the first kernel worked:

- the second job's state program faulted (MMU fault at its fresh page,
  `0x11_ffff_0000`, whose page-table entry shares a line with the entries
  the first job had walked), or, when a freed address was mapped again to
  a new page, the job ran the old page's code with the old uniforms (no
  output);
- the page-table pages are written through write-combined mappings and
  synced for the device (`pvr_mmu_backing_page_sync()`), and the kernel
  invalidated with `0x7ff` -> `0x18030` before every job: exactly what the
  firmware's `0x16288` does, so that write is a cache flush, not an MMU
  page-table invalidation;
- the firmware's per-context invalidation (`0x19cd4`, GPU.md "MMU
  generations") writes `level | context << 3` to GPU `0x17020` and waits
  for the bits to clear; a full one is level mask `4` (PC).

**Patch 0034:** after the `0x7ff` flush, the kernel invalidates all 32
contexts with `4 | k << 3` (they all hold the client's root). With it all
86 kernels match through Mesa, and the UAPI runs, `pvr-test` and
`pvr-cube` still pass; 86 queued jobs take 18.3 ms instead of 16.8.

### K4c: render jobs that load the target (2026-11-23)

A GL frame can take more than one render pass (a readback, a texture
the pass samples being rewritten), and each pass cleared its tiles: the
earlier passes' pixels were lost. iOS's user-space capture of a Metal
load action (`v-load64`, from `ios-capture-set.sh`) against its clear
(`v-c64`): the render records differ only in the background program
pointer (`0x74044` instead of `0x74084`), and the two background state
programs load the same data (8 words of image descriptor `1fe3050a 7e0
50000000 201`, no address in it; 3 words: a pointer to `{0, 10020300}`),
then launch different pixel shaders (USC `0xdc0` and `0xe40`). The load
shader's page was not captured, and the driver's precompiled `bgo_uber`
(`ds.g10p`) is a 176 KiB table-driven program, so the kernel brings its
own: `kernel/gfx/shaders/bgload.frag` compiled by x-droid's compiler,
reading the target's pixel at the tile position (sr80/81, as Apple's
background code reads it) with a device load (Apple's background code
loads memory too) and storing it to the tile. Its two pixel waits are
left out (Apple's background programs have none).

**Patch 0035:** `PVR_APPLE_RENDER_LOAD` in the render command's flags
(the former reserved word; xrgb8888 only). The kernel's load state
program at USC `0x140` loads the clear's descriptor and state, then the
target's address and pitch into u4-u6 (`0x03 | 4 << 9`, 4 words), and
starts the shader at `0x2000`; the background register points at it.
Written only for load frames, so the default job keeps the golden layout
(`tools/gfx-layout-test`: identical). Through Mesa (`gles-test suite`):
a frame drawn as two passes, a readback between them, equals the
one-pass reference; the trace shows the first pass cleared, the second
loading. Depth still starts at 1.0 in each pass (no depth load/store
yet). (Since: depth is loaded and stored from K4d on, the same day. The
load, here for xrgb8888 only, covers RGBA8 and twiddled targets since
K4g, the 16-bit formats since K4h and one-byte targets since K4l.)

**Tiles reach past the image** (found with `gles-test demo` on the
panel): background programs run for every pixel of whole 32x32 tiles,
so at 1125x2436 (77 rows of tiles = 2464 rows) the first load shader
read about 28 rows past the target's end, unmapped memory: the GPU
faulted in the background program and the next job never completed
(the client render wedged; the demo then flipped two stale buffers: a
frozen frame, a flickering background). 64x64 and 360x780 had passed (no
overrun, or one inside the buffer's page rounding). The shader now
clamps the pixel to the last column and row (u7 = `(w - 1) | (h - 1) <<
16`); `gles-test load-check 6 1125 2436` (alternating buffers, a clear
pass then a loading pass each frame) is right in every frame.

### K4d: render jobs with a depth buffer (2026-11-23)

Until now the depth test ran in tile memory only: each pass started at
depth 1.0 and its depth was lost at the end. iOS keeps depth in a
Depth32Float texture with load/store actions; user-space captures of
those passes (`tools/ios-capture` gains `--depth d32|d16|d32s8`,
`--depth-load`, `--depth-dontcare`, `--depth-clear Z`; captures `d-*`:
clear, store, load, load+store, load without store, a clear of 0.7,
64x64 to 1125x2436) put the depth words in the render command record
(post-commit page, record offsets = page - 0x18):

| Page offset | Meaning | Values |
| --- | --- | --- |
| `0x2e0` | ISP_ZLSCTL | 0 without depth; `0x22000` cleared, not stored; `0xa2000` stored; `0xaa000` loaded and stored; `0x2a000` loaded, not stored; D16 `\| 0x05000000` |
| `0x2f8` | ISP_ZLS_PIXELS | `(w-1) \| (h-1) << 15` (`0x4c18464` at 1125x2436) |
| `0x300`, `0x328`, `0x5b0` | depth buffer | the same address (load and store bases) |
| `0x4b0` | ISP_BGOBJDEPTH | the clear depth (float; D16 as an integer, `0x7fff` for 0.5) |
| `0x3a8` | ISP_CTL | `0x4000`; D16 sets bit 18 |
| `0x4bc`, `0x4c0` | ? | `0x100` (load and store), `0x01000000` (any load): not used yet |

The firmware's 3D block B carries `0x15320` (ISP_ZLS_PIXELS), `0x15318`
(ISP_ZLSCTL) and `0x15328..0x15340` (depth and stencil load/store bases)
in Asahi's M1 order; block A carries ISP_BGOBJDEPTH (`0x15300`).

**Patch 0036** writes them for jobs with a depth buffer (the render
command's 80-byte form). The first full-screen run hung: with these
registers the store does not use iOS's layout (2x2 groups of tiles, row
by row: `0xaf8000` bytes at 1125x2436, the size Mesa first allocated)
but 32x32 tiles in Morton order with the y bit first, over a power of two
square. Measured with a padded, marked buffer: 1125 x 2436 words written,
the last in tile 6234 = the Morton index of the last tile (35, 76). The
buffer now reaches that index (25.5 MB at full screen); the register that
gives iOS's denser layout is not known yet. (Answered in K4e: there is no
such register, iOS maps the same layout sparsely, and Mesa does so too.
K4j corrects the order: it is the texture twiddle, which equals the
Morton square only on squares and on the panel's portrait size.) Through
Mesa: a depth-tested frame split into two passes equals the one-pass
reference, a clear to 0.0 makes `GL_LESS` draw nothing, and full-size
depth frames (1125x2436, 360x780, 500x333) complete.

### K4e: iOS's depth layouts, stencil (2026-11-23)

A second iOS round (captures `p-*`, `s-*`; the capture tool gains
`--depth-pattern SCALE`, `--stencil-half`, `--stencil-test`):

- **iOS's depth layout, pixel by pixel**: a full-screen draw writing
  every pixel's index as its depth (2^-24 per index for Depth32Float,
  1/65535 for Depth16Unorm) maps each memory word to its pixel. Depth is
  stored in 16 KiB pages, row by row (pitch = the width in pages), Morton
  order with the y bit first inside a page: 64x64 pixels for 32-bit, 64x128
  for 16-bit (at 160x64, tile x 4 lands in block 8, where a single Morton
  square would put it at 32). This is Asahi's "GPU" tiling on M1, against
  its "twiddled" one (a Morton square), which is what the kernel's store
  writes.
- **What does not select iOS's layout** (each measured with the marked
  buffer at 360x780: the store still ended at the Morton square's
  `0x1ca1c0`, not the pages' `0x138000`): ISP_CTL `0x4000` (iOS's; register
  read back), ZLSCTL bits 0, 1, 5 and 1 \| 5 (M1's tiling bits), the depth
  address in `0x15310` (read back). The registers ISP_ZLS_PIXELS, ISP_ZLSCTL
  and the bases read back as written.
- **There is no switch: iOS maps its depth sparsely.** Running iOS
  16.1.1's S copier (`0xfffffff006b642d0`, the record's block from page
  `0x1f8`) by hand: descriptor `+0x5c0/+0x5c8` <- page `0x2e0/0x2e8`,
  `+0x5d0/+0x5d8` <- `0x2f0/0x2f8`, `+0x5e0` <- `0x300`, `+0x5e8` <-
  `0x328`, `+0x5f8` <- `0x350`, `+0x600` <- `0x378`, the rest of the depth
  fields from words that are zero in every capture. Its 3D builder
  (`0xfffffff006ba0384`; a second one at `0xfffffff006ba0600`) writes
  block B `0x15320` <- `+0x5d8`, `0x15310` <- `+0x438` & ~0xf, `0x15318` <-
  `+0x5c0`, `0x15328/0x15330` <- `+0x5e0/+0x5e8` (both the depth buffer),
  `0x15338/0x15340` <- `+0x5f8/+0x600` (both the stencil plane): iOS's
  depth registers are the kernel's, so its hardware writes the same Morton
  layout. The difference is the memory behind it: iOS's next allocation
  after a full-screen depth texture is 33.8 MB on (room for the 25.5 MB
  Morton span), while the texture's memory is 11.5 MB; a 16 KiB GPU page
  of the Morton layout is one 2x2 group of tiles (a 64x64-pixel "page" of
  the decode), the page's index the group's Morton index; iOS backs only
  the groups the image touches and keeps them in row order. Mesa now does
  the same (`0035`).
- **Stencil (Depth32Float_Stencil8)**: ISP_ZLSCTL adds stencil load
  `0x4000` and store `0x40000` (`0xe2000` stored, `0xee000` loaded and
  stored, `0x2e000` loaded only) with `0xc0000000` in the upper word; the
  stencil plane follows the depth plane at the next 16 KiB, one byte per
  pixel (32x32-byte tiles); ISP_BGOBJVALS = `0x300` \| the clear value.
  The stencil test (full-memory capture of a stencil-tested draw): the ISP
  chunk `0000001f 000c0000 00020f5a 04aeffff 00020f5a 04aeffff` = Rogue's
  ISPB exactly (compare 25-27, stencil-fail / depth-fail / pass ops at
  22/19/16 in Rogue's enum, read and write masks), the reference in ISPA's
  low byte, ISPCTL's two-sided bit 19 with it.
- **D16**: ISP_ZLSCTL `| 0x05000000`, ISP_CTL bit 18, the clear as an
  integer; used since patch 0038 (K4f).

**Patch 0037** adds the stencil plane to the render job. With the
kernel's store (Morton tiles) the plane takes one byte per pixel in the
depth plane's tile order, measured at 1125x2436: 2740500 bytes, inside a
quarter of the depth plane.

### K4f: 16-bit depth (2026-11-23)

**Patch 0038** adds `PVR_APPLE_RENDER_DEPTH_16`: the depth buffer holds
16-bit unorm depth (no stencil plane; `depth_clear` the integer clear,
up to `0xffff`). The registers are iOS's Depth16Unorm ones (K4e):
ISP_ZLSCTL `| 0x05000000`, ISP_CTL `0x44000`, ISP_BGOBJDEPTH the integer.
Measured with Mesa's marked buffer (`XD_DEPTH_PAD=2`, the demo at
1125x2436 into a `GL_DEPTH_COMPONENT16` renderbuffer): the store wrote
1370250 words (5481000 bytes, 2 per pixel, half the 32-bit store), the
last at `0xc2d04c` inside half the 32-bit size (`0xc2d800`). The values
run from `0xe36a` to `0xffff` (unorm, cleared to 1.0). The tiles keep the
32-bit layout's Morton order at 2 KiB each, so a 16 KiB page holds a 2x4
group (64x128 pixels, iOS's 16-bit page in the K4e decode), and the
pages written were exactly the set that predicts (none outside it, none
missed). Mesa maps only those pages (`0036`): 5.9 MB at full screen,
against 11.5 MB for 32-bit depth.

### K4g: render jobs into twiddled textures (2026-11-23)

GL draws into textures (framebuffer objects, `glCopyTexImage`'s path,
compositors), and Mesa's driver keeps sampled textures twiddled
(`docs/MESA-G10.md` "Textures"). iOS's end-of-tile store, read offline
(`PBEStateEncoderGen4<G10>`, `TextureGen2::pbeState`):
- **PBE word 0** has the texture image state's fields where they overlap:
  dimension (bits 0-2), twiddled (3), channels and type (5-14); then the
  swizzle, 2 bits per component from bit 15 (BGRA8 `0xc6` = R, G, B, A
  from channels 2, 1, 0, 3); width - 1 (bit 23) and height - 1 (bit 37).
- **PBE word 1** holds the address >> 4, then at bit 44 the row pitch /
  16 - 1 (linear) or the layer count - 1 (twiddled).
- **No level field.** iOS points the PBE at a level's address and gives
  it the level's own size; the hardware pads that size to powers of two.
  The texture unit does the same inside a level, while the level offsets
  pad level 0 and halve it. A 5x17 chain's levels 1 and 2 sample right
  only that way.

**Patch 0039** adds `PVR_APPLE_RENDER_TWIDDLED`: the target is a twiddled
level (`stride_px` 0, sized as 4 bytes x its powers of two), with PBE
layout `0x0a` and no pitch. It also adds format 2 (RGBA8: the XRGB8888
words with the swizzle 0, 1, 2, 3). Both 8-bit formats may load. The
load shader (`kernel/gfx/shaders/bgload.frag`) gains a mode word in u8:
- twiddled: the twiddle index from bit spreading, no loops;
- the byte order.

Its 684 bytes still go in at USC `0x2000`, the two pixel waits left out
as before. The golden layout is unchanged (`tools/gfx-layout-test`).
Through Mesa, `gles-test tex` draws a gradient into each of these:
- RGBA8 37x23;
- 64x64 levels 1 and 2;
- BGRA8 24x40;
- face +Y of a cube;
- each split in two passes, so the second loads.

Each is read back and also sampled into the window, matching within
1/255. The EGL pbuffer itself is a twiddled texture now, and the GL suite
on it is all identical.

### K4h: render jobs into 16-bit formats (2026-11-24)

GLES 2's 565, 4444 and 5551 are renderable, and st/mesa makes those
textures render targets.
- **iOS's compiler** writes halves for these attachments: an F16 tile
  store, `89 00 .. f0 ff`, with `70 ff` for 565. That was checked by
  compiling one fragment shader per pixel format with `g10-compile.py`.
- **iOS's passes** were captured at 64x64 for B5G6R5, ABGR4, A1BGR5,
  BGR5A1 and RGBA8 (`g-*`, `capture.m --fmt`). They differ only in the
  end-of-tile block:
  - the PBE word (565 `0x6e`, otherwise `0x8e`);
  - the background state (565 `0x0c020e00`, otherwise `0x10020e00`);
  - the background descriptor;
  - the end-of-tile descriptor, which is a texture image state there
    (width - 1 at bit 27, height - 1 at bit 41, 3-bit swizzles: 565
    (B,G,R,1)), read with PBE selector 2.

  The render record, the stream and the state programs are identical
  across formats.
- **On our job neither layout works.** With iOS's words, 4444 and 5551
  store zeros. The image-state descriptor hangs the job, with or without
  iOS's isp_ctl, `0x15048` and `0x11f70`.
- **Our PBE, measured.** Runtime overrides of the descriptor and the
  selector (removed again) made the store a probe. The PBE copies tile
  bytes and converts nothing. For a two-byte format, byte 0 is tile byte
  selector + R's select and byte 1 is selector + G's. Drawing halves into
  an RGBA8 target with the plain descriptor read back `00 34 00 38`, the
  raw halves.

**Patch 0040** therefore keeps the 8-bit tile for formats 3-6 (b5g6r5,
a4b4g4r4, a1b5g5r5, b5g5r5a1):
- The client's shader packs the pixel into the tile's first two bytes
  (Mesa `0039`).
- The PBE copies them, with R5G6B5's two-byte size and selects 0, 1.
- Targets are 2 bytes per pixel, linear (pitch a multiple of 16 bytes) or
  twiddled.
- The load shader is generic: per-component shifts and widths, 16- or
  32-bit pixels, the colour written from halves. For these formats it puts
  the two bytes back.

The shader needs 34 register halves, so it launches with 3 chunks; with 2,
every loading pass hung the GPU (found by bisecting `gles-test tex` down
to its first loading pass).

### K4i: scissor and depth-bias tables (2026-11-24)

The PPP reads a draw's scissor rectangle and depth bias from two tables,
ISP_SCISSOR_BASE `0x15108` and ISP_DBIAS_BASE `0x15100` (the TA program
writes both; until now they pointed at the driver's zeroed pages). A
draw's ISPDBSC word picks its entries (`dbindex << 16 | scindex`, Rogue's
`STATE_ISPDBSC`), and ISPCTL's scenable (bit 16) and dbenable (bit 17)
turn them on. A scissor entry is Rogue's two IPF scissor words,
`xmin << 16 | xmax` and `ymin << 16 | ymax`, with the maxima exclusive as
Mesa's PowerVR driver writes them; measured on the phone, the edges land
exactly.

**Patch 0041** grows the render command to 96 bytes: `scissor_va` and
`dbias_va`, used with `PVR_APPLE_RENDER_SCISSOR` (bit 7) and
`PVR_APPLE_RENDER_DEPTH_BIAS` (bit 8). Each is a table of
`PVR_APPLE_RENDER_TABLE_SIZE` (8 KiB) in the client's memory, 16-byte
aligned. 64- and 80-byte commands work as before. Mesa uses the scissor
table (Mesa `0040`) and the depth-bias table (Mesa `0041`).

**The depth-bias entry is Rogue's**, as Mesa's PowerVR driver writes it
and Orchard used it on the A10: three floats, 12 bytes per entry (constant
factor, slope factor, clamp). The hardware adds constant * 2^(e - 23),
with e the triangle's largest depth exponent, plus slope factor * the
depth slope. These were measured on the phone (`gles-test offset`):
- three entries in one pass land on their own draws, so the stride is 12
  bytes;
- at depth 0.75, a quad 8 steps of 2^-24 behind comes in front with -9
  units but not with -7, so one unit is 2^(e - 23) there, the float rule
  (PowerVR's pre-ERN 42307 hardware);
- the slope factor moves sloped quads and leaves flat ones alone.

This was tested by kexec only, without DFU: `gles-test scissor`, plus the
whole regression on the new kernel.

### K4j: render targets up to 4096x4096 (2026-11-24)

GL advertises 4096-pixel textures and renderbuffers, but the render job
took targets up to the panel's 1152x2464, so a landscape screen
(2436x1125) or a 2048x2048 atlas rendered nothing.

- **The tiler's areas already fit.** iOS's tiling setup (K3, "iOS's
  tiling setup, found") sizes the TPC at 128 bytes and the region headers
  at 80 bytes per tile of a macrotile, mt_x * mt_y, with mt = 4 *
  ceil(tiles / 16) per axis. At 4096x4096, mt = 32: 128 KiB and 80 KiB,
  inside the job's 128 KiB areas.
- **The other sizes have room.** TE_SCREEN, TE_MTILE1/2, `0x16038`, the
  PBE descriptor and ISP_ZLS_PIXELS all fit 4096, and the 48 MiB
  parameter heap is ample.

**Patch 0044** raises the cap to 4096x4096. Without a depth buffer every
size rendered at once. With one, the first landscape render stalled the
3D pass (the TA finished; the 3D's stamp never came, -110) with no fault
logged.

**The depth plane's tile order is the texture twiddle, not a Morton
square.** The earlier measurement (K4d: the store's last tile at the
Morton index of tile 35/76 at 1125x2436) cannot tell the two apart:
- the twiddle is Morton order, the y bit first, while both sides' powers
  of two have bits, then the longer side's remaining bits. That is
  Asahi's "twiddled" layout (square Morton blocks of the shorter side
  along the longer one), the same as our textures (K4g);
- the two agree on the panel's portrait size and on squares, where
  everything was measured and tested so far;
- on wide targets the twiddle puts x's top bit one position lower, so the
  store wrote pages Mesa had placed elsewhere and never mapped. Very tall
  thin targets (height at least four times the width) differ too.

**Patch 0046** computes the depth, 16-bit depth and stencil sizes from the
twiddle (`pvr_apple_zs_tile`). Mesa's `0047` maps exactly the 16 KiB
pages its tiles land in.

On the phone (`gles-test limits`), render targets at 1125x2436,
2436x1125, 2048x2048, 4096x1024, 1024x4096 and 4096x4096 all pass:
- each has a 16-bit depth buffer of its size and a depth-tested draw;
- each then gets a readback, which ends the pass and stores the depth,
  and a red draw at the same depth. `GL_LESS` keeps red out everywhere,
  so the stored depth came back from the right pages;
- no GPU timeouts.

### K4k: recovering from a hung job (2026-11-24)

Until now, a render or compute job that did not complete set `wedged`, and
the GPU took no more work until the next kernel. Under Android, one bad
shader or buffer in any app would freeze every client, SurfaceFlinger
included.

**The reproducer.** `XD_DEBUG_HANG=1` (Mesa `0048`) leaves a client's
depth and stencil pages unmapped. Its first depth-tested pass faults in
the MMU and the 3D pass never completes (the TA finishes; the 3D stamp
never comes, -110). The fault record (GPU.md's decoder) reads
`0x2fffff500e802e01`: valid, page invalid, unit `0x2e`, a high address in
the depth plane's range.

**What a restart takes (patch 0047, `pvr_apple_restart()`).** A kexec
already recovers from such a hang: the new kernel boots the firmware from
scratch. The restart does the same in place, under `job_lock`:
1. Log the MMU fault record while the GPU still has power. After Fender
   state 0, a register access is an SError.
2. Fender power state 0 (the hung firmware still acknowledges it).
3. RTKit shutdown: the hung firmware never answers (-62 after 1 s). RTKit
   is then re-initialized by hand, as `gfx-kf`'s restart does. The run
   bit is cleared.
4. Copy a clean firmware image into the window: a copy is kept from
   probe. Booting from the window as the run left it timed out in RTKit
   (-62): the coprocessor writes its image's data.
5. Boot, give it fresh init data, and run the boot's clear job again: its
   structures are what client frames build on (`pvr_apple_run_base_job()`).
   `next_frame` starts at 1 again.

The GPU itself needed no reset. A PMGR reset of `ps_gfx` was considered,
since GPU.md's lab reset powered the domain down. But after a restart,
other clients' 3D passes complete without one: their earlier failures had
come from the two problems below.

**Two traps on the way:**
- **Signals.** A synchronous job runs in its client's ioctl. When
  `timeout` killed the hanging client during a restart, RTKit's
  interruptible boot wait returned -ERESTARTSYS, and the GPU stayed
  wedged for everyone. The restart now runs from a worker
  (`pvr_apple_recover()`) and the caller waits uninterruptibly.
- **The guilty client keeps going.** Mesa reports the error and draws the
  next frame, which faults again. Each hang costs about 2 s (the job's
  1 s timeout plus RTKit's shutdown timeout), so a faulting client
  stalled everyone. After a hang, the client's later synchronous jobs
  fail at once with -EIO (`pvr_file.apple_hung`). A context's scheduled
  jobs are cancelled through its entity's guilty flag (`ctx->faulty`, as
  powervr's own queues do). (Since: the cancelling of a context's jobs
  never worked as written here, K4n found on 2026-11-28; patch 0061
  replaces it. The 1 s timeout became 5 s the next day, below, and since
  0061 a fault is found about 2 ms into the wait.)

**On the phone:**
- Three rounds, each with one `XD_DEBUG_HANG=1 gles-test suite`: one hang
  and one restart (about 1.1 s) each, then `-EIO` for the rest of that
  client.
- After each round, a normal `suite` and `prim` pass, and so do a `suite`
  and `builtins` running together.
- Stage 1a's four-client run (suite 4/4, tex 285/285, showcase 3000
  frames at 8.8 ms, builtins/uniforms/points 9/9) passes on the same
  kernel, then one more hang round.

**The timeout (patch 0048).** A job counted as hung after 1 s, which
dEQP-GLES2's flush_finish cases exceed on purpose (four false "hangs").
`powervr.apple_job_timeout_ms` (default 5000) now sets it, and a long
wait polls every 200-500 us after its first 2 ms.

Not covered: a firmware that crashes outright (RTKit's crash handler). The
same restart path should apply, since RTKit is re-initialized when the
firmware is crashed, but no reproducer exists yet. (Since patch 0061,
2026-11-28, a firmware crash ends the job's wait at once, K4n. Still no
reproducer on 2026-12-07, so the path has not run on the phone.)

### K4l: render jobs into one-byte targets (2026-11-25)

Skia draws its masks (blurs, shadows, clip masks, some glyphs) into A8
surfaces, GL R8 textures. The render job had no one-byte format, and Mesa
reported R8 renderable anyway (see below), so those draws went nowhere:
32 of Skia's GMs came out entirely blank.

**The descriptor's channel field, derived.** In the formats captured from
iOS, the PBE descriptor's bits 6-12 hold the texture channel code shifted
right by one:

| Format | Texture code | PBE field |
|---|---|---|
| RGBA8 | `0x28` | `0x14` |
| BGR10A2 | `0x26` | `0x13` |
| RGBA16F | `0x32` | `0x19` |
| R5G6B5 | `0x0b` | `5` |

R8's texture code is 0, so its field is 0: `0x0072002a`, otherwise the
16-bit formats' word. The 16-bit formats already measured that the PBE
copies tile bytes, converting nothing (K4h).

**Patch 0049** adds format 7, `GFX_FMT_R8`:
- The client's shader puts the byte first in the 8-bit tile: red for R8,
  alpha for A8 (Mesa's packing for the 16-bit formats handles both).
- The PBE copies one byte per pixel.
- Rows are a multiple of 16 bytes, or the target is a twiddled level.
- The load shader (`kernel/gfx/shaders/bgload.frag`) gains mode bit 3,
  8-bit pixels. It was recompiled with the current compiler: the store is
  now from r5-r6, Apple's pack sequence still left out.

It worked on the first try. `gles-test tex` draws into R8 textures, and
into RG8 ones as a two-byte copy (format 3, whose words are the same).
Each is drawn in one pass and in two, cleared and blended, then read back
and sampled. All are identical, except RG8 blended, which is within
1/255.

**Mesa (`0062`).** `is_format_supported` answered a query for sampling
and rendering with sampling alone, so st/mesa took any sampled format for
a render target, Skia's R8 among them. Now a render-target bind needs a
format the render job stores. R8 and A8 map to format 7, RG8 to format 3.

### K4m: unloading and reloading the module (2026-11-28)

**The oops.** After Android's `stop` left the module unused, `rmmod
powervr_t8015` oopsed (NULL pointer at `0x8`, `pvr_power_device_idle+0x24`).
The console log's trace shows the path: `driver_unregister` ->
`device_unbind_cleanup` -> `devres_release_all` ->
`pm_runtime_disable_action` -> `__pm_runtime_use_autosuspend` ->
`update_autosuspend` -> `rpm_idle` -> the driver's idle callback.
- `pvr_apple_fw_fini()` had just dropped the runtime PM reference the
  Apple code takes at init, so the usage count was 0.
- devm's `pm_runtime_disable_action()` turns autosuspend off before it
  disables runtime PM, and that calls `rpm_idle()`.
- powervr's idle callback asks Imagination's firmware for its power state
  (`fw_dev.fwif_sysdata->pow_state`), and that pointer is NULL on the A11.

**Patch 0060:**
- The idle callback reports an Apple GPU idle without asking a firmware.
  pvr_apple.c holds a reference while it needs the GPU, so a count of 0
  means idle.
- The firmware is stopped the same way on every path
  (`pvr_apple_fw_stop()`): Fender state 0 first, then RTKit shut down (or
  re-initialized by hand when the firmware does not answer), then the run
  bit cleared. The Fender must reach state 0 before the GFX domain goes
  off: the lab saw a domain cut with the core on wedge the Fender until the
  next reboot (GPU.md, lab session 6). Removal stops the firmware under
  `job_lock` and logs `GFX firmware stopped: Fender state 0 0, RTKit
  shutdown 0`.
- The Apple variant offers no sysfs `unbind`/`bind`. Unbinding under open
  clients would free the Apple state (devm: RTKit, window, heap, the
  scheduler) that their contexts and VMs reach when they close. rmmod
  cannot get there: every open file, mapping and exported dma-buf holds a
  module reference.

The next probe boots the firmware from a fresh window, as a kexec'd kernel
does after the shutdown hook (0020).

**On the phone (2026-11-28).** A test boot of the build with
`module_blacklist=powervr_t8015`, then the module as `pvr_rb.ko` (renamed,
see below) loaded with `apple_enable=1`. SurfaceFlinger, SystemUI and the
launcher opened the render node, and `gles-test suite` passed. Then three
cycles of: `stop` (use count 0), `rmmod pvr_rb`, `insmod pvr_rb.ko
apple_enable=1`, `gles-test suite`, `start`.
- Every rmmod returned 0 and logged `GFX firmware stopped: Fender state 0
  0, RTKit shutdown 0`, with no oops or warning.
- Every reload booted the firmware: init in 212 us, the first job's 3D in
  about 162 us.
- The devfreq cooling device came back each time.
- Every suite was identical to the reference, and Android's UI came back
  on the GPU after each `start`.
- `stop` logs short expedited RCU stalls while init kills the zygote's
  process group. They also appear in cycles where the module stays loaded,
  and the backtrace is in softirq code, not the driver.

**Building a test module on the Mac for the build machine's kernel.** The
Mac tree (`android-out-thermal`, clang 23) writes no `Module.symvers`, so
a module built against it carries no symbol CRCs, and the phone's kernel
(clang 18, stock `kernel/module/version.c`) refuses it. Its own CRCs differ
anyway: 206 of the 302 symbols powervr-t8015 imports differ. The config
differs only in toolchain symbols (`CONFIG_ARM64_LSUI`, `CC_HAS_*`,
`WARN_CONTEXT_ANALYSIS`, BTF and pahole). The one layout difference that
matters, `struct module`'s BTF fields, is patched into that tree's
`include/linux/module.h`. Checked on 2026-11-28 against the phone's
`/sys/kernel/btf/vmlinux`: all 751 kernel structs and unions that the
module's DWARF describes have the same size and member offsets. So a test
module takes the phone module's CRCs: `KBUILD_EXTRA_SYMBOLS=` a symvers
file written from the `__versions` section of
`/vendor_dlkm/lib/modules/powervr-t8015.ko` (`tools/kmod-abi/`). Then the
module's `__versions` equal the phone's (302 of 302), and so does its
`.gnu.linkonce.this_module` (size `0x500`, `init`/`exit` at
`0x130`/`0x4a0`).

### K4n: how iOS recovers, and faster hang detection (2026-11-28)

**What iOS 16.7.16 does on the A11** (kernelcache, `AGXG10P` and
`IOGPUFamily`; strings and disassembly only):
- **The firmware does not start the recovery on this GPU.**
  `AGXFirmware::processFirmwareInitiatedRecovery()` and
  `processFirmwareTACommandsRecovery()` are base-class stubs that assert
  (`0xfffffff006b756c4`, `...6f8`). The A11's firmware class,
  `AGXArmFirmwareKingfisherV4` (vtable `0xfffffff006fd0ef0`), keeps them
  at slots `0x140`/`0x148`.
- **The host detects the hang.**
  `IOGPUScheduler::progressTimerCheckInterrupt()` (`0xfffffff006b3f380`)
  compares the oldest running command's start time plus an interval (a
  scheduler field at `+0xe0`, set by the vendor kext; its value was not
  found) with the time now. When the interval has passed, the restart
  reason becomes 2.
- **The restart reasons**, as AGX's restart report names them: unknown
  lockup, timestamp timeout (locked or unlocked), firmware-detected
  lockup, firmware assert, CDM kill timeout, progress timeout, blocked by
  an IOFence. The report also names the guilty data master (TA, 3D, CL)
  with its stamp index, a "USC exception for DM", and a decoded "BIF page
  fault": requestor, sideband, level, read or write, PM protect, address.
- **The firmware is paused, not rebooted.** The function that panics with
  "Failed to stop GFX FW for GPU recovery" (`0xfffffff006b83a68`) sends
  the firmware a message whose type byte is `0x85` (bits 48-55, the field
  where the firmware's completion message has `0x42`), with a sequence
  number in the low 44 bits. It then waits in 1 ms steps for an
  acknowledgement counter to reach sequence + 1.
  `AGXArmFirmware::resumeFirmwareAfterRecovery()` (`0xfffffff006b88248`)
  first checks that the firmware is stopped ("Firmware wasn't stopped for
  recovery"). It then writes 0 to word `+0x20` and 1 to word `+0x30` of a
  shared page.
- **The guilty process is killed**, unless it has the
  `com.apple.private.graphics-restart-no-kill` entitlement
  (`IOGPUFamily`). The other command queues carry on, and the restart
  counts in "GPU Restart Count". The boot argument `panic_on_gpu_hang=1`
  turns a hang into a panic.

So the outcome x-droid has had since K4k is iOS's outcome: the guilty
client fails and the others carry on. iOS gets there with a pause and
resume, x-droid with a firmware restart (about 1.1 s, most of it RTKit
timing out on the hung firmware). The in-place pause (message `0x85`, the
acknowledgement counter, the shared page) and what iOS does to the GPU
between pause and resume are not mapped yet.

**Patch 0061: hangs found sooner, reported as iOS reports them.**
- A job's wait ends early when the GPU MMU raises a fault during the wait
  (GPU + `0x17018` bit 0, read from 2 ms on). The job fails if its stamp
  does not follow within 20 ms: -EFAULT instead of waiting out the 5 s
  timeout. A fault already pending when the wait starts is left to the
  timeout. Before this, a client that faulted froze every other client
  (SurfaceFlinger included) for 5 s plus the restart.
- A firmware crash (RTKit's crash handler ran) also ends the wait at once.
- The restart decodes the fault record with iOS's decoder fields: type
  (page invalid, AF fault, read-only, PM protected, PM out of range...),
  requesting unit, MMU context and address.
- -EFAULT counts as a hang for the client's guilt, as -ETIMEDOUT does.

**The guilty context was never refused** (0053 has not worked since it
landed). 0053 set the guilty flag through `sched_job->entity` in
`run_job`. But drm_sched clears that pointer when it takes the job off the
entity's queue (`drm_sched_entity_pop_job()`), so in `run_job` it is
always NULL, and a context that hung the GPU kept its later jobs. 0061
gives each context a reference-counted guilt flag. It serves as the
entity's guilty flag, and every job of the context holds a reference
(the context may be gone before its last job ends). `run_job` sets it, the
scheduler then cancels the context's queued jobs (-ECANCELED), and
`pvr_apple_queue_job()` refuses new ones (-EIO).

**0062.** The rmmod oops on POWER's test boot (2026-11-28, SError in
`pvr_apple_stop_action()`, Fender + `0x2048` read with the GFX domain off
after an idle power-down) is fixed there: the devm stop action runs only
while booted. (The build carries 0062 since the night of 2026-11-28. No
rmmod after an idle power-down is recorded with it, so on 2026-12-07 the
fix itself is still not checked on the phone.)

**One run for all of it: `tools/deqp/robustness-run.sh`**: the hang test,
dEQP-EGL and the multi-client stress (dEQP-GLES3 in the background while
Settings and the launcher are opened in turn; dumpsys gpu, SurfaceFlinger,
gfxinfo before and after).

**0063: a false fault under load.** On the build (2026-11-28) the stress
run (dEQP-GLES3 in the background, app launches, the GPU powering down and
back up between jobs, 147 firmware boots) logged once: "GPU MMU fault
after 3525 us", -EFAULT, a restart, then "GPU MMU: no fault (pending
0x0, status 0x1)". The dEQP client was refused its remaining 156 cases,
which all pass alone. The pending bit had come up for a few milliseconds
without a fault record. iOS's fault decoder (`0xfffffff006b92e48`)
decides on the record's valid bit (GPU + `0x17040` bit 0) alone; it then
selects the record's context in `0x17030` and reads its root from
`0x17038`. Status `0x1` is the clean state (`0x80001` with every fault
seen, GPU.md), so its bit 0 is not a fault. 0063 counts a fault only when
pending, the record's valid bit and the status's bit 19 are all set, and
fails the job only if they still are 50 ms later with the stamp missing.
A wake from the idle power-down is a cold power-up of the core (Fender
state 0, then 1), as a restart is, and restarts read a clean status
(`no fault` in the logs), so no stale record survives into the next job.
A record from before a wait still leaves that job to the timeout.

(Since: 0063 ran on the phone in the build of the night of 2026-11-28,
with kernel 0060-0063, 0070 and 0071: dEQP-GLES2, dEQP-GLES3, dEQP-EGL,
gles-test and Skia's GMs went through with no false GPU fault,
`docs/MESA-G10.md` "The build with Mesa 0115/0116 and kernel
0060-0063/0070/0071".)

**dEQP-EGL.** VK-GL-CTS's surfaceless target has no EGL platform, so every
deqp-egl launch stopped at "EGL is not supported" (`tcuPlatform.cpp:49`),
and deqp-run.sh logged one Crash per case. `tools/deqp/cts-surfaceless-egl.patch`
gives the target an `eglu::Platform`: one native display, the surfaceless
one (`EGL_MESA_platform_surfaceless` through `eglGetPlatformDisplayEXT`),
with pbuffers and no native windows or pixmaps (those cases report
NotSupported). deqp-run.sh now stops at once when dEQP fails before any
case runs ("FATAL ERROR"). The first run on the phone gave 1 Pass, 155
NotSupported (window cases) and 3633 InternalError. egluUtil's
`getDisplay()` requires the legacy or the EGL 1.5 platform capability
(`supportsLegacyGetDisplay || maySupportPlatformGetDisplay`, line 249),
and the display offered only the EXT one. It now offers all three:
`eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA)` first, and
`eglGetDisplay(EGL_DEFAULT_DISPLAY)` as the legacy path, which is Mesa's
native platform in a build without window systems. Second run on the
phone (2026-11-28): 1808 Pass, 1951 NotSupported (window-system cases:
buffer_age, partial_update, pixmap, window), 21 Fail, 9 ResourceError.
- `wide_color.pbuffer_{8888,888}_colorspace_srgb`: Mesa's surfaceless
  and device platforms dropped every sRGB config for pbuffers (their visual
  list is linear only), so an `EGL_GL_COLORSPACE_SRGB_KHR` pbuffer quietly
  got the linear config. Mesa `0116` matches a config by its linear format,
  as the Android and Wayland platforms do. Android's own EGL platform does
  not use this path.
- `create_context.*` (10), `surfaceless_context.*` (9 ResourceError),
  `render.*.rgb565_pbuffer` (8), `negative_api.create_pixmap_surface`:
  deqp-run.sh kept only the last round's log, so the cause is not in it.
  It now keeps every round's in `all.qpa`; `tools/deqp/egl-failing.txt`
  lists the 30 cases for a rerun.

The rerun with every round's log (Mesa 0116, 2026-11-28) gave 2 Pass
(wide_color), 19 Fail, 9 ResourceError:
- `create_context.*` and `surfaceless_context.*`: every OpenGL ES 1 context
  failed with EGL_BAD_ALLOC. The phone's test Mesa was built with
  `-Dgles1=disabled`, but Mesa still offers `EGL_OPENGL_ES_BIT`: st works
  out an ES 1 version whatever the build. Android's Mesa builds ES 1
  (`mesa3d_cross.mk` leaves `gles1` at its default), so the test build now
  does too (`build-mesa-phone.sh`, which reconfigures an existing build
  directory), and `gl-android.sh` pushes `libGLESv1_CM`.
- `render.*.rgb565_pbuffer`: only the 2- and 4-sample configs fail
  (image difference about 900 against 0.05). A 16-bit packed format's tile
  holds the shader's packed bytes, and the end of tile resolves by
  averaging bytes (the PBE converts nothing, K4h), which mixes the packed
  fields. ES 3.0 requires MAX_SAMPLES for RGB565 renderbuffers, so the
  sample counts cannot simply go, and the driver cannot tell an EGL config
  query from a renderbuffer query (`dri_fill_in_modes()` asks with the same
  bind). **Open.** A first fix (Mesa `0117`: multisampled packed buffers
  stored as 8-bit RGBA) was withdrawn:
  - it keyed on `xd_format_rt16()`, which also covers sRGB, 10-bit, R8/RG8
    and integer formats, so 10-bit and sRGB multisampled pbuffers turned
    into RGBA8 and failed (the trace showed `b10g10r10a2` passes as
    `r8g8b8a8_unorm`);
  - with 565 stored as RGBX8, the 565 pbuffers still came out wrong
    (color_clears too), for a reason not yet found.

  The next attempt needs phone iterations: limit the change to the four
  16-bit packed formats, then follow a 565 multisampled pbuffer's resolve
  and readback (the pass stores RGBX8 correctly in the trace; the blit or
  the readback is the suspect). Alternatively, a resolve in the end-of-tile
  program that unpacks each sample.
- `negative_api.create_pixmap_surface`: the surfaceless platform's spec
  behaviour (above), listed in `tools/deqp/egl-known-failures.txt`.

(Since: on the build of the night of 2026-11-28, with OpenGL ES 1 built
and Mesa `0116`, dEQP-EGL gave 1829 Pass, 1951 NotSupported and the 9
known failures: the eight multisampled RGB565 pbuffer cases and the pixmap
case (`docs/MESA-G10.md`). The RGB565 cases are still open on
2026-12-07.)

**Test client: `tools/deqp/gpu-hang-test.sh`** (runs on the phone, in the
GL stack's directory). In each round:
- a bystander runs `gles-test suite` in a loop;
- the guilty client runs `XD_DEBUG_HANG=1 gles-test suite`, which faults
  on its first depth pass;
- afterwards a fresh client must pass, and SurfaceFlinger must keep its
  pid.

**On the phone (2026-11-28, the build's kernel, the module `pvr_rb.ko` =
0060 + 0061's fault and crash detection, before the guilt fix):**
- Each fault was detected 2.0-2.1 ms into the wait. Every restart went
  through: 146 of 146, each about 1.1 s (RTKit's shutdown times out on the
  hung firmware, -62), init about 260 us. The decoded record reads `page
  invalid, unit 0x2e, context 0, address 0x2fffff5000` (and unit `0x3e`,
  other depth and stencil pages).
- The bystander passed 31 suites out of 31 during the round. The fresh
  client passed. SurfaceFlinger kept its pid, and `gles-test suite` passed
  after 206 restarts in all.
- But the guilty client was never refused (the bug above). It ran on for
  168 s and caused a restart with every depth pass. The guilt fix is built
  (its module matches the phone's 302 CRCs) but is not yet checked on the
  phone. Expected: one restart per guilty client, then -EIO. (Still so on
  2026-12-07: the build carries the fix since the night of 2026-11-28, but
  no run of this test with it is recorded.)

**Not tested: a hang that is not a fault** (an endless shader loop). The
restart powers the core down (Fender state 0) under a busy USC, which has
not been tried. If state 0 is not reached, the GPU stays wedged until a
reboot, with the phone otherwise up.

**Timeouts.** The completion timeout is 5 s (0048, `apple_job_timeout_ms`,
at least 1 s); the 1 s figure in K4k's text predates it. iOS's interval
for its progress timer was not found in the kernelcache. Jobs longer than
the timeout still fail.

**Preemption.** iOS has preemption (IOGPU's "Preempted" status, AGX's
`com.apple.agx.ctxswitchlatency` telemetry, the firmware's preempt buffers
at `0x10110/18`, GPU.md). x-droid runs one job at a time, synchronously,
so a long job delays every other client. Preemption is not implemented.
On G10 it is the firmware's job, by priority. AGX gives each work queue a
priority (`AGXWorkQueue::setPriority(eAGXContextPriorityType, ...)`), and
the firmware keeps an in-flight count per priority (`X+0x69d4` + 2 x
priority, GPU.md). AGX's `com.apple.agx.ctxswitchlatency` telemetry
measures the firmware's context switches. The way there:
1. several jobs in flight instead of one synchronous job (stamps and
   events per job, the event ring read for completions);
2. a queue of a higher priority for SurfaceFlinger;
3. per-render preempt buffers and context-store programs, so the firmware
   can switch out a long render. Their layout is in iOS's captures (the
   3D command's preempt fields), not mapped yet.

**For Mesa (not changed here).** Mesa makes one kernel render context per
device (`xd_device_init()`), and every GL context of the process shares
it. So after a hang the whole process is refused, as iOS kills the whole
process. For EGL/GL robustness:
- report `GL_GUILTY_CONTEXT_RESET` from `get_device_reset_status` once a
  job's fence carries -EFAULT, -ETIMEDOUT or -ECANCELED, or a submission
  returns -EIO;
- create a fresh kernel context for contexts made after that.

(Neither is done on 2026-12-07: no Mesa patch up to `0116`, the last,
sets `get_device_reset_status`. Preemption is not started either.)

## The development loop: kexec instead of DFU (2026-11-22)

Every phone boot through checkm8 needs the DFU button combination. A
running Linux can boot the next kernel itself:

- **Kernel:** `CONFIG_KEXEC_FILE=y` (`kernel/d221.config`); powervr stops the
  GPU firmware in its shutdown hook (patch 0020), so the next kernel boots
  it again from scratch.
- **One CPU:** the A11's secondary CPUs start through spin tables and can
  never be stopped, so arm64 refuses kexec while more than one CPU is
  known: boots for this loop use `nr_cpus=1` (the script adds it).
- **`tools/regread/kexec-load`:** `kexec_file_load(2)` of an uncompressed
  Image and a ramdisk with a command line, then `reboot(LINUX_REBOOT_CMD_KEXEC)`.
- **`scripts/host/kexec.sh [--bootargs "..."]`:** rebuilds the ramdisk with
  the current tools (`build-payload.py`), serves `out/Image.gz`,
  `out/initramfs-fw.gz` and the loader over HTTP on the USB network
  (`172.16.42.2:8642`; busybox `wget` on the phone, 8.5 MB in 0.6 s), checks
  their checksums on the phone, starts the loader and waits for the new
  shell.
- The device tree stays the running kernel's (m1n1's): a change to the
  device tree or to m1n1 still needs `boot.sh` (DFU).
- **The kernel builds on the Mac** (`scripts/host/build-kernel-mac.sh`, same
  pins, patches and config fragments as the build machine; Homebrew's LLVM,
  lld, GNU make, GNU sed and OpenSSL): a case-sensitive APFS image
  (`.cache/kbuild.sparseimage` at `/Volumes/xdroid-kbuild`, the tree has
  files that differ only in case), Hoolock's `config_16k` at its pin plus
  `kernel/d221.config` (the merged config equals the build machine's except
  toolchain symbols: Homebrew clang 23 here, Ubuntu clang 18 there), and
  shims for the kernel's Linux-only host pieces (`elf.h`, `byteswap.h`,
  `endian.h`, `copy_file_range`/`O_LARGEFILE` for `gen_init_cpio`, a `cp`
  wrapper for GNU's `-T`; GNU sed because the build uses `sed -i` and
  `\x00`). The tree and build stay on the image, so later builds are
  incremental. Output: `out/Image.gz`, `out/dtbs/`, `out/kernel.config`, as
  the build machine writes them. So a
  kernel change is now: `scripts/host/build-kernel-mac.sh`, then
  `scripts/host/kexec.sh`. The Linux machine stays for Android.

**First kexec (2026-11-22, patches 0001-0020, booted by DFU with
`nr_cpus=1`, then `scripts/host/kexec.sh` with the same build):** the new
kernel is up 18 s after the script starts the jump, no buttons. powervr
boots the GPU firmware again and its self-test passes (`pixels e66337ff`),
NVMe and the USB network work. Two coprocessors did not come back: the SMC
("Failed to wake up SMC": `macsmc-reboot` had told it `MBSE = rest`, a reset
that never came) and the PMP ("Failed to wake PMP": left running while the
next kernel uploads its firmware again). Patch 0021 fixes both, only during
a kexec. The `g_multi` gadget error is the same on every boot.

**First Mac-built kernel (2026-11-22, patches 0001-0021, Homebrew clang
23.1.5):** kexec'd from the build above, up 18 s after the jump. The GPU
self-test passes (tiler 0 us, 3D 1140 us, `pixels e66337ff`), NVMe and the
USB network work. SMC and PMP still fail to wake: the kernel before it (no
0021) had already left them broken, and a kernel cannot bring them back, so
testing 0021 needs a full boot of a 0021 kernel and then a kexec. Without the
SMC, `reboot -f` still works (the watchdog's restart handler takes over).

**Patch 0021 on the phone (2026-11-22):** after a full boot of the Mac-built
kernel (SMC, PMP and GPU up), a kexec brought the SMC back (the reboot
notifier fix and the RTKit quiesce work) but not the PMP ("Failed to wake
PMP"): shutting its RTKit down leaves the PMP's CPU running, and the next
kernel copies the firmware under it. iOS's stop path for this coprocessor
(`AppleA7IOP`'s CPU stop, `0xfffffff00575f8fc` in iOS 16.7.16, with
`AppleA7IOPV4PMP`'s run method `0xfffffff0057643d4`: a plain write of its
argument to the `control` register, the third ADT `reg` entry,
`0x232400000`) writes 0 there after an idle check that is a no-op on V4;
a restart maps the firmware again and writes 1. 0021 now does the same:
the CPU stops at shutdown during a kexec and, before every firmware
upload, at probe. The next kexec brought the PMP back even from the broken
state the earlier kernel had left (the probe-time stop), and a further
kexec from that kernel keeps SMC, PMP and GPU (self-test passes) with no
errors. So the kexec loop now keeps the whole phone working.

