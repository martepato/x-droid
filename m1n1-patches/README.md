# Patches for m1n1

Applied in order by `scripts/build/build-bootchain.sh` (m1n1 step) on top of
the commit pinned in `pins.env` (`M1N1_COMMIT`, OrchardLinux/m1n1), with
`git am`; re-applied only when they or the commit change.

| Patch | What it adds |
| --- | --- |
| 0001 pass the rows hidden above the framebuffer | `x-droid,hidden-rows` on the framebuffer node: the rows `get_notchless_fb()` hides for the notch (90 on the iPhone X). The display still scans out the whole panel from there, so the GPU driver (`kernel/phase1-patches/0006`) renders the whole panel. |
| 0002 park chosen CPUs in deep sleep before the kernel | With the payload variable `x-droid.park=<hex mask of CPU indices>`: those secondaries power down in m1n1's deep sleep before the kernel starts, and kboot leaves them out of the device tree. For measuring what powered-down cores save (`docs/POWER.md`, CPU deep idle step 1). Off by default. |
| 0003 resume table for cores that powered down | With the payload variable `x-droid.cpuidle=1`: `/chosen/x-droid,cpu-resume-table` (and `-entries`) gives the kernel one 128-byte slot per secondary core (MPIDR, resume entry, CYC_OVRD out of reset, resume count). An A7-A11 core that powered down restarts at m1n1's reset vector; if its slot holds an entry it gets m1n1's per-core setup (`init_cpu()`, quietly) and jumps to the entry at EL1 with the MMU off, as a PSCI resume enters `cpu_resume`. Off by default: without the variable nothing is published and every reset takes the old path. For the A11's power-down idle state (`kernel/android-patches` 0026, `docs/POWER.md`). Booted on the phone 2026-11-29; the Android build sets the variable by default (`CPUIDLE=1` in `scripts/build/build-lineage.sh`). |
