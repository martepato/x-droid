# The GPU under Android: plan and result

**Status (2026-12-07):** the goal of this plan is reached. Built with
`GPU_STACK=xdroid`, LineageOS renders with x-droid's GPU drivers on the
iPhone X: SurfaceFlinger's RenderEngine composes on the GPU and apps draw
through HWUI on it, with minigbm and drm_hwcomposer on the display driver
(2026-11-25). Since 2026-11-28 the build offers OpenGL ES 3.0
(`ro.opengles.version` 196608; the test results are in
`docs/MESA-G10.md`). Without `GPU_STACK=xdroid` the build uses ANGLE on
SwiftShader, on the CPU; that is still the build script's default.

The exits of all three stages are met except one point of stage 3: 60
frames per second in Launcher and Settings is not confirmed. The last
frame rate on record is about 43 while Settings scrolls (2026-11-25).
Later work made the frames shorter (queued renders, the foreground app on
the performance cores, the GPU's clock: a median frame of 8.3 ms at the
fastest GPU state on 2026-11-26), but no frame rate was measured after
it. What is open is listed under "After the first draft" at the end.

The plan below is from 2026-11-24. It is kept as written, with each
stage's progress and result under it, and with a note in brackets where a
statement has been overtaken.

Goal of the first draft: **SurfaceFlinger and apps draw with x-droid's GPU
driver** on the iPhone X, through the DRM display stack Android already uses
(minigbm, drm_hwcomposer), instead of ANGLE on SwiftShader, which costs
32 ms per frame on the CPU (`ANDROID-BUILD.md`).

This replaces the GPU phase in `PLAN.md`. That phase assumed porting
Orchard's A10 Vulkan stack and running GLES through ANGLE; x-droid has its own
GLES 2 driver instead. (An OpenGL ES 3.0 driver since 2026-11-28.)

## Where things stand (2026-12-07)

- **Android renders on the GPU.** RenderEngine and HWUI both run on GL
  through x-droid's Mesa driver (`debug.renderengine.backend=skiaglthreaded`,
  `debug.hwui.renderer=skiagl`). SurfaceFlinger reports "OpenGL ES 3.0
  Mesa 25.3.3" on the A11 (2026-11-28, `docs/MESA-G10.md`) and uses
  native fences (2026-11-26).
- **The build option.** `GPU_STACK=xdroid scripts/build/build-lineage.sh`.
  The default is `angle`. `xdroid` needs `DISPLAY_STACK=drm`, which is the
  default. The script applies `mesa/patches` (`0001` to `0116`) to
  LineageOS's `external/mesa` and sets snowcastle's `SNOWCASTLE_GPU`
  (snowcastle patches 0005 and 0017), which selects Mesa's EGL, the
  `xdroid` gallium driver and `ro.opengles.version` 196608.
- **OpenGL ES 3.0** is what the driver offers and what the build tells
  apps. On the build's own images (2026-11-28): dEQP-GLES3 44570 pass, 0
  fail, 183 not supported; dEQP-GLES2 17051 pass, 0 fail, 110 not
  supported. These are local runs, not a Khronos conformance submission
  (`docs/MESA-G10.md`).
- **The kernel driver** is the external module `kernel/powervr-t8015`. It
  is built into `vendor_dlkm` and loaded at boot, and its firmware comes
  with the images (stage 2). Since then it recovers from hung jobs
  (`docs/GPU-DRIVER.md` K4k, K4n), scales the GPU's clock with the load
  and is a thermal cooling device (phase-1 patches 0054, 0058), and powers
  the GPU down after one second without a job (0070, 0071;
  `docs/POWER.md`).
- **Vulkan** is still SwiftShader's, on the CPU.
- **Not confirmed:** 60 frames per second (above).

## Where things stood when the plan was written (2026-11-24)

- **GLES 2 on phase-1 Linux, complete.** Every GLES 2.0 limit is met, and
  render targets go up to 4096x4096 (`MESA-G10.md`, `gles-test limits`). The
  suites and the showcase demo (60 fps at 1125x2436) pass.
- **Android does not need GLES 3 for this.** HWUI always creates a GLES 2
  context (`GLES_VERSION 2` in `libs/hwui/renderthread/EglManager.cpp`), and
  its one fatal extension check, `EGL_KHR_swap_buffers_with_damage`, is
  provided by Mesa's Android EGL platform. SurfaceFlinger's RenderEngine
  (`SkiaGLRenderEngine.cpp`) uses GLES 3 when the EGL config offers it,
  else 2. Missing fence extensions are not fatal in either: they fall back
  to CPU waits. (AOSP main, read 2026-11-24.) (The first draft ran on
  GLES 2.0 as planned. The driver has offered OpenGL ES 3.0 since
  2026-11-28, and native fences since 2026-11-26.)
- **Mesa is already Lineage's own.** x-droid's Mesa base *is* LineageOS
  23.2's `external/mesa` (`MESA_COMMIT` in `pins.env`). Lineage builds it with
  meson from `android/mesa3d_cross.mk`, the drivers chosen by
  `BOARD_MESA3D_GALLIUM_DRIVERS`; `-Dplatforms=android` and Mesa's gralloc
  layer already speak minigbm (`u_gralloc_cros_api.c`). The loader maps
  the `powervr` render node to our driver (`drm_helper.h`).
