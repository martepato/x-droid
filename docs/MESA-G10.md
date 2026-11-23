# Mesa for the A11 GPU: our own driver

Phase 4 of `docs/GPU.md`: OpenGL ES for the A11 (Apple G10), so that
Android draws on the GPU instead of SwiftShader. **Decision (2026-11-23):
an independent driver, x-droid's own code**, built on Mesa's shared
infrastructure (NIR, gallium, EGL). It does not take or adapt code from
Mesa's Asahi driver (M1 and later): Mesa asks AI tools not to change that
code and the Asahi project's policy (<https://asahilinux.org/llm-policy/>)
rules out AI-written contributions to it, and this driver is written with
an AI assistant. Its design comes from our own A11 documentation
(`docs/G10-ISA.md`, `docs/GPU.md`, `docs/GPU-DRIVER.md`), the public
documentation of the M1 instruction set (Dougall Johnson's `applegpu`) and
Mesa's general interfaces. Hardware formats look the way the hardware
dictates; the code, its structure and design are ours. Commits to the Mesa
tree carry `Generated-by: LLM`, as Mesa asks for AI-written code.

## Where the code lives

- **Mesa tree:** LineageOS 23.2's `external/mesa` (Mesa 25.3.3, commit
  `5a6bb76`), so the driver goes into the Android build as patches
  (`android/patches/external/mesa/`). Development copy:
  `.cache/mesa-lineage/src` (git, tag `base`).
- **New directories only:** `src/xdroid/` (compiler and shared code) and
  `src/gallium/drivers/xdroid/` (the gallium driver), hooked in through
  Mesa's top-level build files (a `xdroid` gallium driver and tool choice).
- **Kernel side:** our A11 driver (`kernel/`), with a kernel interface of
  our own for this driver.

## The compiler (`src/xdroid/compiler`)

NIR in, A11 machine code out:

1. **NIR lowering** with Mesa's common passes (I/O to explicit addresses,
   64-bit address arithmetic, bit sizes the hardware has), then our own:
   uniforms (push constants, buffer addresses) in uniform registers;
   special registers (`get_sr`, numbers as `docs/G10-ISA.md`).
2. **Instruction selection** into a small IR of A11 operations (the
   instructions of `docs/G10-ISA.md`: fp32/fp16 ALU, integer ALU, compare-
   selects, moves, immediates, loads/stores, control flow).
3. **Register allocation:** sources address 64 halves (32 full registers)
   without the long forms' extension bits; the first allocator stays below
   that. Uniforms are not ALU sources on the A11: moves into registers.
4. **Scheduling and waits:** loads complete asynchronously (`wait`).
5. **Packing:** the encoder (`tools/re/g10enc.py` is the reference, its
   round trip reproduces 97.8 % of Apple's ALU instructions byte-exactly).
   Instructions whose encoding is the M1's (memory, tile, varying, texture,
   branch) follow the published M1 layouts (applegpu).

**Checked offline:** a test tool (`xd_compile`) compiles compute shaders
(GLSL -> SPIR-V -> NIR) to A11 code; `tools/re/g10dis.py` disassembles it
and the result is compared, in meaning, with Apple's compiler output for
the same shader (`scripts/host/g10-compile.py`).

## The graphics driver (`src/gallium/drivers/xdroid`)

Buffers and textures in GPU memory, the GPU's state (VDM/PPP control
streams and USC words, `docs/GPU.md` "Stream formats"), shader setup
(the preamble/state-load program, `docs/GPU.md`), draws, clears and blits,
the tile buffer's background and end-of-tile programs, fences. OpenGL ES
features as Android needs them (SurfaceFlinger's RenderEngine, Skia in
apps), not the whole API at once.

## Status

**Stage 1 started (2026-11-23):** `mesa/patches/0001` (1 357 lines) is the
compiler's first slice: straight-line compute kernels with kernel
arguments, the thread index, 64-bit address arithmetic, fp32 and integer
ALU, global loads and stores. `scripts/host/build-mesa-mac.sh` builds it and
compiles `mesa/tests/*.cl` (clang -> SPIR-V -> NIR -> A11). First result:
`t_fma` (`o[t] = fma(a[t + 64], 3.5, a[t])`) compiles to 80 bytes that
match Apple's compilation of the same kernel in meaning (Apple: 86 bytes,
the same instructions with a different schedule; the fma is the same
instruction, `ca .. .. 0c 04 .. 04 10`, apart from registers and Apple's
discard hints).

## Stages, each checked on the phone

1. **Compiler, offline:** compute shaders through `xd_compile`, compared
   with Apple's output.
2. **Compute on the phone** (phase-1 Linux, kexec loop): the kernel
   interface's buffers, VMs and compute submits on our driver; a compiled
   shader writes memory.
3. **Rendering:** a triangle, then the cube, through OpenGL ES on the
   display driver (phase-1 Linux).
4. **Android:** the driver in the LineageOS build (`TARGET_GRAPHICS :=
   mesa` with our gallium driver), the GPU driver in the Android kernel,
   buffers shared with the display through PRIME (minigbm,
   drm_hwcomposer).

## Build on the Mac

Homebrew's LLVM 23, meson, ninja, pkg-config, glslang (GLSL -> SPIR-V for
the test tool), and a Python 3.12 venv with mako (`.cache/mesa/venv`).
