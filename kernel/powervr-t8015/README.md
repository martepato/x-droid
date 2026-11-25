# powervr-t8015: the A11 GPU driver as a standalone module

The Apple A11 (T8015) GPU driver of x-droid's phase-1 kernel, built out of
tree: powervr with x-droid's Apple variant (`pvr_apple.c`, which drives the
GPU through Apple's firmware) and the A11 GPU library
(`xdroid-gfx-layout.c`, `xdroid-gfx-render.c`), in one module,
`powervr-t8015.ko`. Android uses it (OrchardLinux's kernel, which has its own
powervr for the A10). The DRM driver keeps powervr's name and UAPI, which
Mesa's xdroid driver opens on the render node.

**The sources are copies** of the phase-1 tree's
`drivers/gpu/drm/imagination` and `drivers/soc/apple/xdroid-gfx-*`
(`kernel/phase1-patches/`). Change them there, then run
`scripts/host/sync-powervr-t8015.sh`. The module's own differences are under
`PVR_T8015_MODULE`, which `Kbuild` defines (phase-1 patch 0050):
- the A11 alone in the match table;
- the platform driver named `powervr-t8015`.

**Building:**

```
make KERNEL_SRC=<configured kernel> [O=<its build directory>]
make KERNEL_SRC=... modules_install
```

The kernel needs DRM with `DRM_GEM_SHMEM_HELPER`, `DRM_SCHED`, `DRM_GPUVM`,
`DRM_EXEC` (OrchardLinux: `CONFIG_DRM_POWERVR=y` brings them in),
`APPLE_RTKIT`, the Apple mailbox, and the GPU node and its mailbox in the
device tree (`kernel/android-patches/0008`). In the Android build, snowcastle
patch 0004 builds it as `TARGET_KERNEL_EXT_MODULES` and loads it from
`modules.load.normal`.

**Parameters** (as `powervr_t8015.<name>=` on the kernel command line, or at
`insmod`): `apple_enable=1` starts the GPU (the module is idle without it),
`apple_selftest`, `apple_job_timeout_ms`, as the phase-1 kernel's
`powervr.<name>`. The firmware is
`apple/gfx-t8015.bin` (Android: `generate_firmware` cuts it out of the
kernelcache).