- **The kernel is the big piece.** (Done since: stage 2, met on
  2026-11-25. The clash below went away with the module's own name.)
  - **No GPU driver in Android's kernel yet.** It is OrchardLinux's 7.3-rc1
    tree, not phase 1's Hoolock 7.2. Its patches carry only our display
    driver (`kernel/android-patches/0007`, the folded phase-1 h10p
    patches).
  - **A name clash.** Orchard's tree has its own Apple GPU driver for the
    A10: `drivers/gpu/drm/imagination/pvr_apple.c`, `pvr_apple_queue.c`
    and `pvr_apple_layout.c`, matched to `apple,t8010-gpu`. It uses the
    same Kconfig symbol (`DRM_POWERVR_APPLE`) and the same file names as
    ours. It is a different design, keeping powervr's job path for Mesa's
    PowerVR Vulkan driver, and has no A11 support. Both kernels use 16K
    pages.
- **The firmware comes from iOS's kernelcache.** It sits in the kext
  `com.apple.AGXFirmwareKextG10PRTBuddy` (`scripts/host/gpu-firmware.py`).
  The driver is built against iOS 16.7.16's (the IPSW Orchard's recipe
  pins); the phone runs iOS 16.1.1, whose kernelcache carries another
  version. So Android's `generate_firmware`, which extracts the PMP
  firmware from the phone's own kernelcache, does not take the GPU's: the
  build puts 16.7.16's into the images (see stage 2, firmware).

## The kernel: where it comes from, and options

**How a kernel gets into an Android build.**
- **The kernel tree.** An Android image carries the kernel in its boot
  image and its drivers in a kernel image plus loadable modules
  (`vendor_dlkm.img`). The build compiles the kernel from the source tree
  the device configuration names. Here that is `kernel/apple/HoolockLinux`
  (`scripts/build/build-lineage.sh`), which is where LineageOS's own Apple
  device, snowcastle, expects **Hoolock's kernel**: mainline plus the
  A7-A11 patches, the same base phase 1 boots.
- **Out-of-tree modules.** The build also compiles modules kept outside the
  kernel tree, through LineageOS's external-module mechanism. x-droid
  already builds the APFS driver (`linux-apfs-rw`) that way.
- **No LineageOS-wide kernel.** Google's model for phones is GKI: one
  generic kernel binary from the Android Common Kernel, with every SoC
  driver a vendor module against a stable module interface. LineageOS
  uses whatever kernel a device's maintainers provide (Qualcomm's and
  MediaTek's trees for most phones). For Apple devices that is Hoolock's,
  through snowcastle.
- **Why Orchard's tree.** x-droid switched the Android build from Hoolock
  to OrchardLinux's tree (mainline 7.3-rc1 plus Hoolock plus their drivers)
  on 2026-11-16, for its touchscreen, OLED brightness and PCIe drivers
  (`TOUCH.md`). That tree also brought Orchard's A10 GPU driver, under our
  file names.

**Options:**
1. **A standalone driver project.** x-droid's GPU driver (the A11 backend
   with the powervr pieces it uses, under its own DRM driver name) and the
   display driver (h10p) become out-of-tree modules in their own repository.
   They build like the APFS module into `vendor_dlkm`, and the same way for
   phase-1 Linux.
   - The kernel tree then needs only the device-tree nodes, and two small
     kexec fixes (0020/0021) worth offering to Hoolock.
   - For: independent of Orchard's and Hoolock's internals and of upstream
     powervr's changes; one driver for phase 1, Android and any distribution;
     it matches GKI's vendor-module model if Apple devices ever get there.
   - Against: x-droid maintains its copy of powervr's GEM, VM and MMU code;
     each kernel's DRM API changes need following (as any out-of-tree DRM
     driver does); every kernel symbol it uses must be exported to modules.
     RTKit, the mailbox, drm_sched and GEM shmem are; the rest needs
     checking.
   - Mesa's loader then maps the new driver name instead of `powervr`.
2. **Hoolock's kernel instead of Orchard's.** It is what snowcastle targets
   and what phase 1 runs. Orchard's touchscreen, brightness and PCIe drivers
   would come along as patches or modules (or go upstream into Hoolock).
3. **The Android Common Kernel (GKI).** Only realistic once A-series
   support works as modules on a generic kernel; not for the first draft.

**Decision (2026-11-24): option 1 now, the kernel base later.**
- **x-droid's GPU and display drivers become standalone modules.** That
  makes the kernel underneath interchangeable: the same modules build
  against Orchard's tree or Hoolock's.
- **The Android build stays on Orchard's tree for now.** It works today
  (touchscreen, brightness, PCIe) and is actively maintained. snowcastle
  stays the device configuration, which keeps the LineageOS side on its
  trajectory.
- **Moving to Hoolock (option 2) gets revisited** when Orchard's device
  drivers reach Hoolock, or when snowcastle's expectations and Orchard's
  tree drift apart. With our drivers as modules, the switch is then a
  rebuild rather than a port.

(State on 2026-12-07: the GPU driver is the standalone module
`kernel/powervr-t8015`, stage 2 below. It kept powervr's DRM driver name
and UAPI, so Mesa's loader table did not change. The display driver has
not followed: it is still a patch, `kernel/android-patches` 0007. The
Android build is still on Orchard's tree, `ANDROID_LINUX_COMMIT` in
`pins.env`.)

## Stages

Each stage ends in a check on the phone. Stages 1 and 2 need no Android
build and can run in parallel with stage 3.

### 1. Hardening on phase-1 Linux (before Android depends on it)

