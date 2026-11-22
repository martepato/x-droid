# A11 GPU kernel driver: plan and status

Goal: the kernel drives the A11 (T8015, G10) GPU itself, without the Python
lab (`scripts/host/gpu-lab.py`), first for an in-kernel self-test render,
then for userspace through a DRM interface. The hardware and firmware
protocol it implements is in [GPU.md](GPU.md); everything there was proven
on the phone through the lab first.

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
| K2 | Apple variant of `drivers/gpu/drm/imagination` with the powervr UAPI (as Orchard): GEM, VM, contexts, `SUBMIT_JOBS` translated into Apple commands | |
| K3 | Display: page flip at vblank (tearing, see GPU.md "Edge glitches") | |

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

About 1.3 ms of GPU time per full-panel frame. Fewer completion messages
than commands: the firmware can announce several retirements with one
message (Orchard saw the same).
