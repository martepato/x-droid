# Patches for the phase 1 kernel

Applied in order by `scripts/build/build-bootchain.sh` (kernel step) on top
of the Hoolock commit pinned in `pins.env` (`LINUX_COMMIT`), with `git am`.
They are re-applied only when they or the commit change.

| Patch | What it adds |
| --- | --- |
| 0001 x-droid GPU coprocessor boot test | `drivers/soc/apple/xdroid-gfx-kf.c` and two device-tree nodes in `t8015.dtsi`: the GPU coprocessor's mailbox at `0x204d28000` (A7IOP V4 layout, `apple,t8015-asc-mailbox`) and a test node. Starts the GPU firmware (`firmware/apple/gfx-t8015.bin`, from `scripts/host/gpu-firmware.py`) and waits for the RTKit handshake. Idle unless booted with `xdroid_gfx_kf.enable=1`. See `docs/GPU.md`. |
| 0002 GPU endpoints, Fender power, RGX ID | After the handshake: starts the firmware's GPU endpoints (0x20, 0x21); with `xdroid_gfx_kf.fender_state=N` requests Fender power state N and, if reached, logs the first GPU core (RGX) registers. Adds the RGX window to the test node. |
| 0003 lab interface for the GPU init data | A 4 MiB heap and `/sys/kernel/debug/gfx-kf/` (`info`, `window`, `heap`, `cmd`): write words into the window and heap, send raw RTKit messages, request Fender states, restart the firmware without rebooting. Driven by `scripts/host/gpu-lab.py`. |
| 0004 patch the kept firmware image | Lab commands `fwpoke` (words into the image the next restart loads) and `fwreset`; `gpu-lab.py probe` uses them to plant crash checkpoints. |

The Android kernel has its own set in `kernel/android-patches/`.
