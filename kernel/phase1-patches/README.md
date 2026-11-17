# Patches for the phase 1 kernel

Applied in order by `scripts/build/build-bootchain.sh` (kernel step) on top
of the Hoolock commit pinned in `pins.env` (`LINUX_COMMIT`), with `git am`.
They are re-applied only when they or the commit change.

| Patch | What it adds |
| --- | --- |
| 0001 x-droid GPU coprocessor boot test | `drivers/soc/apple/xdroid-gfx-kf.c` and two device-tree nodes in `t8015.dtsi`: the GPU coprocessor's mailbox at `0x204d28000` (A7IOP V4 layout, `apple,t8015-asc-mailbox`) and a test node. Starts the GPU firmware (`firmware/apple/gfx-t8015.bin`, from `scripts/host/gpu-firmware.py`) and waits for the RTKit handshake. Idle unless booted with `xdroid_gfx_kf.enable=1`. See `docs/GPU.md`. |

The Android kernel has its own set in `kernel/android-patches/`.
