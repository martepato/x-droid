# Patches to LineageOS projects

`scripts/build/build-lineage.sh` applies `android/patches/<project path>/*.patch`
on top of each project's manifest revision. All of them are other people's
unmerged work that the device trees need; the snowcastle, libhardware,
minigbm and `device/mainline/generic` ones are ours. Projects that
`breakfast` fetches (external/minigbm-upstream) are patched right after it.

| Project | Patch | Needed for | Source |
| --- | --- | --- | --- |
| `device/apple/snowcastle` | 0001 D22/D221, extractor arguments, 7.2 config | D221 itself, see `docs/ANDROID-BUILD.md` | ours |
| `device/apple/snowcastle` | 0002 performance cores on D221 | Speed: snowcastle limits every cpuset to CPUs 0-3, which on the A11 are the slow cores. Opens the foreground cpusets to 0-5 when `ro.boot.x_droid_board=d221`, which our payload sets | ours |
| `device/apple/snowcastle` | 0003 optional DRM display | Display: `SNOWCASTLE_DISPLAY=drm` (set by the build script) builds minigbm and drm_hwcomposer instead of the framebuffer HALs, for x-droid's A11 display driver; on D221 both get `/dev/dri/card1`; minigbm built with its generic platform only (the bring-up default, every platform, includes Intel's x86-only code) | ours |
| `device/apple/snowcastle` | 0004 the A11 GPU driver | GPU: builds `kernel/powervr-t8015` as an external kernel module (`TARGET_KERNEL_EXT_MODULES`), loads it from `modules.load.normal` and sets `CONFIG_DRM_POWERVR=y` for the DRM helpers it needs. See `docs/ANDROID-GPU.md` | ours |
| `device/apple/snowcastle` | 0005 optional GLES on the A11's GPU | GPU: `SNOWCASTLE_GPU=xdroid` (`GPU_STACK=xdroid` in the build script) builds Mesa with x-droid's gallium driver (`mesa/patches`) in place of ANGLE on SwiftShader, with RenderEngine and HWUI on GL. Needs the DRM display | ours |
| `device/apple/snowcastle` | 0006 firmware built into the images | Runtime: the touch and GPU firmware the build puts into `prebuilts/firmware/` is served from `/vendor/firmware/` too, so it no longer depends on a folder in iOS's preboot volume. See `docs/TOUCH.md` | ours |
| `device/apple/snowcastle` | 0007 `generate_firmware` finds its toybox | Runtime: the boot-time firmware script called `toybox_vendor_bootstrap`, which is not on its `PATH` in LineageOS 23, so it extracted nothing | ours |
| `device/apple/snowcastle` | 0008 the foreground app on the performance cores | Speed: 0002 opened the cpusets, but the scheduler still kept the top app on the efficiency cores. A minimum utilization of 50 % for the top-app group moves it: a scrolling frame in Settings took 29 ms instead of 47 | ours |
| `device/apple/snowcastle` | 0009, 0012, 0014 the notch and rounded corners | Display: the sensor housing as the display cutout, the status bar's height and item positions, corner radius, as overlays enabled on D221 only. See `docs/ANDROID-BUILD.md` | ours |
| `device/apple/snowcastle` | 0010, 0011, 0013, 0014 the brightness slider | Display: the lights HAL may write the A11's backlight (0010), and the slider's range starts where the OLED panel responds (0011, 0013, the table in 0014). See `docs/ANDROID-BUILD.md` | ours |
| `device/apple/snowcastle` | 0015 Wi-Fi/Bluetooth firmware in the vendor image only | Size: the build puts the BCM4357B1's Wi-Fi and Bluetooth firmware (Apple's, from the IPSW, `scripts/host/brcm-firmware.py`; images with it must never be published) into `prebuilts/firmware/brcm/`. brcmfmac and hci_uart load from `vendor_dlkm`, so the boot and recovery ramdisks only take `prebuilts/firmware/apple/`; the vendor image keeps all of it. See `docs/WIFI.md`, `docs/BLUETOOTH.md` | ours |
| `device/apple/snowcastle` | 0016 thermal protection | Runtime: nothing throttled under sustained load (a dEQP run heated the battery to 54 C and the phone reset) and the framework found no thermal HAL. The thermal core, device-tree zones, step_wise, cpufreq/devfreq cooling and thermal netlink in `x-droid.config`; Linaro's thermal HAL (`hardware/linaro/libpm`, added to `lineage.dependencies`, `TARGET_THERMAL_HAL := linaro-libpm`) with `configs/thermal/thermal.json` for kernel patch 0016's zones. See `docs/POWER.md` | ours |
| `device/apple/snowcastle` | 0017 OpenGL ES 3.0 | GPU: `ro.opengles.version` 196608 instead of 131072, now that x-droid's Mesa driver offers OpenGL ES 3.0 by itself. See `docs/MESA-G10.md` | ours |
| `device/apple/snowcastle` | 0018 the die temperature zone | Runtime: `CONFIG_APPLE_T8015_THERMAL` for kernel patch 0017 (the A11's seven die sensors, `die-thermal` on the hottest: passive at 75 C, under iOS's 80 C die target) and the zone in `configs/thermal/thermal.json` (Light 80, Severe 95). See `docs/POWER.md` | ours |
| `device/apple/snowcastle` | 0019 standby on D221 | Runtime: the AOSP example audio HAL's primary output fails without an ALSA card, so audioserver's AudioMix wakelock held the phone awake after any sound; `ro.boot.audio.tinyalsa.ignore_output` (D221) makes it a real-time stub. `persist.vendor.xdroid.autosuspend=1` stops `suspend_blocker` (0 starts it); off by default (adb over USB drops in suspend). Loads kernel patch 0025's `rtc-xdroid-wake` for alarm wakes. See `docs/POWER.md` | ours |
| `device/apple/snowcastle` | 0020 CPU deep idle on D221 | Kernel config: `CONFIG_CPU_IDLE` and `CONFIG_ARM_APPLE_CPUIDLE`, so kernel patch 0026's power-down state is built; it registers only with m1n1's resume table (`x-droid.cpuidle=1`, added by `build-lineage.sh`). See `docs/POWER.md` | ours |
| `external/minigbm-upstream` | 0001 drop DRM master | D221 DRM display: the allocator opens the display driver's card node (it has no render node) and, starting before the composer, becomes DRM master; drm_hwcomposer's `drmSetMaster()` then fails and it runs headless (SurfaceFlinger: "Invalid present fence" every frame, the screen keeps the console). The allocator needs no master rights and drops them | ours |
| `hardware/libhardware` | framebuffer copy, row by row | D221 display: the stock software framebuffer path assumes an even panel width; at 1125 px every row shifts by one pixel and the picture is skewed diagonally | ours |
| `device/mainline/generic` | 0001 charger uevents do not keep first-stage ueventd running | Runtime: after mounting vendor, first-stage init waits for 5 s without uevents. A DCSD cable sometimes makes the SMC send three charger events every 6 s, and the boot stopped there until the cable was replugged. power_supply `change` uevents are still handled but no longer restart the wait | ours |
| `device/mainline/generic` | 0002 `mount_userdata=apfs_extents` | Runtime, opt-in (`USERDATA=apfs_extents` in the build script, or `payload-test.sh --set-bootarg androidboot.mount_userdata=apfs_extents`): `/data` on an ext4 image in its own APFS volume, mapped through dm-linear from its FIEMAP extents after checks at every boot; Linux never writes APFS, tmpfs is the fallback. `docs/STORAGE.md` | ours |
| `external/boringssl` | `//device` may use `libcrypto_static` | **Build.** Without it Soong stops at `generic_init_first_stage ... not visible to this module` | `device/mainline/generic`, `.patches/external/boringssl` |
| `system/core` | 0001 zram `max_comp_streams` | Runtime: zram swap fails to set up on kernels 6.15+, where that sysfs file is gone | LineageOS Gerrit 442536 |
| `system/core` | 0002 console boot mode | Runtime, only with `androidboot.mode=console` | Gerrit 471111, changed by us so that `exit` in the root console of a normal boot no longer restarts the boot sequence |
| `system/core` | 0003, 0004 pause on init failure | Runtime: `androidboot.init_fatal_pause=true`, which snowcastle's kernel command line sets, keeps a failed init on screen instead of rebooting | Gerrit 471112, 471113 |
| `packages/modules/Connectivity` | log instead of abort | Runtime on kernels 7.2+, asked for by the snowcastle README | Gerrit 494663 |

The `system/core` four and the boringssl one are the list in
`device/mainline/generic/docs/patches.md`. That document tells you to
`repopick` them, but every one of these Gerrit changes was abandoned in
August 2026, so they are kept here as files. Its other entries are for
graphics drivers (Mesa) and a kernel we do not build, and are left out.

When a patch stops applying after a `repo sync`, the build script says which
project; re-check it against the list above.
