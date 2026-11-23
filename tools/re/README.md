# Reverse-engineering helpers (GPU bring-up)

Small Python modules for reading Apple's binaries while working out the
A11 GPU interface (`docs/GPU.md`). They contain no Apple code or data; the
binaries they read come from `scripts/host/ios-files.py`,
`scripts/host/gpu-firmware.py` and `scripts/host/ios-dyld.py` and stay in
`.cache/` (git-ignored).

| module | reads |
| --- | --- |
| `kc.py` | the iOS kernelcache (`.cache/ios/kernelcache.macho`): kexts, sections, arm64 disassembly |
| `fw.py` | the GPU firmware (`firmware/apple/gfx-t8015.bin`): Thumb-2 disassembly, cached instruction list |
| `dsc.py` | the dyld shared cache (`.cache/ios/dyld/`): images, address mapping, Mach-O sections |

A11 GPU instruction set (`docs/G10-ISA.md`) and x-droid's compiler
(`docs/MESA-G10.md`):

| module | does |
| --- | --- |
| `g10isa.py`, `g10fields.py`, `g10spec.py` | corpus of Apple-compiled kernels, instruction lengths, field statistics |
| `g10dis.py` | disassembler (`--check`: against the A12 listing) |
| `g10enc.py` | reference encoder (round trip over the corpus) |
| `g10emu.py` | emulator for the decoded subset: runs a compute kernel over threads on Python buffers |
| `g10test.py` | equivalence tests: each kernel written once, compiled by Apple (Metal) and by x-droid's compiler (OpenCL), both run in the emulator and checked against the same body compiled as host C |
| `g10gfx.py` | the same for render pipelines: each written in Metal (Apple) and Vulkan-style GLSL (ours), vertex outputs and fragment colours compared in the emulator |

Setup, once:

```
python3 -m venv .cache/re-venv
.cache/re-venv/bin/pip install capstone
```

Use from this directory, e.g.
`cd tools/re && ../../.cache/re-venv/bin/python -c "import fw; fw.dis(0x19318, 0x40)"`.