Android runs many GL clients at once and never reboots to recover. These
are cheap to find on phase 1 and expensive to debug under Android.

1. **Several processes at once.** Today's tests are one process at a time.
   Run two or three GL clients side by side (the showcase plus suites in a
   loop) for many minutes: separate VMs, no cross-talk, no hangs. Android's
   SurfaceFlinger and every app each hold a GPU client.
   **Done (2026-11-24):**
   - four clients at once (suites, texture tests, the showcase for 3000
     frames, built-ins/uniforms/points) with no failures;
   - a 25000-frame soak, with 40 clients killed with `kill -9` mid-run
     and a fresh client fine afterwards.
2. **Recovering from a hung render.** A render that does not complete now
   stops all further jobs until the next kernel, as `pvr_apple_render()`'s
   comment says. Seen today, when a bad depth layout stalled the 3D pass.
   Under Android one bad shader would freeze the whole UI. At minimum: fail
   that client's jobs and keep the GPU for others. Better: restart the
   firmware (the shutdown path, 0020/0043, already stops it cleanly).
   **Done (2026-11-24), kernel 0047 (`docs/GPU-DRIVER.md` K4k):**
   - the firmware restarts in place, about 1 s after the job's timeout;
   - the client that hung gets -EIO from then on, and the other clients
     carry on;
   - Mesa's `XD_DEBUG_HANG=1` is the reproducer.
3. **Real-world shaders.** Our tests are our own. Known gap: a shader that
   reads the tile (blending, colour masks) cannot have control flow ("tile
   read with control flow: r0 is the mask counter", `xd_isel.c`). Skia's
   shaders branch, and SurfaceFlinger blends layers, so this one is likely
   to bite. Two sources of coverage:
   - **dEQP-GLES2**, the Khronos conformance suite that Android's CTS runs,
     built for phase 1 (surfaceless EGL);
   - **Skia's own shaders**: dump the GLSL that RenderEngine and HWUI
     generate on today's Android (ANGLE), then compile it offline with our
     compiler (a host tool: GLSL ES through Mesa's front end into
     `xd_compile`).
   Fix what fails, the tile-read control-flow restriction first.
   **Started (2026-11-24):**
   - tile reads, and discards in blending shaders, work inside control
     flow (Mesa `0049`); that also brought out a varying-slot bug with
     gl_FragCoord (`0050`);
   - **dEQP-GLES2 runs on the phone** (`scripts/host/build-deqp-phone.sh`,
     `tools/deqp/deqp-run.sh`; `docs/MESA-G10.md` "dEQP-GLES2"). The
     first run passed 74% of the 17165 must-pass cases; with Mesa `0051`
     to `0059` and kernel `0048` it passes 16692 (99.9% of the
     supported ones). No case crashes or hangs; the 15 that fail are mip
     level selection (cube maps, projected lookups at edges).
   - **Skia's GM suite runs on the phone** (`scripts/host/build-skia-phone.sh`,
     `tools/skia/dm-run.sh`; `docs/MESA-G10.md` "Skia's GMs"), which is
     better than an offline corpus: Skia's own shaders and draws, through
     the whole driver. Kernel `0049` and Mesa `0060` to `0065` fixed:
     - one-byte render targets, Skia's masks (31 GMs were blank);
     - stencil passes that wiped the colour;
     - spills (197 shaders refused, now none);
     - a pass whose geometry overflowed the parameter memory.

     All 942 GPU images draw in one process, with no crash, hang or
     refused shader. Against softpipe running the same GPU path, what
     still differs is GL-legal: hairline and texel ties, and fp16
     mediump.
   - **The remaining dEQP cases** (2026-11-25, with iOS captures of
     Apple's cube-map sampling; Mesa `0066`): 16701 pass. The 6 left are
     cube maps with linear filtering, where dEQP expects ES 2's per-face
     clamping and the A11 only filters seamlessly, as ES 3 requires
     (`tools/deqp/known-failures.txt`). (Since the driver offers ES 3.0
     these six pass: 17051 pass, 0 fail on 2026-11-28, `docs/MESA-G10.md`.)
   Next: stage 2; scratch memory for spilling when a shader needs it.
   (Stage 2 is done, below. Scratch memory is still open: a render
   program that would spill is refused.)

**Exit:** several concurrent clients run clean; a deliberately hung render
leaves the GPU usable; dEQP-GLES2's pass rate is known and the corpus of
Skia shaders compiles. **Met (2026-11-25):** Skia's GMs all compile and
draw (above).

### 2. The kernel driver in Android's kernel

1. **Package the GPU driver as standalone modules** (the decision above),
   built against Orchard's tree into `vendor_dlkm` like `linux-apfs-rw`,
   with the display driver (today folded in as `kernel/android-patches`
   0007) following. The pieces:
   - `drivers/soc/apple/xdroid-gfx-*`, the GPU library: render and compute
     jobs, layout, shaders;
   - the A11 parts of `drivers/gpu/drm/imagination` (`pvr_apple.c/.h` with
     the render, compute and VM paths);
   - the t8015 device-tree GPU node and its reserved memory;
   - the shutdown path (0020, 0021, 0043).
   On Orchard's tree, ours would clash with its A10 driver (same file
   names and Kconfig symbol); as a standalone module under its own name it
   does not. (Done for the GPU driver: `kernel/powervr-t8015`. The display
   driver is still the patch 0007.)
