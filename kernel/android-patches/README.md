# Android patches for the kernel

Applied in order by `scripts/build/build-lineage.sh` on top of the kernel
commit pinned in `pins.env` (`ANDROID_LINUX_COMMIT`, OrchardLinux's tree). These
are the four patches the snowcastle device tree asks for; they are kept here
instead of downloaded because the upstream copies track a different mainline
and do not apply as-is.

| Patch | Why Android needs it | Source |
| --- | --- | --- |
| 0001 usb gadget uevent | USB (adb) state reporting to userspace | AOSP `kernel/common-patches`, `android-mainline`, at `95c6537fa2f9`; rebased by us onto Orchard's tree (see the note in the patch) |
| 0002 memfd-ashmem shim | Graphics buffers on the framebuffer path | same source, unchanged |
| 0003 shmem ioctl handler | same | same source, rebased by us onto 7.2+ (see the note in the patch) |
| 0004 selinux permissive | `androidboot.selinux=permissive` during bring-up | LineageOS `android_kernel_virt_virtio` `a723c1431987` |

When `ANDROID_LINUX_COMMIT` moves, re-check that all four still apply.
