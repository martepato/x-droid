# Android patches for the Hoolock kernel

Applied in order by `scripts/build/build-lineage.sh` on top of the kernel
commit pinned in `pins.env` (`LINUX_COMMIT`). These are the four patches the
snowcastle device tree asks for; they are kept here instead of downloaded
because the upstream copies track newer mainline and no longer apply as-is.

| Patch | Why Android needs it | Source |
| --- | --- | --- |
| 0001 usb gadget uevent | USB (adb) state reporting to userspace | AOSP `kernel/common-patches`, `android-mainline`, at `95c6537fa2f9` |
| 0002 memfd-ashmem shim | Graphics buffers on the framebuffer path | same |
| 0003 shmem ioctl handler | same | same, rebased onto 7.2 by us (see the note in the patch) |
| 0004 selinux permissive | `androidboot.selinux=permissive` during bring-up | LineageOS `android_kernel_virt_virtio` `a723c1431987` |

When `LINUX_COMMIT` moves, re-check that all four still apply.