2. **Firmware.** Extend snowcastle's `generate_firmware` (our snowcastle
   patch) to write `apple/gfx-t8015.bin` from the phone's kernelcache, as it
   does for the PMP. hKernelFWExtractor may already handle the kext;
   otherwise port `gpu-firmware.py`'s extraction. (Done another way: the
   phone's own kernelcache has the wrong firmware version, so the build
   puts iOS 16.7.16's into the images. See the progress below.)
3. **Boot arguments and nodes.**
   - `powervr.apple_enable=1` in the build script's `EXTRA_BOOTARGS`.
   - Check the CMA pool: the payload already passes `cma=256M` for display
     buffers; GPU objects are shmem, but the self-test and the firmware heap
     come from CMA.
   - A ueventd rule for `/dev/dri/renderD128` (graphics group, 0666 during
     bring-up; SELinux is permissive).

**Progress (2026-11-25):**
- **The module:** `kernel/powervr-t8015`, the phase-1 sources copied by
  `scripts/host/sync-powervr-t8015.sh`, with the module's differences under
  `PVR_T8015_MODULE` (phase-1 patch 0050). It is `powervr-t8015.ko`, platform
  driver `powervr-t8015`, matching only `apple,t8015-gpu`. It is named for
  the hardware: it is the A11 GPU driver, not something x-droid-specific. The DRM driver keeps
  powervr's name and UAPI, so Mesa is unchanged: on an A10, `xd_screen_create`
  refuses Orchard's powervr. Parameters are `powervr_t8015.*` (phase 1: `powervr.*`).
- **Built on the Mac** against the Android kernel: OrchardLinux plus
  `kernel/android-patches`, with the build machine's own config (read from
  its kernel's IKCONFIG) plus `CONFIG_DRM_POWERVR=y`. All symbols resolve;
  vermagic is `7.3.0-rc1-16k+`.
- **Kernel config:** `DRM_SCHED`, `DRM_GPUVM` and `DRM_EXEC` have no
  prompt, so only a driver can select them. OrchardLinux's powervr does it
  (its A10 variant off); it does not bind the A11's node.
- **Device tree:** android patch 0008 adds the GPU node and its coprocessor
  mailbox.
- **snowcastle patch 0004:**
  - builds the module as `TARGET_KERNEL_EXT_MODULES`;
  - loads it from `modules.load.normal` at early-boot and blocklists it for
    modalias loading, as `pmp_t8015_v1`;
  - (first version: had `generate_firmware` cut the firmware out of the
    phone's kernelcache at 16.7.16's offset. On the phone the hash check
    refused it: the phone runs 16.1.1. Dropped, see below.)
- **LineageOS's external-module build, rehearsed** on the Mac against the
  Android kernel, the way `vendor/lineage/build/tasks/kernel.mk`
  (lineage-23.2) calls it: `make -C <module> M=<path relative to the
  kernel>/powervr-t8015 KERNEL_SRC=... O=<kernel out>`, then
  `modules_install INSTALL_MOD_PATH=... INSTALL_MOD_STRIP=1`. It builds
  without a warning (the kernel has no `-Werror` either) and installs
  `updates/powervr-t8015.ko`, which kernel.mk puts into vendor_dlkm with
  the other modules; its name clashes with none.
- **`build-lineage.sh`:** copies the module next to `linux-apfs-rw` and adds
  `powervr_t8015.apple_enable=1`.
- **Firmware and device node:** hKernelFWExtractor knows only the PMP
  firmware. `/dev/dri/*` is already 0666 in Android's own ueventd rules.
