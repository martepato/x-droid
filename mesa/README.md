# x-droid's Mesa driver for the A11 GPU

x-droid's own driver for the Apple A11 GPU (G10), as patches on the Mesa
tree LineageOS 23.2 builds (`MESA_REPO`/`MESA_COMMIT` in `pins.env`, Mesa
25.3.3). It is written from x-droid's own documentation of the A11
(`docs/G10-ISA.md`, `docs/GPU.md`) and Mesa's shared infrastructure (NIR,
gallium); no code of Mesa's Asahi driver is taken or adapted (why:
`docs/MESA-G10.md`). Commits carry `Generated-by: LLM`, as Mesa asks for
AI-written code.

| Path | What |
| --- | --- |
| `patches/0001` | The compiler (`src/xdroid/compiler`): NIR to A11 machine code for straight-line compute kernels, and its test tool `xd_compile` (`-Dtools=xdroid`) |
| `tests/*.cl` | OpenCL C test kernels |

Build and compile the tests on the Mac:

    scripts/host/build-mesa-mac.sh
    tools/re/g10dis.py .cache/mesa-lineage/tests/t_fma.bin

To change the driver: edit `.cache/mesa-lineage/src`, commit there (with the
trailer), and export with `git -C .cache/mesa-lineage/src format-patch
--zero-commit -o "$PWD/mesa/patches" base` (replacing the old files).
