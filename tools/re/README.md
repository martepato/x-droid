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

Setup, once:

```
python3 -m venv .cache/re-venv
.cache/re-venv/bin/pip install capstone
```

Use from this directory, e.g.
`cd tools/re && ../../.cache/re-venv/bin/python -c "import fw; fw.dis(0x19318, 0x40)"`.