- **On the phone (2026-11-25):** the Mac-assembled payload (Mac kernel
  with `CONFIG_DRM_POWERVR=y`, the Mac device trees with patch 0008, the
  build's ramdisk), the module and firmware pushed over the serial console,
  the firmware served through `firmware_class.path`, then
  `insmod powervr-t8015.ko apple_enable=1`: firmware running, initialized
  in 226 us, DRM on minor 0 (`/dev/dri/card0` and `renderD128`; simpledrm
  had card0 until the display driver retired it at 0.76 s, `apple-h10p`
  keeps card1, which snowcastle 0003 gives drm_hwcomposer and minigbm).
  ueventd's "unable to load of:...apple,t8015-gpu" is the blocklist at
  work.
  - **First run: all five renders failed with -ENODEV.** Client render
    jobs reuse the kernel's first job, and that ran only with a self-test
    (`apple_selftest=1`, clearing the screen), which phase 1 always booted
    with. Phase-1 patch 0051: without a self-test the first job clears a
    64x64 buffer of the driver's own.
  - **With 0051:** "first job: a clear of its own 64x64 target, tiler
    281 us, 3D 169 us", then `gpu-draw-check.py --serial /data/local/tmp`:
    **5 of 5 renders identical to Apple's** through Mesa's gallium driver
    (`xd-draw`, the musl build), with Android running on SwiftShader.
- **The build's own images (2026-11-25, evening):** the module loaded by
  itself from `modules.load.normal` (`modprobe` at 31.5 s with
  `apple_enable=1`), but found no firmware. Two causes:
  - `generate_firmware` never ran a single tool: it sets
    `PATH=/vendor/bin:/vendor/xbin` and calls `toybox_vendor_bootstrap`,
    which LineageOS 23 installs in `/vendor/bin/bootstrap/`
    ("inaccessible or not found"; `/mnt/vendor/firmware_gen` never
    mounted). snowcastle patch 0007 puts the bootstrap directory first.
    By hand, so fixed, it extracts the PMP firmware (127136 bytes) from
    the phone's kernelcache.
  - Its GPU step (0004's first version) refused the phone's kernelcache:
    iOS 16.1.1's, 50397212 bytes, not 16.7.16's (50937856). The driver
    needs 16.7.16's firmware, so the build now puts it into the images
    like the touch firmware (`prebuilts/firmware/apple/gfx-t8015.bin`,
    from `ios-files.py` + `gpu-firmware.py`, checked against
    `GPU_FIRMWARE_SHA256` in `pins.env`), and 0004 no longer touches
    `generate_firmware`.
  - With the firmware supplied by hand (`firmware_class.path`) and the
    device bound again, the image's own module came up: "first job: a
    clear of its own 64x64 target", and `gpu-draw-check.py --serial`
    gave 5 of 5 renders identical to Apple's.
- **Stage 2 met in the build itself (2026-11-25, second build of the
  day, nothing done by hand):** `generate_firmware` ran at 8.6 s (0007)
  and wrote `apple/pmp-t8015.bin` to `/mnt/vendor/firmware_gen`, a first
  on our builds; touch loaded its firmware from the images at 13.7 s;
  `modprobe` loaded `powervr-t8015` at 33.9 s, which took
  `apple/gfx-t8015.bin` from `/vendor/firmware/` and ran its first job;
  the display driver bypassed the ColorManager (colours seen right on the
  panel with the same driver an hour before). `gpu-draw-check.py
  --serial`: 5 of 5 renders identical to Apple's.
  - `scripts/host/push-file.py` now streams md5-checked blocks: `xd-draw`
    (1.35 MB) in about 4 minutes instead of 17.

**Exit:** Android boots with `powervr` bound and the boot self-test passing,
seen in `dmesg`. `gles-test` (bionic build, or the musl one with its own
libraries) renders through the render node while Android runs on
SwiftShader. **Met (2026-11-25):** in the build itself, above. The check
was `gpu-draw-check.py` through the musl build of `xd-draw`, 5 of 5
renders identical to Apple's.

### 3. Mesa in the Lineage build

1. **Our patches on Lineage's `external/mesa`.** `build-lineage.sh` applies
   `mesa/patches/*` onto `external/mesa`, the same base commit, as it
   applies the other trees' patches.
2. **Device configuration** (our snowcastle patch):
   - `BOARD_MESA3D_USES_MESON_BUILD := true`;
   - `BOARD_MESA3D_GALLIUM_DRIVERS := xdroid`, no Mesa Vulkan driver;
   - `ro.hardware.egl=mesa` in place of ANGLE;
   - `ro.opengles.version=131072` (GLES 2.0) (196608, OpenGL ES 3.0, since
     snowcastle patch 0017 of 2026-11-28);
   - RenderEngine on GL (`debug.renderengine.backend=skiaglthreaded`);
   - HWUI on GL (`debug.hwui.renderer=skiagl`): with SwiftShader still
     installed as the Vulkan driver, a Vulkan pipeline would stay on the
     CPU. Check which renderer HWUI picks by default on this Android
     version.
3. **Buffers.**
   - **Window surfaces.** These are minigbm buffers allocated on the
     display card (`/dev/dri/card1`, contiguous, cached). Mesa imports them
     as dma-bufs, which the driver already does for the KMS demo (EGL
     dma-buf import). Formats to check: RGBA_8888, RGBX_8888, RGB_565,
     BGRA; RGBA_1010102 later. Strides: minigbm's dumb-buffer pitch,
     already a multiple of 16 bytes.
   - **SurfaceFlinger's textures.** It samples layer buffers as external
     textures (`GL_OES_EGL_image_external`, which st/mesa lowers to 2D for
     RGB formats). YUV layers (video, camera) need the plane-wise lowering,
     which samples R8 and RG8 planes; both formats are supported.
4. **Fences.** Submissions return after the render is done, so no fence fd
   is needed for correctness: Mesa hands Android -1, and drm_hwcomposer
   and HWUI treat that as ready. Native fence sync can come later, together
   with queued submission (the kernel already has syncobjs and a scheduler,
   K2c-4; Mesa does not use them yet). (Done since: Mesa `0070`,
   2026-11-26, below.)

**Prepared (2026-11-25), not built or run yet** (built and run later the
same day, "First run" below):
- **Mesa:** `build-lineage.sh` with `GPU_STACK=xdroid` applies `mesa/patches`
  to `external/mesa` at `MESA_COMMIT`. It fetches that commit if the shallow
  sync lacks it. The series applies cleanly from the base, giving our tree
  exactly.
- **Mesa `0067`:** the test tools (`xd-cl-run`, `xd-draw`, `xd_compile`) are
  built only with `-Dtools=xdroid`, so an Android build compiles the driver
  and compiler alone. Their code uses nothing beyond C and POSIX that
  bionic lacks. The only shared Mesa files touched are the build files and
  the loader table mapping the kernel's `powervr` to our driver.
- **snowcastle patch 0005** (`SNOWCASTLE_GPU=xdroid`, default `angle` so
  other devices are unchanged):
  - `TARGET_GRAPHICS_EGL := mesa`, so mainline/common's Mesa builds
    external/mesa and sets `ro.hardware.egl=mesa`; Vulkan stays
    SwiftShader's;
  - `BOARD_MESA3D_GALLIUM_DRIVERS := xdroid`, no Mesa Vulkan driver;
  - `ro.opengles.version=131072` (196608 since snowcastle patch 0017);
  - `debug.renderengine.backend=skiaglthreaded` and
    `debug.hwui.renderer=skiagl`, since with SwiftShader's Vulkan installed
    they could pick Vulkan, on the CPU.
- **Device selection:** Mesa's Android platform probes every DRM device's
  render node. The display driver has none, so it opens the GPU's
  (`renderD128`, `powervr`, our driver through the loader table). minigbm's
  buffers on the display card come in as dma-bufs.
- **To check on the phone:** importing the display driver's buffers (and
  their formats); RenderEngine and HWUI actually on GL; and whether apps
  that ask for GLES 3 cope with 2.0. (The first two were checked in the
  first and second runs below. The third no longer arises: the build
  offers OpenGL ES 3.0 since 2026-11-28.)

**First run (2026-11-25):** the build needed Mesa's host tools on Ubuntu
20.04 (pkg-config, a python ≥ 3.9 venv with mako and PyYAML, the
platform's ninja; `docs/ANDROID-BUILD.md`). On the phone:
- SurfaceFlinger's RenderEngine runs on the driver: `dumpsys
  SurfaceFlinger` shows `GLES: x-droid, Apple A11 (G10), OpenGL ES 2.0
  Mesa 25.3.3`, and the GPU firmware's first job and the colour fix come
  up as in stage 2.
- Every app (SystemUI, the launcher, the setup wizard) crashed at its
  first `eglSwapBuffers`: Mesa's DRI frontend calls the context's
  `flush_resource` on the back buffer without a NULL check, and the
  driver had none. Our tests had drawn into EGL images and pbuffers, never
  a window surface. With the two calls patched out of the phone's library
  (bind-mounted copy, zygote restarted) the apps ran: SystemUI drew 359
  frames on the GPU, median 9 ms, with no GPU errors in dmesg.
- The screen and `screencap` were black: RenderEngine samples every layer
  as `samplerExternalOES`, which the compiler refused ("texture
  dimension"), so each layer draw was dropped and only the clear reached
  the screen. Found by running SurfaceFlinger by hand with
  `XD_DEBUG=trace,formats` (`stop surfaceflinger`, then
  `XD_DEBUG=... setsid /system/bin/surfaceflinger 2>file`), since the
  compiler's reasons went to stderr only.
- Mesa `0068` fixes both (a no-op `flush_resource`; external sampled as
  2D) and sends the compiler's reasons to logcat on Android.
- HWUI on SwiftShader's Vulkan (`debug.hwui.renderer=skiavk`) aborts in
  `VulkanManager` ("queueCount < kRequestedQueueCount"), so on this build
  HWUI has to use GL: that answers the open question below.

**Second run (2026-11-25), Mesa `0068` in the build:** the new
`vendor.img` went over USB with `scripts/host/android-update.sh` (adb, no
reboot; `docs/ANDROID-BUILD.md`). The lock screen, the setup wizard and
Settings are drawn by HWUI and composed by RenderEngine, all on the GPU,
and come out right (screenshots checked: wallpaper gradient, text, icons,
rounded cards). All layers are composed by the GPU (`CLIENT`); no crashes,
no refused shaders in logcat, no GPU timeouts in dmesg. Frame times
(`dumpsys gfxinfo`, medians): setup wizard 8 ms, launcher 5 ms, SystemUI
21 ms, Settings while scrolling 23 ms (about 43 fps, 933 frames). Each
render waits for the GPU before the next is queued, which is the "Speed"
item below.

**The language wheel (2026-11-25):** the setup wizard's NumberPicker
showed black boxes over its rows. Its fading edges use Skia's save-behind:
copy the window's pixels under the faded rows into a texture, clear, draw,
draw the copy back behind (`DST_OVER`). The copy is a blit from the
window's buffer, an imported dma-buf, which the driver did not map for the
CPU, so its CPU blit silently did nothing. Mesa `0069` maps imported
buffers through the dma-buf (glReadPixels on a window failed the same
way). Not yet on the phone. (`0069` is in every build since the one of
2026-11-26 below. No later note records a look at the wheel itself.)

**Performance, first look (2026-11-25):** Settings, scrolling, measured
with `dumpsys gfxinfo framestats`, simpleperf (`cpu-clock
--trace-offcpu`; the kernel has no hardware counters) and function_graph
tracing of the driver's waits:
- A frame took 47 ms from its vsync: 17 ms on the UI thread (Java:
  input, layout, recording), 11 ms of GL calls, 8 ms in `eglSwapBuffers`.
- The UI thread ran on the efficiency cores (cpu0-3, 1.57 GHz) while the
  performance cores (cpu4-5, 2.3 GHz) idled at 300 MHz: there is no energy
  model, and the scheduler places by capacity (431 against 1024).
  `cpu.uclamp.min` 50 on the top-app group puts its threads on the
  performance cores: 29 ms a frame (UI thread 12 ms). snowcastle `0008`
  sets it at boot. SurfaceFlinger stays on cpu0-3 (cpuset
  `system-background`, from its service definition).
- Of the render thread's time, 72% is waiting: 63% of that in the
  kernel's synchronous render (`pvr_apple_wait_word`, polled with
  `usleep_range`), 23% on the release fence of the next window buffer
  (SurfaceFlinger's composition, also synchronous on the GPU).
- Per render: tiler 0.36 ms, 3D 4.2 ms (median; a group at 7 ms) for a
  full-screen pass. An app frame and SurfaceFlinger's composition are each
  such a pass, one after the other, while the CPU waits.

**Second look (2026-11-26):**
- Each Settings frame is one render pass, cleared (not loaded), 21 draws,
  full screen; during scrolling SurfaceFlinger hands that layer to the
  display directly, so the GPU draws only the app's frames: 4.05 ms each
  (ftrace of `pvr_apple_render` with `funcgraph-proc`). The 7 ms renders
  were SurfaceFlinger composing the lock screen's three layers. Nothing to
  cut in the frame's structure.
- **GPU performance state.** Fender + 0x1000 is the GPU's performance
  state, 1 the slowest (Orchard's A10 notes, `power-display.md`; the A11
  kext writes the same register). The driver requested 1 at power-on and
  never changed it. Orchard's m1n1 (our pin) already copies the Apple
  device tree's `sgx` `perf-states` into an empty GPU OPP table
  (`kboot_gpu.c`), which our device tree did not have. `kernel/android-patches`
  0009 adds it, phase-1 patch 0052 reads it and adds `apple_perf_state`
  (default 1, writable at runtime). On the A10 the fastest state ran an
  ALU-bound render 2.35x faster than state 1. Next build: read the table
  in dmesg, then time the same render per state on the phone. The DDR/SoC
  performance state (PMGR on the A10) is a second suspect, not looked at.
- **Asynchronous submission** (Mesa `0070`, phase-1 patch 0053): renders
  go to a kernel render context (K2c-4's scheduler) and signal a timeline
  syncobj; the submitting thread goes on. Each buffer records the last
  job using it: a map waits only for that one, a write to a buffer still
  read gets new storage, a freed buffer lives until its job ran. Compute
  jobs stay synchronous (after the queue). A frame's end
  (`PIPE_FLUSH_END_OF_FRAME`) still waits except on Android, where the
  driver now has native fences: eglSwapBuffers queues the buffer with a
  sync_file exported from the timeline point, and SurfaceFlinger waits on
  it. `XD_DEBUG=sync` brings back synchronous jobs. On the phone (musl
  stack under Android) the renders run on the scheduler's worker, the
  `gles-test` suites pass; dEQP below. The fences need the Android build.
- **A regression loop under Android**: `scripts/host/gl-android.sh` runs
  the Mac's musl GL stack, dEQP and our tests on the phone over adb next
  to Android (musl's loader by path), no reboot. dEQP-GLES2 there
  (2026-11-26, Mesa `0069`): 16701 pass, the 6 known cube-map failures,
  as on phase 1; about 6 minutes.

**On the phone (2026-11-26, build with Mesa `0070`, kernel 0009/0052/0053,
snowcastle `0008`):**
- m1n1 filled the GPU's table from the live device tree; the driver logs
  "5 performance states from m1n1":

  | State | Clock | Voltage |
  |---|---|---|
  | 1 | 326 MHz | 578 mV |
  | 2 | 480 MHz | 650 mV |
  | 3 | 632 MHz | 718 mV |
  | 4 | 888 MHz | 825 mV |
  | 5 | 1140 MHz | 940 mV |

- The same Settings scroll per state (`apple_perf_state` written at
  runtime; no GPU errors at any state):

  | State | Render, median | Frame, median (vsync to done) |
  |---|---|---|
  | 1 | 4.77 ms | 28.4 ms |
  | 2 | 3.71 ms | 25.2 ms |
  | 3 | 3.37 ms | 10.1 ms |
  | 4 | 3.09 ms | 8.7 ms |
  | 5 | 2.91 ms | 8.3 ms |

  47 ms before the CPU boost, queued renders and the clock. A render is
  only 1.6x faster at 3.5x the clock: memory bandwidth (the DDR state, not
  looked at) or per-render overhead. Launcher 8 ms, SystemUI 9 ms
  (medians, state 5).
- SurfaceFlinger: "Sync configuration: [using: EGL_ANDROID_native_fence_sync
  EGL_KHR_wait_sync]": the native fences are in use.
- Five minutes of stress (90 Settings pages, launcher drawer, notification
  shade, quick settings, state 5): no crash, no refused shader, no failed
  job. The one crash seen with the 0068 build (Settings' render thread
  reading past a 16 KiB GPU buffer, in libgallium) did not come back; the
  build's unstripped library (`out/android/libgallium_dri.so`, from the
  build machine's `obj/MESON_MESA3D/install/usr/local/lib/`) symbolizes
  the next one.
- Phase-1 patch 0054 (not yet on the phone): the clock scaled with the
  load by devfreq, as Orchard's A10 driver does; `apple_perf_state` 0, the
  new default, scales. (On the phone later on 2026-11-26: the state
  follows the load, 632, 888 and 1140 MHz under the UI;
  `kernel/phase1-patches/README.md`, 0054.)

- Memory bandwidth (a static test over adb, CPUs at their top clock): a
  performance core writes 10.0 GB/s and copies 6.4 GB/s (12.8 GB/s of
  traffic), an efficiency core 6.8 and 4.6. Orchard's A10 measured 5.2 and
  6.8 with its memory clock left low, 10.3 and 13.6 after raising it
  (PMGR + 0x68000 on T8010). Our kernel sets no SoC or memory performance
  state (PMGR has only its power-domain driver); a full-screen store of
  11 MB at 10 GB/s is about 1.1 ms, close to the cube clear's 3D time.
  Whether the A11's memory runs below its top state needs iOS's PMGR
  driver (the A11's register is not known); not looked at yet. (Derived
  on 2026-11-29, `docs/POWER.md` "SoC fabric and memory performance
  states": iBoot leaves the fabric in its high state and the memory in
  the middle one of three, and nothing changes them. What the fastest
  memory state does to a render is not measured.)

Still to do: what the kernel's completion polling costs (20-50 µs, then
200-500 µs sleeps); `getenv` on the driver's draw path; the memory
performance state (above).

(On 2026-12-07: `getenv` on the draw path is gone since Mesa `0115`, which
also cut the driver's other CPU costs; `docs/MESA-G10.md` "Performance".
The memory states are derived, as noted above. The cost of the completion
polling is still not measured, and the kernel still runs one render at a
time.)

**Exit:** SurfaceFlinger composes on the GPU, so `dumpsys SurfaceFlinger`
shows RenderEngine on the GPU, not ANGLE. Launcher and Settings run at
60 fps with apps drawing through HWUI on the GPU. Also check for compile
failures (`xd: unsupported` in logcat) and GPU timeouts in dmesg.
**Met except the frame rate (2026-11-25):** RenderEngine composes on the
GPU, apps draw through HWUI on it, no compile failures or timeouts;
Settings scrolls at about 43 fps, not 60.

**On 2026-12-07 this still stands.** The 43 fps are from the second run of
2026-11-25, when each render waited for the GPU. The build of 2026-11-26
(queued renders, native fences, the performance cores, the GPU's clock)
brought the median Settings frame from 47 ms to 8.3 ms at the fastest GPU
state. Mesa `0115` (2026-11-28) cut the driver's CPU time further. No
frame rate was measured after either, so 60 fps is neither confirmed nor
ruled out. The build has offered OpenGL ES 3.0 since 2026-11-28 (Mesa
`0111`, snowcastle `0017`).

## After the first draft

The list as written on 2026-11-24, with the state of 2026-12-07 for each
item.

- **GLES 3.0.** Many apps and games, and Android's CTS, need it. Multiple
  render targets, instancing, integer and float formats, 3D and array
  textures, uniform buffers, transform feedback, MSAA.
  **Done (2026-11-28):** all of these are in the driver (Mesa `0071` to
  `0112`), it offers OpenGL ES 3.0 by itself (`0111`), and the build
  tells apps so (snowcastle `0017`). Results and what is left:
  `docs/MESA-G10.md`.
- **Speed.** Queued submission and native fence fds, so the CPU stops
  waiting for every pass; fewer flushes per frame.
  **Done (2026-11-26):** queued renders and native fences (Mesa `0070`,
  phase-1 patch 0053). A Settings frame turned out to be one render pass
  already, so there were no flushes to cut. **Open:** the frame rate
  itself (above); the kernel runs one render at a time, tiler then 3D;
  the GPU's own time per pass and per draw (`docs/MESA-G10.md`
  "Performance", "Not done").
- **Vulkan**, so HWUI and RenderEngine can use their Vulkan backends, ANGLE
  can run on top for GLES, and Android 16 devices' Vulkan requirements are
  met. This is a new driver, the largest item.
  **Open, not started.** Android's Vulkan is SwiftShader's, on the CPU.
- **GPU power management**: the GPU stays powered today.
  **Done in part (2026-11-26 and 2026-11-28):** devfreq scales the GPU's
  clock with the load (phase-1 patch 0054), the thermal zones cap it
  (0058), and the driver stops the firmware and lets the GPU's power
  domain go off after one second without a job (0070, 0071: about 35 mA
  less). **Open:** iOS's own way, the firmware powering the core off
  40 ms after it went idle while the firmware keeps running; the init
  data fields for it are not derived (`docs/POWER.md` "GPU idle power").
- **Display layers.** The A11's pipe has two layers, the hardware's
  limit (iOS refuses a third), and the display driver already offers both
  (`docs/GPU-DRIVER.md` K3e: GenPipe 1 as a DRM overlay, used by
  drm_hwcomposer). Left: the layer scaler (1/4x to 4x), straight and
  premultiplied alpha, YUV on the overlay, and a check of the 2048-pixel
  source line limit the driver does not make yet (`docs/DISPLAY-LAYERS.md`,
  from iOS's kernelcache). **Still open:** nothing later records work on
  these.

Open items that were not on the list in 2026-11-24:

- **OpenGL ES 3.1** is not started.
- **GPU contexts:** the kernel has no preemption between them, and Mesa
  reports no context reset to GL after a hung job (`docs/GPU-DRIVER.md`
  K4n).
- **Multisampled RGB565 pbuffers** come out wrong, an open driver bug
  (`docs/MESA-G10.md` "Open").
- **The display driver as a module**, the second half of the kernel
  decision above.

## Open questions

All three are answered.

- **Which kernel and packaging** (the options above)? *Option 1 for the
  GPU driver: the module `kernel/powervr-t8015`, on Orchard's tree (the
  decision above, stage 2).*
- **Which HWUI renderer** this Android version picks with a Vulkan driver
  present, and whether the property switches it? *The property switches
  it; on SwiftShader's Vulkan HWUI aborts at start, so GL it is (stage 3
  first run).*
- **Does hKernelFWExtractor** already extract the GPU firmware kext? *No:
  it knows only the PMP firmware. The build puts the GPU firmware into the
  images (stage 2).*
