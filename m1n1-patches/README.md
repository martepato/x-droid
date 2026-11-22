# Patches for m1n1

Applied in order by `scripts/build/build-bootchain.sh` (m1n1 step) on top of
the commit pinned in `pins.env` (`M1N1_COMMIT`, OrchardLinux/m1n1), with
`git am`; re-applied only when they or the commit change.

| Patch | What it adds |
| --- | --- |
| 0001 pass the rows hidden above the framebuffer | `x-droid,hidden-rows` on the framebuffer node: the rows `get_notchless_fb()` hides for the notch (90 on the iPhone X). The display still scans out the whole panel from there, so the GPU driver (`kernel/phase1-patches/0006`) renders the whole panel. |
