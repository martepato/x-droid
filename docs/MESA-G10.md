# Mesa for the A11 GPU: the plan

Phase 4 of `docs/GPU.md`: OpenGL ES (and later Vulkan) for the A11, so that
Android draws on the GPU instead of SwiftShader. This document says what
carries over from Mesa's Asahi driver (Apple M1 and later, G13+), what
changes, and in which order the work can be checked on the phone. Status:
**a plan; the Mesa side is for a person to write (see Asahi's policy
below).** The groundwork is `docs/G10-ISA.md`
(the A11's instruction set) and the kernel driver of phase 3
(`docs/GPU-DRIVER.md`).

## Asahi's policy on AI-written code

Mesa's source tree (`AGENTS.md`) asks AI tools not to change
`src/asahi` and `src/gallium/drivers/asahi`, and points to the Asahi
project's policy: <https://asahilinux.org/llm-policy/>. The compiler and
driver changes below therefore have to be written by a person (or follow
whatever that policy allows); an AI assistant in this project does not
write them. What stays x-droid's own work and is not affected: the
instruction set's specification and tools (`docs/G10-ISA.md`,
`tools/re/g10*.py`, including the reference encoder the packer would
follow) and our kernel driver.

A Mesa build that compiles shaders with the unchanged Asahi compiler on the
Mac exists in `.cache/mesa` (not in git): Homebrew's LLVM 23,
spirv-llvm-translator, spirv-tools/-headers, libclc, meson, ninja and a
Python 3.12 venv with mako. `src/asahi/meson.build` visits `genxml` twice
when building `-Dtools=asahi` on macOS (the IOKit branch); the build there
was configured with a one-line local workaround, since reverted.

## Why Asahi's driver, not a new one

- **The instruction set** is the M1's family (`docs/G10-ISA.md`). Most of
  the fragment pipeline (varyings, textures, tile stores, pixel ordering),
  the jumps and the memory instructions are the A12's/M1's encodings,
  byte for byte or but one bit. The ALU instructions are re-packed, not
  re-designed: an A11 source byte is exactly the low 8 bits of a G13 source
  (register bits 5:0, hint 7:6: 1 register, 2 cache, 3 discard, 0
  immediate), the G13 size bits move to the instruction's byte 4, and the
  operation selectors use the M1's numbering (compare conditions, fp
  single-operand operations, bit-op truth tables, convert modes).
- **The control streams** (VDM, PPP state, USC words) follow the M1's
  formats with small differences (`docs/GPU.md`, "Stream formats").
- **The kernel interface** Mesa's Asahi driver uses (`drm/asahi`,
  `include/drm-uapi/asahi_drm.h`) describes work as control-register
  values (VDM stream base, ISP/ZLS state, background and end-of-tile
  programs, tile-buffer dimensions) that the kernel hands to the firmware.
  Our A11 driver already builds the A11 firmware's TA/3D commands from
  inputs of exactly that kind.

## The compiler (`src/asahi/compiler`)

Instruction selection, the IR, scheduling, register allocation and the NIR
passes stay. What changes:

| Piece | Change |
|---|---|
| `agx_pack.c` | A G10 packer next to the G13 one: the A11's header (D in bits 15:10, fp result size bit 8, cache bit 9), one-byte sources, the size and modifier byte (fp: A abs/neg/32 = bits 32-34, B 35-37, saturate 38; integer: D/A/B sizes in bits 33:32/35:34/37:36), the third and fourth sources in bytes 5 and 6, the A11 lengths. Memory and the A12-identical instructions reuse the G13 packing (memory with bit 44 cleared). |
| `agx_opcodes.py` | A G10 encoding column: opcode bytes and lengths from `tools/re/g10isa.py`'s `g10_len()`. |
| register allocation | A source addresses 64 halves (32 full registers): cap the allocator there. |
| uniforms | A11 ALU instructions take no uniform sources (Apple's compiler always moves uniforms into registers first): lower every uniform source (`agx_lower_uniform_sources.c` already does this for some instructions). |
| 64-bit | The A11 has a native 64-bit add (`agx_lower_64bit.c` can keep it). |

`tools/re/g10enc.py` is the reference: an encoder from semantic fields
whose round trip reproduces 97.8 % of the A11's ALU instructions byte for
byte; the G10 packer in Mesa follows it.

**Checked offline, before any phone work:** compile the corpus shaders
(`tools/re/g10-corpus`) with Mesa's compiler for the A11 and disassemble
both its output and Apple's with `tools/re/g10dis.py`; the instruction
sequences should match in meaning (not byte for byte: the two compilers
schedule and allocate differently).

## The kernel interface

Two ways:

1. **The Asahi UAPI on the A11** (preferred): our kernel driver implements
   `drm/asahi`'s ioctls (VM create/bind, GEM, queues, render and compute
   submits with syncobjs) and translates `drm_asahi_cmd_render` /
   `drm_asahi_cmd_compute` into the A11 firmware's commands, as the
   powervr-based driver does for its own job format today. Mesa's Asahi
   gallium driver (and later its Vulkan driver) then runs unchanged above
   the compiler, apart from a GPU generation check.
2. A new gallium driver on our powervr UAPI: more userspace to write, no
   reuse of Asahi's state emission.

Open for option 1: the A11 firmware's render command needs data the Asahi
UAPI does not carry (the tiler's parameter-manager heaps, region headers),
which the kernel would allocate itself, as our driver already does for
its version-1 render job.

## Order of work, each step checked on the phone

1. **G10 packer, offline:** compute shaders through Mesa's compiler,
   compared with Apple's (above).
2. **Compute on the phone** (phase-1 Linux, kexec loop): the Asahi UAPI's
   VM, GEM and compute submit on our driver; a Mesa-compiled compute shader
   writes memory.
3. **Rendering:** render submits, the background/end-of-tile programs, the
   VDM/PPP/USC stream differences; `kmscube` on the display driver.
4. **Android:** Mesa in the LineageOS build (`TARGET_GRAPHICS := mesa`),
   the GPU driver in the Android kernel (`kernel/android-patches`), buffers
   shared with the display through PRIME (minigbm, drm_hwcomposer).

Step 1 needs no phone; steps 2-3 use phase-1 Linux, where a new kernel is a
kexec away (no DFU).
