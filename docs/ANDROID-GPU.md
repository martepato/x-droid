# The GPU under Android: plan (2026-11-24)

Goal of the first draft: **SurfaceFlinger and apps draw with x-droid's GPU
driver** on the iPhone X, through the DRM display stack Android already uses
(minigbm, drm_hwcomposer), instead of ANGLE on SwiftShader, which costs
32 ms per frame on the CPU (`ANDROID-BUILD.md`).

This replaces the GPU phase in `PLAN.md`. That phase assumed porting
Orchard's A10 Vulkan stack and running GLES through ANGLE; x-droid has its own
GLES 2 driver instead.

## Where things stand

- **GLES 2 on phase-1 Linux, complete.** Every GLES 2.0 limit is met, and
  render targets go up to 4096x4096 (`MESA-G10.md`, `gles-test limits`). The
  suites and the showcase demo (60 fps at 1125x2436) pass.
- **Android does not need GLES 3 for this.** HWUI always creates a GLES 2
  context (`GLES_VERSION 2` in `libs/hwui/renderthread/EglManager.cpp`), and
  its one fatal extension check, `EGL_KHR_swap_buffers_with_damage`, is
  provided by Mesa's Android EGL platform. SurfaceFlinger's RenderEngine
  (`SkiaGLRenderEngine.cpp`) uses GLES 3 when the EGL config offers it,
  else 2. Missing fence extensions are not fatal in either: they fall back
  to CPU waits. (AOSP main, read 2026-11-24.)
- **Mesa is already Lineage's own.** x-droid's Mesa base *is* LineageOS
  23.2's `external/mesa` (`MESA_COMMIT` in `pins.env`). Lineage builds it with
  meson from `android/mesa3d_cross.mk`, the drivers chosen by
  `BOARD_MESA3D_GALLIUM_DRIVERS`; `-Dplatforms=android` and Mesa's gralloc
  layer already speak minigbm (`u_gralloc_cros_api.c`). The loader maps
  the `powervr` render node to our driver (`drm_helper.h`).
- **The kernel is the big piece.**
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
  Android's boot-time `generate_firmware` already extracts the PMP
  firmware from the phone's own kernelcache.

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
2. **Recovering from a hung render.** A render that does not complete now
   stops all further jobs until the next kernel, as `pvr_apple_render()`'s
   comment says. Seen today, when a bad depth layout stalled the 3D pass.
   Under Android one bad shader would freeze the whole UI. At minimum: fail
   that client's jobs and keep the GPU for others. Better: restart the
   firmware (the shutdown path, 0020/0043, already stops it cleanly).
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

**Exit:** several concurrent clients run clean; a deliberately hung render
leaves the GPU usable; dEQP-GLES2's pass rate is known and the corpus of
Skia shaders compiles.

### 2. The kernel driver in Android's kernel

1. **Port the GPU patches to Orchard's tree**, folded into one Android patch
   (`kernel/android-patches/0008`) the way 0007 folds the display driver.
   The pieces:
   - `drivers/soc/apple/xdroid-gfx-*`, the GPU library: render and compute
     jobs, layout, shaders;
   - the A11 parts of `drivers/gpu/drm/imagination` (`pvr_apple.c/.h` with
     the render, compute and VM paths);
   - the t8015 device-tree GPU node and its reserved memory;
   - the shutdown path (0020, 0021, 0043).
   Decision needed: **replace Orchard's A10 files** (simplest; x-droid
   builds only for D221) **or rename ours** (`pvr_apple_a11*`, its own
   Kconfig) and keep both. Recommendation: rename and keep both, so
   rebasing on Orchard's tree stays a merge, not a revert. Then check the
   powervr core's API differences between 7.2 and 7.3.
2. **Firmware.** Extend snowcastle's `generate_firmware` (our snowcastle
   patch) to write `apple/gfx-t8015.bin` from the phone's kernelcache, as it
   does for the PMP. hKernelFWExtractor may already handle the kext;
   otherwise port `gpu-firmware.py`'s extraction.
3. **Boot arguments and nodes.**
   - `powervr.apple_enable=1` in the build script's `EXTRA_BOOTARGS`.
   - Check the CMA pool: the payload already passes `cma=256M` for display
     buffers; GPU objects are shmem, but the self-test and the firmware heap
     come from CMA.
   - A ueventd rule for `/dev/dri/renderD128` (graphics group, 0666 during
     bring-up; SELinux is permissive).

**Exit:** Android boots with `powervr` bound and the boot self-test passing,
seen in `dmesg`. `gles-test` (bionic build, or the musl one with its own
libraries) renders through the render node while Android runs on
SwiftShader.

### 3. Mesa in the Lineage build

1. **Our patches on Lineage's `external/mesa`.** `build-lineage.sh` applies
   `mesa/patches/*` onto `external/mesa`, the same base commit, as it
   applies the other trees' patches.
2. **Device configuration** (our snowcastle patch):
   - `BOARD_MESA3D_USES_MESON_BUILD := true`;
   - `BOARD_MESA3D_GALLIUM_DRIVERS := xdroid`, no Mesa Vulkan driver;
   - `ro.hardware.egl=mesa` in place of ANGLE;
   - `ro.opengles.version=131072` (GLES 2.0);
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
   K2c-4; Mesa does not use them yet).

**Exit:** SurfaceFlinger composes on the GPU, so `dumpsys SurfaceFlinger`
shows RenderEngine on the GPU, not ANGLE. Launcher and Settings run at
60 fps with apps drawing through HWUI on the GPU. Also check for compile
failures (`xd: unsupported` in logcat) and GPU timeouts in dmesg.

## After the first draft

- **GLES 3.0.** Many apps and games, and Android's CTS, need it. Multiple
  render targets, instancing, integer and float formats, 3D and array
  textures, uniform buffers, transform feedback, MSAA.
- **Speed.** Queued submission and native fence fds, so the CPU stops
  waiting for every pass; fewer flushes per frame.
- **Vulkan**, so HWUI and RenderEngine can use their Vulkan backends, ANGLE
  can run on top for GLES, and Android 16 devices' Vulkan requirements are
  met. This is a new driver, the largest item.
- **GPU power management**: the GPU stays powered today.

## Open questions

- **Merge or replace Orchard's A10 GPU driver** in the Android kernel
  (stage 2.1)?
- **Which HWUI renderer** this Android version picks with a Vulkan driver
  present, and whether the property switches it?
- **Does hKernelFWExtractor** already extract the GPU firmware kext?
