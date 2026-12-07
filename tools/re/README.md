# Reverse-engineering helpers (GPU bring-up)

Small Python tools for reading Apple's binaries while working out the
A11 GPU interface (`docs/GPU.md`) and its shader instruction set
(`docs/G10-ISA.md`), and for testing x-droid's compiler against Apple's
(`docs/MESA-G10.md`). They contain no Apple code or data. The binaries
they read come from `scripts/host/ios-files.py`,
`scripts/host/gpu-firmware.py` and `scripts/host/ios-dyld.py` and stay in
`.cache/` and `firmware/` (both git-ignored).

**Status (2026-12-07):** every tool in this directory is listed below, one
line each, from its own description. The lists were last complete on
2026-11-23; the kernel and firmware helpers of 2026-11-18 to 2026-11-21,
`g10dis.py`, `g10enc.py`, `g10fields.py`, `g10spec.py`, `ds.py` and
`fbs.py` had no line of their own before.

## Apple's binaries

| module | reads |
| --- | --- |
| `kc.py` | the iOS kernelcache (`.cache/ios/kernelcache.macho`, the pinned 16.7.16 one; `XD_KC` selects another, e.g. the phone's own 16.1.1): kexts, segments, sections, arm64 disassembly |
| `kcls.py` | finds an IOKit class's vtable in the AGX kext: name string, OSMetaClass registration, metaclass vtable, alloc, instance vtable |
| `kflow.py` | linear dataflow over an arm64 kext function: for each store into one argument's object, the place in the other argument the value was loaded from |
| `copymap.py` | straight-line copies in an arm64 function: prints "dst+b <- src+a (size)" for each load from one register's object that is stored into another's |
| `kemu.py` | runs a kernelcache function under Unicorn on argument buffers; calls are skipped; only for straight-line copiers and builders |
| `fw.py` | the GPU firmware (`firmware/apple/gfx-t8015.bin`): Thumb-2 disassembly, cached instruction list |
| `regtrace.py` | symbolic sweep of a firmware SKU-op handler: which GPU registers it writes and where the values come from |
| `dsc.py` | the dyld shared cache (`.cache/ios/dyld/`): images, address mapping, Mach-O sections, arm64 disassembly |
| `ds.py` | `ds.g10p`, Apple's precompiled A11 driver shaders (`.cache/ios/AGXMetalA11.bundle/`): the records, and each record's code and metadata sections |
| `fbs.py` | schema-less FlatBuffer dumper, for the `__GPU_*` metadata sections of A11 GPU objects |

## A11 GPU instruction set and x-droid's compiler

`docs/G10-ISA.md` has the instruction set, `docs/MESA-G10.md` the
compiler. Apple's compiler runs on the Mac through
`scripts/host/g10-compile.py`; results are cached in `.cache/g10isa/` and
`.cache/g10test/`.

| module | does |
| --- | --- |
| `g10-corpus/` | the Metal sources of the corpus (`alu`, `fields`, `mem`, `render`, `wide`): compute kernels `k_*` and render pipelines `fs_*`, each isolating one operation |
| `g10isa.py` | compiles every corpus program with Apple's compiler for the A11 and the A12 and prints them side by side, the A12 side disassembled by applegpu; holds the instruction length function `g10_len` the other tools use |
| `g10fields.py` | finds the A11's operand fields: pairs A11 and A12 instructions and searches the A11 bits for each field applegpu decodes on the A12 side |
| `g10spec.py` | how complete the field table is: per instruction class, the bits that vary over the corpus and Apple's driver shaders and that no named field covers |
| `g10dis.py` | disassembler (`--check`: destination and register sources against applegpu's decoding of the A12 twin) |
| `g10enc.py` | reference encoder and parser for the ALU instructions, with a round trip over the corpus and Apple's driver shaders |
| `g10emu.py` | emulator for the decoded instructions: compute kernels, vertex and fragment programs, run in SIMD groups with the execution-mask stack, on Python buffers; raises an error on anything it does not know |
| `g10test.py` | equivalence tests for compute: each kernel written once, compiled by Apple (Metal) and by x-droid's compiler (OpenCL), both run in the emulator on the same inputs and checked against the same body compiled as host C |
| `g10gfx.py` | the same for render pipelines: each written in Metal (Apple) and Vulkan-style GLSL (ours); vertex outputs and the colours stored to the tile compared in the emulator; `--mrt` runs the cases with several colour attachments and formats (`docs/G10-TILE-STORES.md`) |

Setup, once:

```
python3 -m venv .cache/re-venv
.cache/re-venv/bin/pip install capstone unicorn
```

(`unicorn` is only for `kemu.py`.) `g10isa.py` and the tools built on it
also need Dougall Johnson's `applegpu` in `.cache/applegpu/`
(`docs/G10-ISA.md`), Xcode's Metal toolchain, and for our side
`xd_compile` (`scripts/host/build-mesa-mac.sh`).

Use from this directory, e.g.
`cd tools/re && ../../.cache/re-venv/bin/python -c "import fw; fw.dis(0x19318, 0x40)"`.
