# x-droid's Mesa driver for the A11 GPU

x-droid's own driver for the Apple A11 GPU (G10), as patches on the Mesa
tree LineageOS 23.2 builds (`MESA_REPO`/`MESA_COMMIT` in `pins.env`, Mesa
25.3.3). It is written from x-droid's own documentation of the A11
(`docs/G10-ISA.md`, `docs/GPU.md`) and Mesa's shared infrastructure (NIR,
gallium); no code of Mesa's Asahi driver is taken or adapted (why:
`docs/MESA-G10.md`). Commits carry `Generated-by: LLM`, as Mesa asks for
AI-written code.

**Status (2026-12-07):** 116 patches, `0001` to `0116`. The driver offers
OpenGL ES 3.0 on the phone, and LineageOS built with `GPU_STACK=xdroid`
renders with it. The last full test runs are of 2026-11-28 (local dEQP
runs, not a Khronos conformance submission): dEQP-GLES3 44570 pass and 0
fail, dEQP-GLES2 17051 pass and 0 fail, dEQP-EGL 1829 pass with 9 known
failures. The record of every patch, the results and the open points are
in `docs/MESA-G10.md`.

| Path | What |
| --- | --- |
| `patches/` | The series: a NIR compiler for the A11 (`src/xdroid/compiler`), a gallium driver (`src/gallium/drivers/xdroid`), their test tools, and two small changes to shared Mesa code (`0099`, `0116`) |
| `tests/t1.cl` | An OpenCL C test kernel that `build-mesa-mac.sh` compiles |

## The patches

| Patches | What they add |
| --- | --- |
| `0001`-`0019` | The compiler: NIR to A11 machine code. Compute kernels with control flow, 16-bit floats, registers up to r127 and spilling; vertex and fragment shaders; texture sampling; uniforms; varyings with their interpolation qualifiers. The test tool `xd_compile` |
| `0020`-`0023` | The gallium driver's first slices: buffers and compute jobs, clear and draw, rendering into the display's buffers (dma-buf import), a first texture. The test tools `xd-cl-run` and `xd-draw` |
| `0024`-`0047` | OpenGL ES 2.0 through st/mesa: vertex fetch, uniforms, varyings, blending, depth and stencil, textures and drawing into them, the 16-bit colour formats, primitive types, scissor, polygon offset, points, the built-ins, sin and cos, render targets up to 4096x4096 |
| `0048`-`0066` | What dEQP-GLES2 and Skia's GMs found: blending and discard inside control flow, conversions and booleans, depth textures, a CPU blit, fewer spills, one-byte render targets, at most 256K vertices in a pass, helper invocations. The debugging aids `XD_DEBUG_HANG` and `XD_DUMP_PASSES` |
| `0067`-`0070` | Android: the test tools only with `-Dtools=xdroid`, window surfaces and EGL images, CPU access to imported buffers, queued renders and native fences |
| `0071`-`0092` | OpenGL ES 3.0's features: uniform buffers, instancing, primitive restart, the texture and render-target formats, 2D array and 3D textures, depth and shadow textures, transform feedback, 16 varyings and 16 vertex attributes, gl_FragDepth, occlusion queries, derivatives, vertex-shader textures, anisotropic filtering, a disk shader cache, eight colour buffers, 2 and 4 samples |
| `0093`-`0110` | What the full dEQP-GLES3 runs found: end-of-tile stores for 16- and 32-bit components, blits as GL defines them, layered textures' mip levels, framebuffer fetch and KHR_blend_equation_advanced, multisampled depth, stencil, blending and coverage. `0099` is a fix in core Mesa (`GL_TEXTURE_IMMUTABLE_LEVELS` in OpenGL ES 3.0) |
| `0111`-`0114` | OpenGL ES 3.0 offered without a version override, EXT_clip_control, EXT_multisampled_render_to_texture, CPU mipmaps that wait for the GPU, more debugging output |
| `0115` | Performance: less CPU overhead, the hardware's instancing and primitive restart, blits on the GPU, faster uploads |
| `0116` | A change to Mesa's EGL (`egl/dri2`): sRGB configs for pbuffers, which dEQP-EGL's wide_color cases need |

A `0117` (multisampled 565, 4444 and 5551 buffers kept as 8-bit RGBA) was
written and withdrawn on 2026-11-28. The bug it was for, multisampled
RGB565 pbuffers, is open (`docs/GPU-DRIVER.md` K4n).

## Building

In the Android build, on the Linux build machine (`docs/ANDROID-BUILD.md`):

    GPU_STACK=xdroid scripts/build/build-lineage.sh

That applies `patches/` to LineageOS's `external/mesa` at `MESA_COMMIT` and
builds Mesa with the `xdroid` gallium driver. Without `GPU_STACK=xdroid`
the build uses ANGLE on SwiftShader.

For development and tests, on the Mac (Homebrew's llvm, lld,
spirv-llvm-translator, meson, ninja, python 3.12 and bison; each script's
header lists what it needs). The scripts are in `scripts/host/`:

| Command | What it builds |
| --- | --- |
| `build-mesa-mac.sh` | The patched tree in `.cache/mesa-lineage/src`, `xd_compile` for the Mac, and `tests/*.cl` |
| `build-mesa-phone.sh` | `xd-cl-run` and `xd-draw` for the phone (aarch64, static, musl) |
| `build-mesa-phone.sh gl` | Mesa's GL stack with the driver (EGL surfaceless, shared libraries, musl) and `gles-test` |
| `build-mesa-phone.sh ref` | The same GL stack with softpipe, Mesa's software rasterizer, as a reference |
| `build-deqp-phone.sh` | dEQP-GLES2, -GLES3 and -EGL, packed as `.cache/deqp/deqp.tar.gz` |
| `build-skia-phone.sh` | Skia's DM with its GMs, packed as `.cache/skia/skia-dm.tar.gz` |

Run `build-mesa-mac.sh` first: the other scripts build the tree it makes.
The dEQP and Skia builds need the `gl` build. `build-mesa-phone.sh`
discards ninja's output; when it stops, run
`ninja -C .cache/mesa-lineage/build-gl` (or `build-phone`, `build-ref`) to
see the error.

`build-mesa-mac.sh` also compiles the test kernel; its code can be read
with the disassembler:

    tools/re/g10dis.py .cache/mesa-lineage/tests/t_fma.bin

## Tests

Offline, on the Mac. Both compare x-droid's compiler with Apple's Metal
compiler (Xcode's, through `scripts/host/g10-compile.py`) in an emulator
(`tools/re/g10emu.py`); the second also needs `glslangValidator`:

    tools/re/g10test.py       # compute kernels
    tools/re/g10gfx.py        # vertex and fragment programs
    tools/re/g10gfx.py --mrt  # their colour attachments

On the phone, under Android, over adb (Google's platform-tools in
`.cache/platform-tools-dl`, or `ADB=` for another). `gl-android.sh` pushes
the `gl` build to `/data/local/tmp/gl` and runs a program there, next to
SurfaceFlinger and the apps, with no reboot:

    scripts/host/gl-android.sh .cache/mesa-lineage/build-gl/gles-test suite
    scripts/host/gl-android.sh .cache/mesa-lineage/build-gl/gles-test perf

`gles-test` (`tools/gles/gles-test.c`) is x-droid's own test program. Its
suites are named in its usage line and at the top of the file (`suite`,
`tex`, `prim`, `scissor`, `offset`, `uniforms`, `builtins`, `points`,
`limits`, `queries` and more).

dEQP under Android: push the package, unpack it and run a case list with
`tools/deqp/deqp-run.sh`, which is in the package. It restarts dEQP after
a case that crashes or hangs the GPU and writes `OUTDIR/results.txt` on
the phone:

    XD_GL_FILES=.cache/deqp/deqp.tar.gz scripts/host/gl-android.sh -- \
      'tar xzf deqp.tar.gz && sh deqp-run.sh gles3-main.txt /data/local/tmp/dq3'

The lists in the package are AOSP's must-pass lists: `gles2-main.txt`,
`gles3-main.txt` and `egl-main.txt`. With
`XD_PHONE_ENV="DEQP_CONFIG=rgba8888d24s8ms4"` before the command, dEQP
runs in the 4x multisampled config. The expected
dEQP-EGL failures are in `tools/deqp/egl-known-failures.txt`.
`tools/deqp/robustness-run.sh` runs the hang test, dEQP-EGL and a stress
run with several clients in one go.

On the phone's phase-1 Linux (the lab kernel, with the console server and
the USB network), `gles-phone.sh` does what `gl-android.sh` does under
Android. The other two run the compute test kernels and the lab's renders
through the driver (`gpu-draw-check.py` compares with images that an
earlier `gpu-graphics-check.sh` run fetched from the lab):

    scripts/host/gles-phone.sh .cache/mesa-lineage/build-gl/gles-test suite
    scripts/host/pvr-xdtests.py --gallium
    scripts/host/gpu-draw-check.py

dEQP and Skia on phase-1 Linux are described in `docs/MESA-G10.md`
("dEQP-GLES2", "Skia's GMs"). `tools/skia/dm-run.sh` runs Skia's GMs on
the phone and `tools/skia/dm-compare.py` compares the images.

## Changing the driver

Edit `.cache/mesa-lineage/src`, commit there (with the trailer), and
export with `git -C .cache/mesa-lineage/src format-patch --zero-commit -o
"$PWD/mesa/patches" base` (replacing the old files).

`build-mesa-mac.sh` resets that tree to `base` and applies `patches/`
again whenever the patch files changed. Work that is not committed and
exported is lost then.
