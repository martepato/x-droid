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

**Status (2026-12-07):** the driver offers OpenGL ES 3.0 with GLSL ES 3.00
on the phone, and Android's SurfaceFlinger and apps render with it
(`docs/ANDROID-GPU.md`). The patches are `mesa/patches` `0001` to `0116`;
a `0117` was written and withdrawn on 2026-11-28. The Mesa patches have
not changed since that day. The last full test runs are of 2026-11-28, on
the Android build's own images and GPU module ("The build with Mesa
0115/0116" below):

| suite | pass | fail | not supported |
| --- | --- | --- | --- |
| dEQP-GLES3 (44768 cases) | 44570 | 0 | 183 |
| dEQP-GLES2 (17165 cases) | 17051 | 0 | 110 |
| multisample cases in a 4x config (16 + 16) | 32 | 0 | 0 |
| dEQP-EGL | 1829 | 9 known | 1951 |
| Skia's GMs on the GPU | 945 images in one round, no crash or hang | | |

- **These are local runs, not a Khronos conformance submission.** The
  case lists are AOSP's must-pass lists, the ones Android's CTS runs.
- **How they run:** dEQP and `gles-test` go through the test build of
  Mesa with these patches (musl, EGL's surfaceless platform; dEQP on a
  256x256 pbuffer), started next to the running Android with
  `scripts/host/gl-android.sh`. Android's own EGL platform and its window
  surfaces are used by SurfaceFlinger and the apps, not by dEQP:
  dEQP-EGL's 1951 unsupported cases are window-system features.
- **The cases that neither pass nor fail** are warnings: 11 quality and 4
  compatibility warnings in dEQP-GLES3, 4 quality warnings in dEQP-GLES2.
- **The nine dEQP-EGL failures** (`tools/deqp/egl-known-failures.txt`) are
  eight multisampled RGB565 pbuffer cases, an open driver bug, and one
  pixmap error that belongs to the surfaceless test platform.
- **Every `gles-test` suite passes** (`tools/gles/gles-test.c`, x-droid's
  own tests).

## Open (2026-12-07)

What the driver does not do, gathered from the sections below and from
`docs/GPU-DRIVER.md`:

- **No Vulkan and no OpenGL ES 3.1.** Android's Vulkan stays SwiftShader
  on the CPU, and Skia was run on its GL backend only
  (`docs/ANDROID-GPU.md`).
- **Multisampled RGB565 pbuffers** (2 and 4 samples) come out wrong: the
  end-of-tile resolve averages the bytes the shader packed. A first fix
  (`0117`) was withdrawn, because it broke 10-bit and sRGB multisampled
  pbuffers and did not fix RGB565 (`docs/GPU-DRIVER.md` K4n).
- **Frame rate under Android:** the last frame rate on record is about
  43 frames per second while Settings scrolls (2026-11-25); 60 is not
  confirmed (`docs/ANDROID-GPU.md`).
- **Multisampled targets keep only their resolved image between passes**
  ("Performance", "Not done").
- **A render pass ends after 256K vertices' worth of vertex output.** The
  next pass loads the target; there are no partial renders.
- **GPU time per pass and per draw:** each draw loads its own state
  programs and constants, and the kernel runs one render at a time
  ("Performance", "Not done").
- **Primitive restart** outside strips and with 8-bit indices is split on
  the CPU. Indexed draws without restart do not use the hardware's index
  lists.
- **No scratch memory for render jobs:** a shader that would spill is
  refused. No shader of Skia's GMs has spilled since `0063`.
- **No reset reporting** (`GL_GUILTY_CONTEXT_RESET`). After a job of a
  process hung the GPU, the kernel refuses that process's later jobs. The
  kernel has no preemption between contexts (`docs/GPU-DRIVER.md` K4n).
- **Compute** stayed at the first slice (`0020`): OpenCL kernels through
  the test tool `xd-cl-run`, as synchronous jobs. There are no images and
  no rusticl.
- **Compressed textures** are st/mesa's decompress-on-upload fallback
  (measured for S3TC and ETC1 on 2026-11-24; no patch has added a
  compressed format since). iOS's texture words for ETC2, EAC and ASTC
  are captured in part (`docs/G10-CAPTURES-SET4.md` section 9) and not
  used.
- **Window surfaces exist for Android only** (`0068`). The test builds
  have no GBM platform.
- **Limits that stay**, reported by dEQP as not supported: 8 samples (the
  hardware has 2 and 4), separate depth and stencil buffers, multisampled
  32-bit float targets, more than 16 vertex attributes, multiview.

The sections below are the dated record, in the order the work was done.
A "not yet" in them is what was true on that section's date. Where later
work finished it, a note in brackets says so.

## Where the code lives

- **Mesa tree:** LineageOS 23.2's `external/mesa` (Mesa 25.3.3, commit
  `5a6bb76`), so the driver goes into the Android build as patches:
  `mesa/patches`, which `scripts/build/build-lineage.sh` applies to
  `external/mesa` when it is run with `GPU_STACK=xdroid`. Development
  copy: `.cache/mesa-lineage/src` (git, tag `base`).
- **New directories only:** `src/xdroid/` (compiler and shared code) and
  `src/gallium/drivers/xdroid/` (the gallium driver), hooked in through
  Mesa's top-level build files (a `xdroid` gallium driver and tool choice)
  and, since `0024`, the loader's driver table. Two later patches change
  shared Mesa code: `0099` (core Mesa, `texparam.c`) and `0116` (EGL,
  `egl_dri2.c`).
- **Kernel side:** the A11 driver `kernel/powervr-t8015`
  (`docs/GPU-DRIVER.md`). It keeps mainline powervr's UAPI and adds the
  A11's job submission.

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
   (Since `0007` up to 128 registers, since `0016` spilling to scratch
   memory; no driver path provides that memory yet, see "Open".)
4. **Scheduling and waits:** loads complete asynchronously (`wait`).
5. **Packing:** the encoder (`tools/re/g10enc.py` is the reference, its
   round trip reproduces 97.8 % of Apple's ALU instructions byte-exactly).
   Instructions whose encoding is the M1's (memory, tile, varying, texture,
   branch) follow the published M1 layouts (applegpu).

**Checked offline:** `tools/re/g10test.py` writes each test kernel once
(buffer types and a body in the C subset OpenCL C and Metal share) and
generates both languages. Apple's compiler compiles the Metal version for
the A11 (`scripts/host/g10-compile.py`), ours the OpenCL version (clang ->
SPIR-V -> `xd_compile`). An emulator for the decoded instructions
(`tools/re/g10emu.py`: registers, uniforms, ALU, compare-selects, bitfield
ops, converts, device loads and stores) runs both programs over 64 threads
on the same random inputs. The same body compiled as plain C on the Mac is
the reference, so a misread instruction shows up as "Apple != C" instead
of passing on both sides. Output buffers must match bit for bit, apart from
a stated ulp tolerance where Apple fuses into fma and we don't, or the
reverse.

**Vertex and fragment shaders (2026-11-23, `0008`):** `xd_compile
--stage vert|frag` takes Vulkan-style GLSL (glslang): buffer addresses and
small constants as push constants (uniforms, as Apple's pipelines),
buffer references for memory. Vertex: vertex_id preloaded in r5 (a pinned
register), outputs at the end, position in slots 0-3 and the varyings
packed in location order, the last output flagged. Fragment: each varying
read whole (`51`, the first in the 8-byte form, as Apple's code), the
colour pinned to r0-r3, then Apple's `wait_pix` pair and the tile store
(BGRA8Unorm). `tools/re/g10gfx.py` writes each pipeline in Metal and GLSL
and runs Apple's and our programs in the emulator: vertex outputs per slot
and fragment colours must match. **6 of 6 pipelines match** (colour
passthrough, constants, uv * colour, a select between two expressions,
a matrix from uniforms). `0009` adds discard (a keep variable, Apple's
flag value and sequence), the fragment position (x, y from the pixel
registers, z as a linear varying slot) and 16-bit colour output, with
Apple's per-pipeline fragment slot layout (w, z, varyings): **11 of 11
pipelines match**, among them discard inside nested ifs. `0010` adds
texture sampling (texture/sampler bindings as indices, implicit and
explicit LOD, bias, integer fetches, 1D/2D/3D/cube/2D arrays, packed
partial results, fp16 results) from the decoded instruction (`docs/G10-
ISA.md` "Textures"): **21 of 21 pipelines match**, 11 of them with
textures. `0011` completes them: shadow compares, constant offsets,
gradients (2D), gathers (with component, offset, compare), 2D arrays,
levels always in a register (Apple's mode 2 takes its level from a
uniform), size and level queries from a push-constant block the driver
fills (byte 64, 16 bytes per texture: width, height, depth/layers,
levels; since then at byte 256 for 16 textures, all 256 uniform halves
being reachable), and
coordinates and colours used in place instead of copied. **37 of 37
pipelines match**, 27 with textures; fragment programs are now close to
Apple's size (a texture sample: 38 bytes against 34). Not yet:
the driver's side (the
pipeline state for the varying layout, texture and sampler descriptors).
(Done since: the varying table in `0028`, textures and samplers in `0037`,
both below.)

`0012` adds the last texture forms: compare with an offset or a level,
gradients on 3D and cube textures, 3D offsets. **43 of 43 pipelines
match** (33 with textures). `0013` reaches all 256 uniform halves.
`0014` adds interpolation qualifiers (flat, noperspective, centroid,
sample), 16-bit and integer varyings, and Apple's slot layout rules for
them: **53 of 53 pipelines match**. `0015` fixes compare-selects with
immediates above 63 (their bits 7:6 were in the wrong fields, a mistake
the emulator shared, so no test could see it; Apple's code with three
different large immediates settled it) and lets compare-selects,
bit-field operations, conversions and multiplies use r32 and up.
`0016` spills when 128 registers are not enough: the value live at the
point allocation fails that lives longest goes to scratch memory, stored
after each definition and reloaded before each use, as Apple's scratch
accesses (bit 28); the binary reports its scratch size per thread for the
driver. spill160 (160 live values) matches; Apple spills far less (30
stores against our 113).

## The graphics driver (`src/gallium/drivers/xdroid`)

**First slice (2026-11-23, `0020`): buffers and compute, on the phone.**

- `xd_device.c`: powervr's UAPI (x-droid's kernel interface): the heaps
  from `DEV_QUERY` (general, USC code, and the PDS heap, the A11's state
  data heap at `0x17_0000_0000`), one GPU VM per screen, buffer objects
  CPU-mapped and placed with `util_vma_heap`, synchronous Apple compute
  jobs.
- `xd_screen.c`: buffer resources, compute caps (thread groups up to 512,
  64-bit addresses), our compiler's NIR options.
- `xd_context.c`: buffer maps, constant buffer 0 as the kernel arguments
  (argument byte B in uniform half B / 2, up to 128 bytes: one uniform
  load), `set_global_binding`, `create_compute_state` (`xd_preprocess_nir`
  + `xd_compile_nir` on NIR as `spirv_to_nir` gives it for OpenCL; kernels
  that would spill are refused), `launch_grid` with `pvr-compute`'s proven
  layout: the uniform block in the state data heap, a state program (`mov
  r0`, word offset; `mov r1`, 0; the indirect uniform load; the start word
  with the kernel's register chunks; stop) and a CDM stream with one
  launch. `XD_DEBUG=trace` prints each launch.
- `xd-cl-run` (test frontend): OpenCL kernels from SPIR-V through the
  driver. `scripts/host/build-mesa-phone.sh` builds it for the phone's
  phase-1 userland (aarch64, static, musl from Alpine's packages,
  Homebrew's clang); `scripts/host/pvr-xdtests.py --gallium` sends it with
  g10test's module and buffers and compares with the emulator.
- **On the phone: all 86 test kernels match the emulator through the
  gallium driver**, after one kernel fix the driver's buffer mapping
  between jobs exposed (the MMU's page-table caches, `docs/GPU-DRIVER.md`
  K4b, phase-1 patch 0034).
- Not yet: textures and images, shared memory, indirect dispatch, more
  than 128 bytes of arguments, asynchronous jobs and fences, rusticl's NIR
  (it lowers kernel inputs differently), loader integration (the DRM
  driver name, EGL). (Done since: the loader and EGL in `0024`. Renders
  are queued with fences since `0070`; compute jobs stay synchronous. The
  rest of this list is still open for compute.)

**Rendering, first slice (2026-11-23, `0021`): clear and draw, on the
phone.** `xd_draw.c`: a pass (a clear, then draws into colour buffer 0)
becomes one render job of the kernel interface (K2c-3: the kernel's tiler
and 3D commands clear the target and store it). The VDM stream, its PPP
state, the state programs and the varying blocks are the lab's (iOS's
words for these shader pairs; the kernel's `gfx_cube_draw()` is the same
in C):

- per draw: the vertex state (the vertex state program: push constants
  with uniform load `0x03`, the launch with the shader's register chunks,
  bit 36 for a vec4 varying as iOS sets it; output count 4 + varyings),
  seven PPP state blocks (varying components; `0xffff8002` with the
  fragment state program, whose push constants use load `0x17`, and the
  varying block; OUTPUT_SEL `(4 + n) << 24 | 0x10000`; ISP words; region
  clip and viewport from the target size; PPP_CTRL with the cull mode;
  `{0x20, 0}`), an index list without index buffer; then the PPP
  terminate and the stream terminate;
- gallium: vertex and fragment shader states through our compiler
  (Vulkan-style: push constants, buffer references, vertex pulling),
  rasterizer (cull mode: 1 culls clockwise triangles, the lab's case; 2
  and 3 by analogy, unchecked), framebuffer, clear, `draw_vbo`
  (non-indexed triangle lists), flush, linear BGRA8/BGRX8 render targets
  with `texture_map`;
- `xd-draw` + `scripts/host/gpu-draw-check.py`: the lab's modes rendered
  through the driver on the phone, compared with Apple's shaders' renders
  of the same mode from the lab (whose target is twiddled: Morton order, y
  bit first; the kernel's render job stores linearly). **All four are
  pixel-identical**: plain triangles (124 pixels), per-vertex colour, the
  cube with back faces culled (1267 pixels), and a pass with two draws.
- Not yet: other varying layouts (only none, or one of 2 or 4 floats: the
  blocks captured from iOS), textures and samplers, depth, blending,
  indexed and instanced draws, passes that keep the target's contents
  (the kernel's render job always clears), the GL/EGL frontend (st/mesa's
  NIR: uniforms, vertex attributes) and the loader. (All done since:
  `0023` to `0031` below, instancing in `0072` and `0115`.)

**On the screen (2026-11-23, `0022`):** `resource_from_handle` imports a
dma-buf with its pitch as a render target (PRIME on the powervr node, a
mapping in the screen's VM, no CPU mapping), so the driver renders into
the display's scanout buffers. `xd-draw show VCUBE.spv FCOL.spv SECONDS`
spins the lab's cube on the whole panel: two XRGB8888 dumb buffers of the
display's KMS driver (`h10p`, `/dev/dri/card1`) exported and imported, one
pass and one page flip per frame, deep blue background (the kernel's own
self-test cube is on white). On the phone: **1125x2436 at 60 frames per
second**, 2.1 ms per frame in the driver (1800 frames in 30 s);
confirmed on the glass: the six-coloured cube turning on deep blue.

**Textures, first slice (2026-11-23, `0023`):** one fragment texture,
square and power of two, RGBA8 stored twiddled (Morton order, y bit first,
as iOS uploads; other 8-bit RGBA orders converted on upload, transfers
through an untwiddled staging copy). The fragment state program loads the
texture state (`0x17` to destination `0x800`: format word `0x0344050a`,
width - 1 from bit 27, height - 1 from bit 41; bits 24-25 are 3 in every
descriptor, so iOS's `1b44050a 00000600` for 4x4 is exactly that) and the
sampler (`0x13` to `0x800`) before the launch; the PDS word carries the
resource counts (`0xffff8000 | ceil(uniform registers / 32) << 1 |
ceil(textures / 8) << 4 | ceil(samplers / 4) << 9`: `0xffff8212` for one
texture). Only the nearest/clamp sampler (`000e0000 00c00780`) is known;
other filters and wraps fall back to it with a warning.
`gpu-draw-check.py`'s texture mode (the lab's 4x4, uploaded linearly) is
**pixel-identical to Apple's**, 5 of 5 modes now; `xd-draw show-tex` spins
the cube with a 128x128 texture on the screen (`scripts/host/kernels/
vtexcube.vert`), confirmed on the glass (quadrants, checker, border and
diagonal in place on every face: the size fields hold beyond iOS's 4x4). Not yet: linear filtering and wrapping (the sampler
words), mipmaps, other sizes and formats, more than one texture.
(Done since: `0037`, "Textures" below.)

**OpenGL ES 2.0, first slice (2026-11-23, `0024`): on the phone.** Mesa's
GL stack (EGL on the surfaceless platform, GLES2, st/mesa, libgallium with
the driver) built as shared libraries for the phone's musl userland
(`scripts/host/build-mesa-phone.sh gl`, run with `scripts/host/
gles-phone.sh`):

- **Loader:** the render node's kernel driver is `powervr` (x-droid's
  Apple variant of powervr), so a `powervr` DRM driver descriptor creates
  the xdroid screen, which refuses anything but the A11's heaps.
- **Caps** for ES2 (graphics, NPOT textures, separate blend equations,
  GLSL ES 1.00, packed uniforms, 16 vertex buffers, triangle lists as the
  native primitive: Mesa converts the other modes), and the state hooks
  st/mesa calls (`xd_state.c`: blend, depth/stencil, scissors and so on
  are accepted, drawing stays opaque without depth), a stream uploader.
- **GL's NIR** (`xd_gl.c`): lowered IO turned back into variables (stray
  variable IO of internal shaders lowered first, dead derefs removed,
  outputs without a slot such as point size dropped), packed uniforms as
  push constants, vertex attributes pulled from their buffers (address and
  stride in the push constants, 32-bit float formats; one vertex shader
  variant per vertex layout).
- **Results:** `GL_RENDERER` "Apple A11 (G10)", `GL_VERSION` "OpenGL ES 2.0
  Mesa 25.3.3"; `glClear` + `glReadPixels` exact (`33 66 cc ff` everywhere
  for (0.2, 0.4, 0.8, 1)); a GLSL ES 1.00 triangle scene (the lab's plain
  vertices, attribute + constant colour) **pixel-identical to Apple's
  render** of the same vertices (`glReadPixels`' rows bottom-up).
- Debugging on the phone: `gles-test` prints the faulting pc and lr as
  library + file offset (add the code segment's address minus file offset,
  `llvm-readelf -l`, before `llvm-symbolizer`); `XD_DEBUG=trace,nir,prep`
  traces the driver.
- Not yet: everything listed for the draw path above, plus uniforms over
  128 bytes with the vertex attributes (one uniform load), integer and
  normalized vertex formats, `glDrawArrays` from a first vertex other than
  0, indexed draws, window surfaces (GBM/KMS) and Android. (Done since:
  vertex formats, first vertex and indexed draws in `0026`, uniforms in
  `0027`, Android's window surfaces in `0068`. A GBM platform is still
  not built.)

**GL on the screen (2026-11-23, `0025`):** the screen advertises dma-buf
import (`caps.dmabuf`), so EGL offers `EGL_EXT_image_dma_buf_import`;
`gles-test show` makes the display's two XRGB8888 dumb buffers EGL images,
binds them as framebuffer objects' colour buffers (`GL_OES_EGL_image`) and
flips between them. Draws now use GL's viewport when the frontend sets one
(the pbuffer triangle stays pixel-identical: st/mesa flips window-system
buffers itself); a framebuffer object keeps GL's bottom-up rows, so the
demo flips y in its projection and declares clockwise fronts. A GLSL
cube (position and colour attributes, an MVP uniform, one varying, back
faces culled) on the whole panel: **1125x2436 at 60 frames per second,
2.2 ms per frame in GL**, plum background; confirmed on the glass (the
right way up, all faces, back faces culled). Window surfaces of their own
(GBM, Android's) are the next platform step. (Android's are done since
`0068`, 2026-11-25: `docs/ANDROID-GPU.md`.)

**GL vertex fetch (2026-11-23, `0026`):** vertex pulling in full. Push
constants: a draw block (index buffer address, first vertex or index,
base vertex), then 16 bytes per attribute, then the uniforms. The vertex
is `vertex_id` + first, or the index read from the index buffer (8/16/32
bits; client indices uploaded) + base vertex: indexed draws without the
hardware's index lists (no vertex reuse yet). Attributes: floats 16/32,
integers 8/16/32 normalized, scaled or pure, any channel order (others
refused for vertex buffers, so u_vbuf translates them). The compiler
converts small integers through 32 bits (sign-extension as a shift
pair). `gles-test suite` on the phone: the GL cube (GLSL, uniform matrix,
two attributes, culling) is **pixel-identical to Apple's render** of the
lab's cube, and split draws from a first vertex, 8-bit buffer indices,
16-bit client indices, normalized short positions with byte colours are
all identical to it.

**GL uniforms up to 512 bytes per stage (2026-11-23, `0027`):** each
stage's constants go in with one uniform load per 32 words, the
destination (bit 9) counting 32-bit uniforms: iOS's
`addIndirectUniformDMA` (`0x209e9b35c`) advances it by each chunk's count
while the address moves 128 bytes. The resource-count words (the vertex
program's VDM word, the fragment program's PPP word) say ceil(words / 32)
in bits 1-3. 512 bytes is what the compiler's uniform operands reach
(half 255). Fragment uniforms had never run before: the driver loaded them
with opcode `0x17`, which fills texture state; `0x03` is the uniform load
in every stage (iOS's vertex programs; the end-of-tile program's clear
colour, while its image descriptor comes with `0x17` and sampler state
with `0x13`). The compiler takes GL's mediump conversions (`f2fmp`,
`i2imp`). `gles-test suite`: a 26-vec4 vertex uniform array (464 bytes of
push constants, four loads), a 24-vec4 fragment one (three loads), both,
highp, and a small mediump array, each with terms from every load that
cancel only when each lands where it belongs: all **identical to the
reference** cube. Still open: uniforms past 512 bytes and dynamically
indexed uniform arrays (from memory, not uniform registers). (Done since:
`0043` below; 8 KiB of uniforms in `0098`, uniform buffers in `0071`.)

**Several varyings (2026-11-23, `0028`):** the varying table decoded from
iOS's `ProgramVaryingTable::updateVaryingTable` (`0x209ef3e3c`) and
`fillVITBuffer` (`0x209ef47b8`): a header (bits 0-6 and 8-14: 1 + the
varying components), the position's w (`0x0c`), then one word per
varying: components - 1 (bits 0-1), shade model (bits 2-3: 3 smooth, a
flat varying's provoking vertex otherwise), perspective (bit 4),
coefficient register (bits 8-14) and slot (bits 16-22), both 1 + the
components before it. Three copies, one per provoking vertex. iOS's
one-vec4 and one-vec2 blocks come out of the formula word for word. The
PDS-state chunk's last word is the table's entry count: iOS's `2` with one
varying; with eight varyings a fixed 2 breaks the image (393 pixels) and
the count draws it right. The driver takes up to 8 smooth scalar or
vector varyings, matched by location between the stages. `gles-test
suite`: the cube's colour split into two vec2, float + vec2 + float,
float + vec3 and eight floats: all **identical to the reference**.

**Flat and noperspective varyings (2026-11-23, `0029`):** from iOS's
table code and Apple's metadata for a pipeline with all three kinds
(compiled on the Mac): a flat varying's word takes the provoking vertex
as its shade model and no perspective bit, a noperspective one shade 3
without it; no w entry without perspective varyings. Apple's compiler
groups the vertex outputs perspective, flat, noperspective; ours now
does too, and the table's source field points into that layout while the
fragment slots keep declaration order. The PPP varying word counts the
three kinds (bits 0-7, 8-15, 16-23; iOS's vertex variant). GL's
provoking vertex is the last: the PDS-state chunk points at the third
copy unless the rasterizer asks for the first. A GL vertex shader's
outputs carry no interpolation, so its variant key takes the fragment
shader's. **The flat read was wrong in the compiler**: it writes three
32-bit registers (the value in the third, the two below zeroed), and our
ascending reads zeroed each other; now a flat read defines all three, and
the emulator models the zeros. `scripts/host/gpu-vary-check.py` on the
phone: a quad with a flat colour is identical to the smooth render of
each triangle's last colour; a perspective triangle (w = 1, 4, 2) with a
value written noperspective and perspective and a flat pair matches the
references worked out on the Mac in all 1294 inner pixels (within 1/255;
the two interpolations differ by up to 82/255 there). OpenGL ES 2.0 has
no flat varyings, so GL itself waits for an ES 3 context; the GL suite
and the gallium renders are unchanged (all identical). Not yet: z read
with varyings (its table entry), centroid and per-sample varyings.
(Done since: z with varyings in `0043`, centroid varyings in `0079`, the
ES 3.0 context in `0111`. Per-sample varyings are still open.)

**Blending and depth (2026-11-23, `0030`):** as Orchard found on the A10,
the GPU has no blender: Apple's compiler appends the blend to the fragment
shader, which reads the tile's colour, and the draw is translucent (ISPA
pass type 1). The tile read, from Apple's compiled `[[color(0)]]`
shaders: `79 02 00 00 00 00 fa ff` (r0-r3 as fp32; `f8 ff` as halves into
r0l-r1h), the tile store's layout, after `wait_pix 00c2` and `08`, the
store then preceded by `wait_pix 04` alone. The compiler turns
`nir_lower_blend`'s framebuffer read into it (r0-r3 fixed, as Apple's; in
programs with control flow, where r0 is the mask counter, any register, as
Apple's r5 there: `0049`). GL fragment shaders get a variant per blend state (colour
buffer 0's equations, factors, colour mask, format; the blend constant
folded in when a factor uses it). Depth: the render job clears each
tile's depth to 1.0 (ISP_BGOBJDEPTH) and neither loads nor stores it, so
a depth buffer is tile memory: ISPA's compare mode (bits 17-19, Rogue's
order = gallium's `PIPE_FUNC_*`) and depth write (bit 21 disables), GL's
depth range in the viewport's z words (until now 0 and 1), depth formats
accepted as storage only. `gles-test suite` on the phone: the cube drawn
without culling under `GL_LESS` is **pixel-identical to the culled
reference**, `GL_GREATER` against the clear draws nothing, without the
test 591 pixels differ; a quad blended over the cube with source alpha /
one minus source alpha, one / one, a red-only colour mask and a constant
colour matches the blend computed on the CPU in every pixel (worst
0/255). Not yet: depth clears to values other than 1.0, a depth clear
between draws, depth kept across passes (load/store), stencil, logic
ops, the 16-bit tile read (packed, not exercised). (Done since: depth
clears and depth across passes in `0033`, stencil in `0034`, both below.
Nothing later records logic ops.)

**Blending inside control flow (2026-11-24, `0049`, `0050`):** Skia's
shaders branch and SurfaceFlinger blends, so a tile read must work in
programs with control flow:
- **The tile read and the colour's store take any register.** Apple's
  compiler, given a `[[color(0)]]` read inside a loop, reads into r5
  (`79 2a`) and stores from r5 (`09 2a`). Byte 1 is the register field,
  as in the discard instruction. Without control flow both stay in r0.
- **A discard in a blending shader becomes a flag**, set where the
  discard was, inside control flow too. The colour's store then selects
  the tile's colour where the flag is set. The hardware discard used
  before in control flow did nothing, because a translucent pass ignores
  it.
- **gl_FragCoord.z's varying slot is decided once** (`0050`). The driver
  decided from the unoptimized shader, where st/mesa's y flip reads all
  four gl_FragCoord components. The compiler decided again from each
  optimized variant. A shader with varyings that read gl_FragCoord.xy
  therefore read its first varying from z's slot. The driver now passes
  its decision to the compiler.

`gles-test builtins` checks blending, blending with discard, and a
colour mask, each in a program with a loop, against the CPU.

**Passes that continue the image (2026-11-23, `0031`, kernel `0035`):**
a pass that does not start with a clear asks the kernel to load the
target (`XD_RENDER_LOAD`; an older kernel refuses it and the driver
clears as before, once warned), so a frame split by a readback keeps
its pixels: `gles-test suite`'s two-pass cube equals the one-pass
reference. Uploads to a texture no recorded draw samples no longer end
the pass, so the tile's depth survives them (the depth-tested cube with
a `glTexSubImage2D` between its draws: one pass, identical). Depth still
does not survive a pass that does end: loading and storing it (ZLS)
needs an iOS capture of a depth load/store pass first (Orchard's A10
notes: iOS's ZLS words alone left stores incomplete). (Done since: `0033`
below.)

**Buffers rewritten between draws (2026-11-23, `0032`):** a pass runs
when it is flushed, reading vertex and index buffers at the addresses
recorded with each draw, and buffer maps never waited for it: a
`glBufferSubData` or `glBufferData` between two draws changed what the
first one drew (`gles-test suite`: 538 pixels of the cube missing). The
pass now keeps the buffers its draws read; writing one before the pass
ran gives the resource new storage (the old contents copied unless the
write discards all of it; `invalidate_resource` likewise), and the old
storage lives until the pass ran. No flush, so the tile's depth stays.
Both cases now equal the reference, each still one pass. Buffers over
8 MiB written partly mid-pass end the pass instead of being copied.

**Depth kept across passes (2026-11-23, `0033`, kernel `0036`):** a
depth resource is the render job's depth buffer (32-bit float tiles in
the store's Morton layout, whatever the GL format; its size from
`XD_DEPTH_SIZE`). Each pass stores it; a pass loads it unless the depth
was cleared since, and starts at the clear depth otherwise, so clears to
any depth work, and a depth-only clear between draws ends the pass (both
buffers carry over). `gles-test suite`: the depth-tested cube split by a
readback equals the culled reference (the trace: cleared and stored,
then loaded and stored), a clear to 0.0 lets nothing pass `GL_LESS`.
Debug: `XD_DEPTH_PAD=N` allocates N times the depth size, marked, and
the trace reports how far the store wrote.

**Stencil (2026-11-23, `0034`, kernel `0037`):** packed depth-stencil
formats get a stencil plane after the depth plane; each pass stores it
and loads it unless cleared since (clear values 0-255). The stencil state
becomes Rogue's ISPB per face (gallium's ops mapped to Rogue's order:
increment/decrement-wrap and invert differ), the reference in ISPA's low
byte, ISPCTL's two-sided bit. `gles-test suite`: a quad over the left half
writes 1 with colour writes off, the cube drawn where the stencil equals
1 matches the reference there and leaves the right half cleared, in one
pass and across two; `STENCIL_PROBE=1` draws the cube under each compare
function (all as expected). Full-screen depth-stencil frames complete.

**Depth buffers mapped page by page (2026-11-23, `0035`):** iOS's dense
depth textures turned out to be a mapping, not a register (`docs/
GPU-DRIVER.md` K4e): a depth buffer now reserves the Morton span in GPU
address space and backs only the 16 KiB pages the image touches (2x2
depth tile groups, 4x4 stencil tile groups), in row order in one buffer,
each mapped at its Morton place. Full-screen depth takes 11.5 MB instead
of 25.5 MB, as iOS's. On the phone: the suite all identical; full-screen
frames with depth and with depth-stencil, and at 360x780 and 500x333,
complete without faults (the hardware never touches the unmapped pages);
a full-screen frame whose second cube is tested against depth reloaded
from those pages is byte-identical to the one-pass frame, and differs
from the frame without the depth test (the cubes overlap).

**Textures (2026-11-23, `0037`):** OpenGL ES 2.0's texturing, from iOS's
words (`docs/GPU.md` "Textures and samplers decoded"):
- every sampled texture is twiddled, any size up to 4096 (the level padded
  to powers of two, the image state holding the real size), with its mip
  levels, in RGBA8 and its orders, RGBX, 565, 4444, 5551, L8, A8, LA8, R8
  and RG8 (the format's swizzle composed with the view's);
- samplers: nearest and linear filtering, mipmaps (nearest, linear), repeat,
  mirrored repeat, clamp to edge and to border, LOD clamps;
- up to 16 fragment textures and samplers (one load each, iOS's layout);
- cube maps;
- `glGenerateMipmap` on the CPU, as a box filter;
- texture copies (`resource_copy_region`) on the CPU through the maps;
- linear textures (render targets, imported buffers) sampled through the
  linear image state.

GL textures come from st/mesa with the render-target bind as well. The
driver twiddles them, except for the formats it can render into linearly
(BGRA8, the EGL pbuffer among them). Rendering into a twiddled texture is
refused with an error, because the render job stores linear images only so
far. The compiler takes a GL texture's unit from the instruction, as GL
shaders have no texture variables by then. `gles-test tex` checks 61 cases
pixel by pixel against sampling worked out on the CPU, all as expected:
- sizes 37x23, 32x8, 8x32, 64x64, 5x3 and 1x1;
- seven GL formats;
- three wrap pairs, power of two and not;
- linear magnification (within 1/255), and minification with each filter;
- explicit mip levels, nearest and trilinear;
- `glGenerateMipmap`;
- two textures with different samplers;
- eight units;
- every face of 8x8 and 64x64 cubes.

`XD_TEX_LINEAR=1` makes one-level textures linear: the same cases all as
expected. The measured correction was the sampler stride: 8 bytes, not 16.

**Drawing into textures (2026-11-23, `0038`, kernel `0039`):** a
framebuffer's texture level, or cube face, is the render target: its size
is the level's, its address the level's (and the face's), and the render
command says twiddled and RGBA8 or BGRA8. Every sampled texture is
twiddled now, the EGL pbuffer included. Renderbuffers and imported
buffers stay linear, now in RGBA8 too. Mapping the texture being drawn
into runs the pass first. Inside a level, the twiddle follows the level's
own padded size, corrected from the first slice: an explicit 5x17 chain's
levels 1 and 2 now sample right.

`gles-test tex` covers it: drawing into RGBA8 37x23, into 64x64 levels 1
and 2, into BGRA8 24x40 and into a cube face, each in one pass and in two
(the second loading). Each is read back and sampled into the window, 77
cases in all, all as expected. The GL suite runs on the twiddled pbuffer,
all identical. The full-screen demo frames are byte-identical to before.
Drawing into 565, 4444 and 5551 textures is still refused, since their
PBE and tile formats are not known yet. (Done the next day: `0039`
below.)

**Drawing into 565, 4444 and 5551 (2026-11-24, `0039`, kernel `0040`):**
B5G6R5, A4B4G4R4 (GL's 4444), A1B5G5R5 (GL's 5551) and B5G5R5A1 are render
targets, as textures (twiddled) and as renderbuffers (linear).
- **The kernel's end-of-tile store only copies bytes** (docs/GPU-DRIVER.md
  K4h). So the fragment shader packs the pixel and stores its two bytes as
  unorm8 values k / 255 through the ordinary 8-bit tile store, which is
  exact (`lower_pack16` in xd_gl.c, after nir_lower_blend).
- **Tile reads unpack** the two bytes (blending, colour masks).
- **The clear colour** is packed the same way.
- **A1B5G5R5 can be sampled** too: channel code `0x0d`, as iOS samples
  A1BGR5Unorm.
- **The compiler** converts an fp32 colour component stored among halves,
  instead of copying its low bits.

`gles-test tex` now has 95 cases, all as expected:
- gradients drawn into 565, 4444 and 5551 textures and into a linear 565
  renderbuffer, each in one pass and in two (the second loading);
- a 565 clear;
- blending onto 565.

They use 36x22, so no pixel meets a rounding tie (k + 0.5), where GL lets
either neighbour be right. `load-check` and `demo-shot` now use RGBA8
renderbuffers. Their GL_RGBA4 ones are real 4444 now and quantize to 4
bits, while the tests check loading, not formats. The demo frames match
their earlier md5s again.

**Primitive types, the scissor test, GL's clip volume (2026-11-24,
`0040`, kernel `0041`):**
- **Primitives.** GL's points, lines, line strips and loops, triangle
  strips and fans are set up as Mesa's PowerVR driver does: the VDM index
  list's topology (bits 8-11) and ISPA's object type (bits 28-31; points
  are 01UV sprites, lines are lines), one pixel wide (GLES 2's aliased
  minimum). A point draw's vertex shader gets a size of 1.0 stored after
  the varyings, which the PPP reads with OUTPUT_SEL bit 18. Draws with
  fewer vertices than one primitive are skipped. (Until `0042` the screen
  still advertised triangle lists only, so st/mesa converted strips, fans,
  line strips and loops into lists first and the tests below ran on that
  conversion. With the modes advertised they reach the GPU natively, as
  the driver trace shows, and pass the same tests.)
- **The scissor test.** Each draw's rectangle goes into a table in the
  stream's tail, which kernel patch 0041 hands to the render job. A
  rectangle used again keeps its entry. The draw's ISPDBSC word picks it
  and ISPCTL bit 16 turns it on. The maxima are exclusive and clamped to
  the target. Scissored glClears come from st/mesa as quads, since the
  driver has no `clear_scissored` cap.
- **GL's clip volume.** The hardware clips z to 0..w, as Vulkan does, but
  GL's range is -w..w, so geometry in the near half of the depth range
  vanished. st's scissored depth clear, a quad at z = -1, showed it.
  OpenGL vertex shaders now write (z + w) / 2, and the viewport's z
  offset becomes offset - scale with the scale doubled, so the depths
  stay the same.

On the phone:
- `gles-test prim`:
  - strips and fans are identical to the same triangles as a list, with
    and without culling;
  - lines are identical on GL's rule, and exactly one endpoint of each
    line is drawn (GL allows either);
  - line strips and loops are identical to lines;
  - points land on their pixels.
- `gles-test scissor`, all identical:
  - one scissored draw across a tile boundary;
  - three draws in one pass with two rectangles, then the test off;
  - scissored colour, depth and stencil clears;
  - a rectangle past the surface's edges, and an empty one;
  - quads at z = -0.5 and -0.999.
- The rest of the regression is unchanged: tex 95, suite, load-check,
  the demo frames' md5s, gpu-draw-check 5 of 5, vary-check.

**Polygon offset (2026-11-24, `0041`, kernel `0041`):** glPolygonOffset
through the depth-bias table, which kernel patch 0041 already passes to
the render job.
- **The table.** Each triangle draw with GL_POLYGON_OFFSET_FILL gets
  Rogue's 12-byte entry (constant, slope factor, clamp) in the stream's
  tail after the scissor table. ISPDBSC's high half picks it and ISPCTL
  bit 17 turns it on. An offset used again keeps its entry. Lines and
  points get no offset, as GLES specifies.
- **Units.** For 32-bit float depth, GL's units pass straight through:
  the hardware's step is 2^(e - 23), GL's r for float depth. 16-bit depth
  is tested as floats in the tile, so units are scaled by 512 and kept to
  at least 1, as in Mesa's PowerVR driver and Orchard's A10 notes. That
  way one unit still clears a 16-bit step after the depth was stored and
  loaded again.

`gles-test offset` passes all 13 cases on the phone:
- coplanar quads with no offset, with -1 units and with +1;
- the factor on flat quads (no effect) and on sloped ones, both signs;
- a quad 8 float steps behind, pulled in front with -32 and -9 units but
  not with -2 or -7;
- three offsets in one pass;
- 16-bit depth across a pass boundary with ±1 unit.

**GLES 2's gaps closed (2026-11-24, `0043`):**
- **Uniforms past the registers.** The G10 has 256 uniform halves (512
  bytes); GLES 2 promises 128 vec4 (2 KB) to vertex shaders. Each stage's
  uniforms now also go into a per-pass copy in memory (the stream's
  tail), whose address the shader gets pushed. Uniforms that fit stay
  pushed; the rest, and dynamically indexed arrays, are global loads
  (`xd_gl_uniform_layout`, `lower_uniform`). An index past the array is
  clamped inside the copy, so the GPU can't fault.
- **gl_FrontFacing.** It comes from sr62, 1 for back faces (Apple's
  `front_facing`). A per-draw push word swaps it when GL's front faces are
  the hardware's back (`front_ccw`) and forces it true for points and
  lines. Two-sided stencil needed no change: it follows glFrontFace in the
  default framebuffer, in FBOs and with GL_CW.
- **gl_PointCoord** is (0.5, 0.5). Points are one pixel, so that is GL's
  value exactly.
- **gl_FragCoord** never worked through GL: st/mesa asserted for lack of
  the coordinate caps. It is now a system value, origin upper-left with
  half-integer centres. **gl_FragCoord.z with varyings** gets the varying
  table's z entry and OUTPUT_SEL bit 21 (`docs/GPU.md` "varying block").
- **Discard** had only ever been checked offline. On the GPU, two things
  were wrong (`docs/G10-ISA.md` "discard"):
  - the keep flag is a sample mask, now `0xffff`;
  - the draw must be punch-through (pass type 2).
  In a blending shader the discard becomes a select of the tile's own
  colour (`discard_to_select`, Orchard's A10 fix for the translucent pass).
- **Integer division and remainder:** `nir_lower_idiv`, with `umul_high`
  as imadd's 64-bit product (Apple's mulhi) and iabs as imax(x, -x).
  `g10test.py` gains udiv, urem, sdiv and srem, all matching Apple's
  programs. A small-divisor case was left out: the emulator's model of
  Apple's reciprocal is one off there, so Apple's side can't be judged.
- **Already worked, now tested:** loops with `continue`, matrix and array
  varyings (st splits them), and colour masks on 565 and 4444.

On the phone:
- `gles-test uniforms`, 14 cases:
  - a 128-vec4 vertex array read at constant indices across the pushed
    and memory parts;
  - dynamic vertex indices, and an index far past the end (no fault);
  - a mat4 array picked per draw;
  - a 64-vec4 fragment array summed in a loop with an index.
- `gles-test builtins`:
  - gl_FrontFacing with both windings, GL_CCW and GL_CW, in the default
    framebuffer and an FBO, plus points and lines;
  - two-sided stencil;
  - continue;
  - discard with blending, from a varying, and with depth (no depth
    written where discarded);
  - gl_FragCoord.xy, and .z with one and with eight varyings;
  - mat2 and vec3[2] varyings;
  - gl_PointCoord;
  - colour masks on 565 and 4444.

**Render targets up to 4096x4096 (2026-11-24, `0047`, kernel `0044`,
`0046`):** the size check follows the kernel's new 4096 cap. Depth and
stencil tiles use the texture twiddle's order (`xd_zs_tile`), not a Morton
square; `docs/GPU-DRIVER.md` K4j has the derivation. The depth buffer maps
exactly the pages its tiles land in, for any shape.

`gles-test limits` checks six target sizes up to 4096x4096. Each draw is
depth-tested, and the depth has to survive a pass boundary. All pass, so
the last GLES 2 gap is closed: every GLES 2.0 limit is met, and GL's
advertised sizes all render.

**GLES 2's limits checked (2026-11-24, `0046`):** `gles-test limits` prints
every limit GLES 2.0 defines against the spec's minimum, the shader
precisions, and the GL and EGL extension lists, then checks varying
packing and render targets at the sizes Android uses. On the phone:
- **Every limit meets the minimum** once `GL_SUBPIXEL_BITS` reports 4
  (`0046`; it read 0). A few examples: 10 vertex attributes, 256 vertex
  and 255 fragment uniform vectors, 8 varyings, 16 textures, 4096-pixel
  textures, highp float and int in both stages.
- **Varying packing works:** 12 float varyings fit the 8 vec4 slots.
- **Compressed textures:** S3TC and ETC1 are st/mesa's decompress-on-upload
  fallback to RGBA8. They work, at the memory cost of RGBA8.
- **Render targets wider than 1152 or taller than 2464 were dropped**
  ("larger than the kernel's 1152x2464"), while GL advertised 4096: a
  landscape 2436x1125 target and a 2048x2048 atlas both failed. Fixed
  since by kernel `0044` and `0046` and Mesa `0047` (above).

**sin, cos and 16-bit selects (2026-11-24, `0045`):** found by the
showcase demo (below), whose shaders failed to compile.
- **sin and cos** reduce the angle to quadrants, 4·fract(x / τ), with
  cos's quarter turn added in one exact fma as Apple does (a split
  multiply-add was 47 ulp off). Then come `sin_pt_1` and `sin_pt_2`
  (single-operand fp functions `a` and `e`, Apple's bytes `54`/`74`) and
  a multiply, the sequence Apple's compiler emits for sin() and Asahi's
  for the M1.
- **16-bit selects:** the hardware's 16-bit compare-selects take fp
  comparisons only. A mediump select on any other condition (e.g.
  gl_FrontFacing ? a : b) is widened to 32 bits and narrowed after, which
  is bit-exact. b2f16 and b2i16 come from their 32-bit forms.
- `g10test.py` gains fsin and fcos, within 2 ulp of Apple's programs. The
  emulator models `sin_pt_1` as the quadrant fold and `sin_pt_2` as the
  sinc, applegpu's description.

**The showcase (`gles-test showcase SECONDS`):** ten animated panels on
the panel's full 1125x2436, through the KMS path (dma-buf scanout
buffers, page flips). Each panel exercises one group of features:
1. a lit, textured cube: mipmaps, trilinear filtering, depth, culling;
2. render-to-texture into RGB565 (a triangle fan and scissored clears),
   shown on a spinning quad;
3. 1500 particles: per-vertex gl_PointSize, gl_PointCoord, discard,
   additive blending;
4. a stencil mask splitting a Julia set from line loops;
5. a solid cube with polygon offset under indexed line edges, and a line
   strip;
6. gl_FrontFacing on an open tube (a triangle strip);
7. 60 quads from a 1920-byte uniform array, dynamically indexed;
8. a Julia set: loops with break and continue, integer division;
9. intersecting planes shaded by gl_FragCoord.z;
10. alpha, additive and multiplicative blending over scissored clears.

`gles-test showcase-shot OUT [T W H]` renders one frame offscreen and
reads it back; with `SC_FRAMES=n` it also times n frames. Offscreen on the
phone every panel renders as designed, at 8.0 ms per full-screen frame
(124 frames/s). The on-screen run waits for someone to watch it.

**Point sizes and gl_PointCoord (2026-11-24, `0044`):** particles.
- **gl_PointSize** reaches the PPP: it is stored after the varyings, as
  OUTPUT_SEL bit 18 tells the PPP. The vertex shader clamps it to 1..511,
  Mesa's PowerVR driver's range, which the screen now advertises
  (`GL_ALIASED_POINT_SIZE_RANGE` 1..511). A shader that writes none draws
  1-pixel points.
- **gl_PointCoord** is the sprite's own coordinate. The varying table gets
  iOS's point-sprite entry (`0x4d | slot << 16`: two components, smooth,
  bit 6, no coefficient register; the header's slot count + 2;
  `updateVaryingTable`'s type 5, PowerVR's `pointsprite` DOUTI). It sits
  in two slots after the varyings, which the compiler reads without
  perspective. The table is built for it even when there are no other
  varyings.
- **Orientation.** Points are SPRITE_01UV (4) or SPRITE_10UV (2) as
  st/mesa's `sprite_coord_mode` asks, so (0, 0) is GL's top left in the
  default framebuffer and in FBOs.

`gles-test points` on the phone, all identical to GL's rule worked out on
the CPU (the pixels whose centres lie in the size-by-size square around
the point):
- sizes 1, 2, 3, 4, 7, 8, 16 and 31, odd ones on pixel centres and even
  ones on corners;
- four sizes in one draw;
- size 0 drawn as 1, and size 1000 clamped to cover the surface;
- gl_PointCoord across a 16-pixel point in the default framebuffer and in
  an FBO.

**16-bit depth (2026-11-23, `0036`, kernel `0038`):** Z16 resources are
stored as 16-bit unorm instead of 32-bit float: half the size
(`XD_DEPTH16_SIZE`), the clear depth an integer, the render job told by
`XD_RENDER_DEPTH_16`. A 16 KiB page holds 2x4 tiles of 2 KiB (64x128
pixels), so the mapping takes the group's Morton index with the x bit
first; 5.9 MB at full screen. The `XD_DEPTH_PAD` trace now compares the
pages written with the pages mapped (equal at full screen) and prints the
16-bit values' range. On the phone: `gles-test suite` gains three cases in
a framebuffer with a `GL_DEPTH_COMPONENT16` renderbuffer (the unculled
cube, depth across two passes, and a clear depth hiding about half the
cube, which differs from the 32-bit default framebuffer by one boundary
pixel); all identical. The full-screen demo frame (16-bit depth) with its
second cube tested against reloaded depth is byte-identical to the
one-pass frame and differs from the frame without depth; the 32-bit
depth-stencil frame is byte-identical to it too.

Next, for OpenGL ES: the GPU's state (VDM/PPP control
streams and USC words, `docs/GPU.md` "Stream formats"), shader setup
(the preamble/state-load program, `docs/GPU.md`), draws, clears and blits,
the tile buffer's background and end-of-tile programs, fences. OpenGL ES
features as Android needs them (SurfaceFlinger's RenderEngine, Skia in
apps), not the whole API at once. (This paragraph is from 2026-11-23,
before the graphics driver. All of it is done since: the sections above,
fences in `0070`, the background and end-of-tile programs in `0091` and
`0092`.)

## The compiler's first stages (2026-11-23)

The state today is in the status at the top of this file.

**Stage 1 started (2026-11-23):** `mesa/patches/0001` (the first slice:
straight-line compute kernels, kernel arguments, the thread index, 64-bit
address arithmetic, fp32 and integer ALU, global loads and stores) and
`0002` (compare-selects with folded comparisons, min/max, shifts as
bitfield insert/extract and arithmetic shift, conversions, fneg/fabs as
source modifiers, 8/16-bit memory, vector loads and stores).
`scripts/host/build-mesa-mac.sh` builds `xd_compile`.

`0003` adds structured control flow: if/else, loops, break and continue,
using the A11's execution-mask stack (`docs/G10-ISA.md` "Control flow").
`0004` fixes two encodings the phone showed wrong (below). `0005`
coalesces the copies around variables (loops 12-22 % smaller, `loop` 176
bytes against Apple's 174) and folds constants as Apple does (a constant
on the left of a comparison, x * 3 as x + (x << 1)). `0006` copies
registers with iadd and adds 16-bit floats.
NIR's phis become variables (`nir_convert_from_ssa`). Register allocation
works on live intervals that cover whole loops when a value is live around
the back edge. Values copied into registers (uniforms, special registers,
constants) are reused only in the region they were made in or in regions
nested inside it, because a copy made in one branch does not exist for the
threads that ran the other.

**Equivalence tests: all pass** offline (74 since 0006) (`tools/re/g10test.py`): fp32
arithmetic, immediates, min/max, compare-selects, saturate, floor/rcp/
rsqrt/log2/exp2, integer add/sub/mul/mad, bit ops, shifts by constants
and registers, signed and unsigned compares, int <-> float conversions,
8/16-bit loads and stores, float4 loads and stores, dot products, bitfield
extract and insert, and control flow that diverges within a SIMD group:
if/else with stores on both sides, nested ifs, loops with per-thread trip
counts, an fp-condition while, a break inside an if. The emulator runs
32-thread SIMD groups in lockstep with the M1's mask semantics, and
registers start with junk, so a read before a write fails the test.
Building the tests corrected the emulator several times. fma's third
source keeps an immediate's bits 7:6 in bits 63:62. The long iadd keeps
B's in bits 61:60: Apple encodes +1000 as `250 << 2`. The convert
instruction's 32-bit destination is byte 4 bit 0, not header bit 8. The fp
mask instructions are 6 bytes. `0007` goes past r31: up to 128
registers, through the operand extension bits (`docs/G10-ISA.md`
"Registers above r31") of the forms that have them (fp ALU, fmadd, bit
ops, the long iadd, loads and stores); values touched by other forms stay
in r0-r31, and the low registers are tried first. `0017` makes it
frugal: a middle pass lets values that may live high take low registers
only where enough stay free for those that must live low (regs48 from 184
halves to the 124 its instruction order needs), and NIR's pressure-aware
scheduler (threshold 24, the best of those measured) brings loads next to
their uses: isel40 162 -> 64 halves, bf40 178 -> 38, mad40 126 -> 60, and
spill160 no longer spills (Apple's code still does). regs48 needs 132
halves against Apple's 100.

**Stage 2 (2026-11-23):** `gpu-lab.py try --job xdtest` runs one
of `g10test.py`'s kernels on the phone's GPU through the lab path that
already runs Apple-compiled kernels (`docs/GPU.md`, lab session 13). The
binary comes from our compiler (`XD_TEST_APPLE=1`: Apple's). The kernel's
buffers sit in the output page at +0x1000 per buffer, and the state program
loads their addresses into uniforms 2i/2i+1. The job uses 64 threads and 8
register chunks. After the run the output buffer is compared with what the
emulator computes for the same binary and inputs.
`scripts/host/gpu-xdtests.sh` runs the whole list (lab boot arguments:
`xdroid_gfx_kf.enable=1 xdroid_gfx_kf.fender_state=1 cma=160M`).

**On the phone (2026-11-23): our compiler's code runs on the A11's GPU.**
First run, all 63 kernels: 49 matched the emulator bit for bit. The other
14 showed three things the emulator had wrong, each confirmed by running
Apple's binary of the same kernel:

- Every kernel with real control flow (8) never completed: the job's
  completion markers stayed unwritten and so did the output. The
  execution-mask counter is all of r0, not r0l. We zeroed r0l only, and
  the leftover bits in r0h kept every thread off after the first mask
  instruction, so no thread reached `stop`. Apple zeroes r0 as 32 bits.
  The same binary with that one instruction changed (`d2`/`52` 6-byte
  form) matches on the GPU.
- `t + 64` added 0 (t_fma, vec4): the 6-byte iadd has no immediate bits
  7:6 (`docs/G10-ISA.md`). Immediates above 63 now take the long form.
- rcp, rsqrt, log2 and exp2 are within 2 ulp of the exact values the
  emulator computes; Apple's binaries give the same GPU values as ours.
  These tests take a GPU-only tolerance (`hw_ulp`).

`mesa/patches/0004` fixes the compiler. The emulator now reads the mask
counter as 32 bits, treats a `stop` with threads still off as an error
(the GPU's hang), and reads no immediate bits from a short iadd, so
the offline tests catch all three.

Second run, with 0004 and 0005 (copy coalescing): 58 of 63. The five
others (vec4 and four loops) all had register copies, and the x2-class
register move we used for them is not a copy on the GPU (Apple never uses
it). `0006` copies with `iadd d, s, #0`, and the emulator rejects the old
form. **With 0006 all 74 kernels match on the GPU in one run** (the 63
and 11 new fp16 kernels: 16-bit float arithmetic, compares, conversions,
a half loop), bit for bit apart from the 2-ulp transcendentals.

## Checking on the phone (run 2026-11-23)

Before the driver work, one phone session checks the compiler's code on
the GPU, so that a driver problem is never an encoding problem:

```
scripts/host/phone-session.sh prepare    # offline: build, every offline check, boot payload
CONSOLE=agent scripts/host/boot.sh       # DFU, the lab's arguments (cma=160M nr_cpus=1)
scripts/host/phone-session.sh run        # 86 kernels, 4 renders; report in logs/
```

- **Compute** (`gpu-xdtests.sh`): all 86 `g10test.py` kernels through the
  lab's `xdtest` job, the GPU's output against the emulator's. Kernels
  with buffers over a page (the register-heavy ones, up to 40 KiB) get
  heap pages of their own mapped after the stream page. Covers the
  compare-select fix, r32 and up, fp16, every ALU form; spilling only if
  a kernel spills (none does now: scratch memory needs driver setup).
- **Graphics** (`gpu-graphics-check.sh`): the lab's four render modes
  (plain, per-vertex colour, texture, cube), each drawn with Apple's
  compiled shaders and with ours (`XD_DRAW_OURS=1`: the GLSL twins in
  `scripts/host/kernels/*.vert|frag`, `build-lab-shaders.sh`), the same
  state and data otherwise; the two 64x64 render targets must be
  identical. Covers vertex inputs and outputs, varyings, texture
  sampling, the tile store. Our vbuf and vtex vertex mains are byte-size
  Apple's (54, 62 bytes); the cube's indexed matrix and 28-byte vertices
  use the 64-bit multiply-add (`0018`).
- **Offline beforehand** (`gpu-lab-verify.py`): every job's memory image
  is walked through our GPU page tables: kernel code in the shader page,
  buffer addresses in the uniform block, every input byte at its address;
  for the renders, our mains where the launch words point, nothing else
  changed, and in the emulator our mains give Apple's vertex outputs on
  the job's own data and Apple's tile values.

Not covered until the driver: spilling (scratch memory; no test kernel
spills since `0017`), textures beyond the lab's 4x4 RGBA8, the other
render-target formats. (Done since, through the driver: textures in
`0037` and `0075`, render-target formats in `0039`, `0062`, `0076` and
`0092`. Scratch memory is still open.)

**Result on the phone (2026-11-23):**

- **Compute: 85 of 86 kernels match the emulator** on the GPU, the
  r32-and-up kernels (regs48, sel40, mad40, ...) and the compare-select
  immediates included. The one miss, `spill160`, read back zeros. It was
  put down to missing scratch memory, wrongly: it no longer spills since
  `0017`, and through the driver it matches (stage 2 below); the lab-side
  cause is not looked into.
- **Graphics: all four render modes pixel-identical** to Apple's shaders
  (plain, per-vertex colour, texture, cube with depth and culling), after
  one fix the GPU found: the colour mode first differed in 13 of 124
  pixels, each one unit in one channel, ours higher. Apple reads an input
  used only as fp16 straight into halves (`51 00 01 80`), so the
  interpolator rounds to fp16; ours read 32 bits and converted, which
  rounds differently in borderline cases. `0019` folds such reads; the
  fragment program is now Apple's byte for byte (26 bytes).

## dEQP-GLES2 (2026-11-24)

Khronos's conformance tests, the ones Android's CTS runs, built for
phase-1 Linux and run on the phone against the AOSP must-pass list
(17165 cases).

(Latest result, 2026-11-28, with the driver offering OpenGL ES 3.0: 17051
pass, 0 fail, 110 not supported, 4 quality warnings; the six cube-map
failures below are gone. See "OpenGL ES 3.0 without the override" and
"The build with Mesa 0115/0116". The runs since 2026-11-26 are under
Android, with `scripts/host/gl-android.sh` in place of `gles-phone.sh`.
The same build and runner cover dEQP-GLES3 (`gles3-main.txt`) and
dEQP-EGL (`egl-main.txt`).)
- **Build:** `scripts/host/build-deqp-phone.sh` (VK-GL-CTS
  `opengl-es-cts-3.2.14.1`, surfaceless EGL target, aarch64 musl,
  linked against `build-mesa-phone.sh gl`; `tools/deqp/cts-gles-only.patch`
  leaves the Vulkan and OpenGL CTS modules out). It writes
  `.cache/deqp/deqp.tar.gz`.
- **Run:** send the tarball with the GL stack, unpack it in `/tmp/gl`,
  then `sh deqp-run.sh gles2-main.txt OUTDIR` on the phone:

  ```
  XD_GL_FILES=.cache/deqp/deqp.tar.gz scripts/host/gles-phone.sh .cache/mesa-lineage/build-gl/gles-test uniforms
  python3 scripts/host/console.py run "cd /tmp/gl && tar xzf deqp.tar.gz && LD_PRELOAD=/tmp/gl/crashtrace.so sh deqp-run.sh gles2-main.txt /tmp/dq"
  ```

  `tools/deqp/deqp-run.sh` restarts after a case that crashes (Crash)
  and after one that hangs the GPU (GpuHang: the kernel then refuses
  that process every job, K4k). Results go to `OUTDIR/results.txt`.
  Surface: pbuffer 256x256, `rgba8888d24s8ms0`. With
  `LD_PRELOAD=crashtrace.so`, a crash prints its stack as library +
  offset; `llvm-symbolizer` turns that into lines against the unstripped
  libraries.
- **`XD_GL_DIR=/tmp/gl2 gles-phone.sh ...`:** puts a second GL stack
  beside one that a long run still uses.

**Results:**

| run | pass | fail | crash | GPU hang | not supported |
| --- | --- | --- | --- | --- | --- |
| first (Mesa `0050`) | 12765 (74%) | 3871 | 73 | 3 | 449 |
| Mesa `0052` | 16468 (96%) | 169 | 72 | 4 | 449 |
| Mesa `0055`, kernel `0048` | 16675 (97%) | 32 | 0 | 0 | 454 |
| Mesa `0059` | 16692 (97%) | 15 | 0 | 0 | 454 |
| Mesa `0065`, kernel `0049` (after Skia) | 16691 (97%) | 16 | 0 | 0 | 454 |
| Mesa `0066` | 16701 (97%) | 6 | 0 | 0 | 454 |

The last run is 99.8% of the cases the driver supports, and it ran in
one process: nothing crashed or hung. The `0056` fix for wide points
came after it and passes all 18 point cases.

What the first run found (`0051`, `0052`):
- **Every shader with integers or booleans failed to compile.**
  Conversions between fp16 (mediump) and integers, `b2b1`, compares and
  selects of 1-bit booleans; also `fceil`, `ftrunc` and 16-bit `flrp`.
- **`gl_begin_end_buffer_size` was 0.** Core Mesa keeps current vertex
  attributes in a buffer of that size, so `glVertexAttrib4f` asserted.
- **The variant caches dropped draws beyond 8 entries.** st/mesa's clear
  shader needs one variant per colour mask.
- **Nothing clipped to the viewport** (510 clipping cases). The viewport
  is now every draw's scissor.
- **A colour mask of 0 stored zeros into the tile.** st/mesa's masked
  depth and stencil clears blackened the target.
- **Two-sided stencil used the wrong face's test and ops.** The
  hardware's front words are for clockwise triangles (619
  depth_stencil cases).

What the second round found (Mesa `0053` to `0056`, kernel `0048`):
- **Depth textures** (63 crashes): st/mesa advertises
  GL_OES_depth_texture in every ES 2 context. The sampler now reads the
  depth plane itself. Its 32x32 Morton tiles, in the texture twiddle's
  order, are a twiddled R32 float (R16 unorm) image. Uploads convert
  into it, and a plane that was only cleared is filled before it is read.
  `gles-test builtins` samples uploaded and rendered depth.
- **pipe->blit** was missing, so glCopyTexImage2D called NULL. It is now
  a CPU blit.
- **Unaligned vertex attributes** (37): GLES allows any stride. A stride
  of 17 needs byte loads, selected by a bit per attribute in the
  vertex-layout key.
- **The fp16 input fold stopped early** (24): removing a convert ended
  the pass's walk, so later inputs rounded differently. Mediump compares
  of equal values failed.
- **Undefined values** (36): a vector written per component in a loop
  read a register before any write. They are now 0.
- **texture2DProj** (33) sampled the undivided coordinates; the projector
  is now divided out in the shader.
- **Wide points** now clip at the viewport (4).
- **The job timeout** is 5 s (kernel `0048`): flush_finish rendered past
  1 s on purpose.

The third round (Mesa `0056` to `0059`):
- **Points clip at the viewport** (4).
- **Texture results out of the low registers:** eight samples live at
  once filled r0-r31, where TEX results must land and nothing spills. In
  programs with more than four samples each component is copied out
  (a MOV the coalescer leaves alone) (4).
- **Vector phis:** all are now scalar; a phi of two texture results
  was left as a vector register (2).
- **gl_FragCoord.w** is read from w's slot as z is from its own (Apple's
  `11 .. 40 80`). z and w get their table entries without varyings too
  (2).
- **Vertex outputs the fragment shader does not read:** the vertex
  variant drops them, where the draw used to refuse unequal lists (1).
- **Destination alpha:** without control flow the tile and the colour
  share r0-r3. The coalescer wrote the new alpha before the tile's alpha
  was read (2).
- **Measured as fine:** gles-test reads every face and level of RGB565,
  RGBA8 and L8A8 cube maps (the last through glTexSubImage2D) correctly.

After the Skia work (Mesa `0060` to `0065`, kernel `0049`), one more
case fails: basic_copytexsubimage2d.cube_luminance_alpha. L8A8 no longer
counts as renderable (`0062`), so st/mesa copies with its software
fallback instead of the driver's blit, and the cube seam (below) showed
on this case too, along the face's triangle diagonal. `0066` fixes it.

**The fourth round (Mesa `0066`, with iOS captures, 2026-11-25).**
`tools/ios-capture/capture.m --cube` draws dEQP's cube quad through
Apple's Metal driver: every face and level a solid colour, the target
written out. `gles-test cube` draws the same through ours.
- **Apple's driver picks clean levels:** at 64, 48, 40 and 32 pixels,
  every pixel at the right level, no diagonal; trilinear gives 0.42 where
  log2(64/48) is 0.415. Its cube image state is ours word for word. Its
  sampler differs only in Metal's default compare and bits 54-55
  (`docs/GPU.md`). Our driver matched these renders exactly.
- **The difference was dEQP's shader:** its specification cases make the
  direction in the fragment program (`vec3(x*2-1, -(y*2-1), 1)` from a
  vec2). Our first varying read carried the long form's `10`, which
  Apple's sampling programs leave out. With it, helper invocations get
  the varying but not the arithmetic after it, so the derivatives across
  quads on triangle edges were garbage and picked levels up to 6 for 1:
  the diagonal of the cube cases, and texture2DProj's edge pixels (its
  divide is arithmetic too). `0066` leaves `10` out in programs that
  sample. The six specification cases and the four texture2DProj cases
  pass (`gles-test tex` checks the computed cube direction at 64, 32
  and 16 pixels). In Skia's GMs, 7 images changed, only along the
  triangle diagonals of drawn rectangles (the same wrong levels); the two
  with CPU references moved closer to them (coordclampshader 1.80% to
  1.68% bad, persp_shaders_aa 2.59% to 2.11%). All 942 still draw, with
  no crash or hang.

**Left (6), the A11's seamless cube filtering:**
- **mipmap.cube's linear cases:** their errors are exactly the cells'
  borders, where linear filtering reads across the face edge. dEQP
  expects per-face clamping on a context that is not ES 3 compatible
  (`seamlessCubeMap = isES3Compatible`). The A11 has no such mode:
  Apple's sampler encoder drops `forceSeamsOnCubemapFiltering`, and
  iOS's own OpenGL ES never asks for it (`docs/GPU.md`). With ES 3, as
  Android's contexts are, dEQP expects seamless filtering and these
  pass. (Confirmed on 2026-11-28: with `0111` the six pass.)
- **Warnings, not failures:** line interpolation (2 QualityWarning) and
  flush_finish timing (2 CompatibilityWarning).
- **"High precision not supported in fragment shaders"** in deqp's log
  is not ours: its probe links a fragment shader that reads a varying
  the vertex shader does not declare. That is a link error in GLSL ES
  1.00, and Mesa's linker reports it on every driver.

## Skia's GMs (2026-11-25)

Skia is what Android draws with: HWUI, RenderEngine and SurfaceFlinger's
compositing all go through it. Its DM tool draws the GM suite, 1051
small test scenes; on the phone that is through our GLES2 driver (config
`gles`) and through Skia's CPU rasterizer (`8888`).
- **Build:** `scripts/host/build-skia-phone.sh` builds Skia (chrome/m138,
  aarch64 musl, EGL surfaceless) against `build-mesa-phone.sh gl`. It
  writes `.cache/skia/skia-dm.tar.gz` (DM and its resources), to be
  unpacked into `/tmp/gl/skia` on the phone.
- **Run:** `sh dm-run.sh OUTDIR` on the phone (`tools/skia/dm-run.sh`).
  It draws the CPU images once, then runs the GPU config until DM
  finishes. A round that crashes, or whose render job times out (the
  kernel then refuses that process, K4k), names the GM that started last
  a culprit, and the next round leaves it out along with the GMs already
  drawn. `DM_MATCH="^a$ ^b$"` limits the GPU run to the GMs named.
- **Compare:** `tools/skia/dm-compare.py DMDIR` compares the images GM by
  GM. "same" means no pixel has a channel off by more than 32, "close"
  means under 1% of pixels do, "differs" means more.
- **Reference:** `tools/skia/dm-ref.sh` runs the same GPU config through
  Mesa's softpipe (`build-mesa-phone.sh ref`), held to OpenGL ES 2.0 and to
  our extensions. That separates Skia's GPU path from our driver (see
  below). softpipe is slow on the phone's one CPU: about 4 GMs a minute.
- **The phone's `/tmp`** is RAM: a full set of PNGs is about 250 MB.
  Move the images off (`tar cz | nc`) before the next run; a full disk
  truncates PNGs (dm-compare reports them as unreadable).

**Results** (942 GPU images; 873 GMs compared with the CPU's, four of the
rest skip themselves on GPUs):

| run | same | close | differs | refused (spills) | hangs |
| --- | --- | --- | --- | --- | --- |
| first (Mesa `0059`) | | | | 197 | 1 |
| Mesa `0060`, `0061` | 382 | 358 | 132 (31 blank) | 17 | 0 |
| kernel `0049`, Mesa `0062` | 392 | 377 | 104 | 27 | 0 |
| Mesa `0063`, `0064` | 394 | 395 | 84 | 0 | 0 |

The last run drew every GM in one process: no crash, hang or refused
shader.

What it found:
- **Spills** (`0060`, `0063`). 197 shaders were refused because they
  would spill: the render job has no scratch memory yet. Two register
  allocation fixes brought that to 27:
  - a value written half by half before its first read no longer counts
    as live across its whole loop;
  - with more than four samples, the coordinates' copies stay next to
    their sample.

  `nir_schedule` caused the rest: Skia's perlin noise computed all 32
  sample coordinates, then sampled 32 times, then used the results, with
  250 halves live. A program that spills is now compiled again in its
  own, unscheduled order, and the version with less scratch is kept.
  Nothing spills now.
- **A pass with too much geometry** (`0061`): longpathdash draws 4.7
  million vertices into one target. The parameter memory overflowed and
  the job hung. A pass now flushes after 256K vertices, and the next one
  loads the target.
- **One-byte render targets** (kernel `0049`, Mesa `0062`). Skia's masks
  (blurs, shadows, clip masks) are R8 textures. `is_format_supported`
  answered a query for sampler view plus render target with sampling
  alone, so st/mesa took R8 for a render target and those draws were
  lost: 31 GMs entirely blank. Now render targets need a format the
  render job stores. The kernel gained format 7, a one-byte copy whose
  PBE channel field was derived from iOS's captures (`docs/GPU-DRIVER.md`
  K4l); RG8 reuses the 16-bit copy.
- **Stencil passes** (`0064`). Skia's stencil-then-cover programs write
  no colour. Under a colour mask of 0 the blend lowering found no store
  to keep the tile with, and the program stored zeros: backgrounds
  vanished wherever a path's stencil pass touched (innershapes_bw,
  complexclip_bw, largeclippedpath). Such a program now gets a store of
  0 first, which the blend turns into keeping the tile.

**What still differs from the CPU, and why.** Most of the 84 GMs that
differ, and the "close" ones with more than 0.1% bad pixels (209 GMs in
all), were drawn through softpipe as well:

| against softpipe | GMs |
| --- | --- |
| same | 99 |
| close | 89 |
| differs | 21 |

So most CPU differences are Skia's GPU path itself:
- gradients come from lookup textures with a mediump `t`;
- SkMesh draws nothing on the CPU;
- hugebitmapshader exceeds the texture size limit by design;
- non-antialiased zero-length hairlines are GL lines that draw no
  fragments;
- bug339297 is slivers millions of pixels long.

The 21 that differ from softpipe are cases where GL leaves the result to
the implementation, or where our precision differs:
- non-antialiased hairlines and edges on exact pixel boundaries
  (points, dashing5_bw, bigrect, flippity, drawbitmaprect's frames,
  filterfastbounds' grid). Our lines and edges land a pixel left of
  softpipe's.
- nearest sampling exactly on texel boundaries (BlurDrawImage: its
  first-pass YUV conversion was dumped with `XD_DUMP_PASSES` and matches
  a desktop JPEG decode; the scaled draw picks the other texel of a tie
  where `v` < 0.25);
- fp16 mediump against softpipe's fp32 (perlinnoise_layered).

**Debugging aids:**
- `XD_DEBUG=trace` prints each clear, draw and pass;
- `XD_DUMP_PASSES=DIR` writes each pass's colour target;
- `XD_RA_DEBUG=1` prints what is live where register allocation fails;
- `MESA_GLSL=dump` prints the GLSL of each shader (since `0111` the
  phone build has the shader cache: a shader from the cache prints no
  GLSL IR; `MESA_SHADER_CACHE_DISABLE=true` for a full dump).

**Regressions after the Skia work:**
- every gles-test suite passes (the new cases are listed in each patch);
- gpu-draw-check: all five renders identical to Apple's;
- dEQP-GLES2: one more failure, explained above;
- gpu-vary-check passes. One run failed with every pixel wrong: the
  first run after gpu-draw-check, while softpipe was loading the phone's
  CPU. It has not happened again in about ten runs, with or without
  load. A test that uploads new contents at a used address (gles-test
  tex) shows no stale texels.

Not covered yet:
- Skia's Graphite and Vulkan backends: this is Ganesh on GL only (still
  so on 2026-12-07);
- MSAA configs: the driver has no multisampling (done since: 2 and 4
  samples in `0092`, `0105`, `0109` and `0110`; Skia's MSAA paths ran on
  2026-11-28, see "OpenGL ES 3.0 without the override");
- scratch memory, for programs that would still spill (iOS:
  `AGXSpillBufferManager`) (still open).

(Latest Skia result, 2026-11-28: 945 GPU images in one round, in "The
build with Mesa 0115/0116".)

## OpenGL ES 3.0: what is missing (2026-11-26)

**All of this list is done (2026-11-28).** The driver offers OpenGL ES 3.0
by itself since `0111`, and Android's build says so to apps (snowcastle
`0017`). The list below is kept as the plan it was. What closed each
item, with the record under "Progress":

| item | closed by |
| --- | --- |
| 1 uniform buffers | `0071` |
| 2 GLSL ES 3.00 | `0085` to `0087`, `0100`, `0101`; the feature levels and fragment-shader texture LOD in `0111` |
| 3 primitive restart | `0074` on the CPU; the hardware's restart for strips with 16- and 32-bit indices in `0115` |
| 4, 5 instancing and the draw command's instance count | `0072` as a draw per instance; the hardware's instance count in `0115` (`docs/G10-GLES3-FACTS.md` section 5) |
| 6 texture formats | `0075`; 2D arrays and 3D textures in `0077`; depth cube maps, depth arrays and shadow samplers in `0078` |
| 7 render target formats, four render targets | `0076`; eight colour buffers of every ES 3.0 format in `0088`, `0091`, `0092`, `0094` and `0095`, with kernel patch 0057 |
| 8 occlusion queries | `0083`, with kernel patch 0056 |
| later: transform feedback | `0079`, `0082` |
| later: 4x MSAA | `0092`, `0105`, `0106`, `0109`, `0110`, with kernel patches 0057 and 0059 |

The hardware facts the second group asked for are in
`docs/G10-GLES3-FACTS.md`, `docs/G10-CAPTURES-SET4.md` and
`docs/G10-TILE-STORES.md`. What is still open is in "Open" at the top of
this file.

Mesa offers an ES 3.0 context only when every feature in
`compute_version_es2` (`src/mesa/main/version.c`) is there. On the phone
(Android, 2026-11-26) the driver reports "OpenGL ES 2.0 Mesa 25.3.3" with
58 extensions. Already there: integer, flat and noperspective varyings,
3D, cube and shadow sampling with explicit levels, gradients and offsets
in the compiler (`0012`, `0014`, `0029`); RG textures, map buffer range,
half-float vertex data, depth textures in the driver. Missing, grouped
by where the information comes from:

**No new hardware facts (compiler and driver, offline tests, the Mac's
Apple compiler for encodings):**

1. Uniform buffers: at least 12 per stage of 16 KB. Uniforms past the
   push block already come from memory (`mem_ptr`, `xd_gl.c`); UBO loads
   become loads from bound buffers' addresses.
2. GLSL ES 3.00 (`essl_feature_level` 300, `glsl_feature_level` 130):
   texelFetch, textureSize, textureLod in fragment shaders, the integer
   and bit operations GLSL 1.30 adds, checked against Apple's compiler
   output like the existing tests.
3. Primitive restart with the fixed index: Mesa's CPU split
   (`util_draw_vbo_without_prim_restart`) until the hardware's is known.
4. Instancing: the vertex shader already pulls its attributes; per-instance
   attributes read at `instance / divisor`. iOS's vertex shaders get the
   instance in r6 (`docs/G10-ISA.md`); until the draw command's instance
   count is known, one draw per instance with the instance pushed.

**From iOS, captured in user space in one session (`docs/GPU.md`,
"Capturing iOS's own render pass"):**

5. The draw command's instance count (and any hardware index restart).
6. Texture formats: float, half float (with linear filtering), sRGB,
   snorm, R11G11B10F, RGB9E5, RGB10A2, integer, 32-bit float depth; the
   texture words for 2D arrays and 3D textures (the compiler samples
   them already) and cube depth.
7. Render target formats: integer, sRGB, RGB10A2; four render targets
   (the end-of-tile program and its pixel back-end words).
8. Occlusion queries (not in Mesa's list, needed by the specification).

**Later:** transform feedback (vertex shaders storing their outputs, as
iOS's GL must do on hardware without it); 4x MSAA (the specification asks
for it, Mesa's check does not).

**Progress (2026-11-26):**

- `0071` uniform buffers: a shader that reads them gets the address of a
  table in the pass's uniform memory (per constant buffer: GPU address,
  size); each load_ubo becomes word-sized constant loads at the buffer's
  base plus the offset, kept inside the buffer (an unbound one reads the
  table itself). Block i is constant buffer 1 + i. On the phone, under
  Android with the ES 3.0 override: **all 2357 dEQP-GLES3.functional.ubo
  cases pass.** Getting there: the compiler had no 64-bit pack of two
  loaded words (now: a vector's two registers as a pair); the driver had
  never declared `indirect_const_addr`, which st/mesa needs for UBOs; whole
  vec3/vec4 loads and per-load 64-bit addresses could not be spilled and
  ran large struct-array shaders out of registers.
- `0072` instancing: a draw per instance for now (gl_InstanceID and the
  per-instance attributes' rows in push constants). (Since `0115` the
  hardware's instance count, "Performance" below.)
- `0073` the register allocator scanned every value for the few pinned
  ones at each candidate register: large shaders took minutes, now
  seconds (simpleperf on the phone). Same registers chosen; the 92 offline
  equivalence tests pass.
- `0074` primitive restart, split on the CPU. (Since `0115` the
  hardware's restart in strips with 16- and 32-bit indices.)
- dEQP-GLES2 with 0071-0074: 16702 pass, the six known cube-map failures,
  no regression.
- On the phone with 0072/0074: dEQP-GLES3 instanced 45/45, draw
  instanced 66/66, primitive_restart 504/504.
- `0075` texture formats (AGXMetalA11's table): every colour format passes
  in 2D and cube maps (texture.format.sized.2d 110/112).
- `0076` rendering into the four-byte formats (sRGB, RGB10A2, integers):
  the shader packs the pixel the kernel's end of tile copies; every
  fbo.color / fragment_out case that runs passes (the rest NotSupported:
  wider integer formats need a wider tile pixel in the kernel). (Done
  since: `0092` with kernel patch 0057, fragment_out 520/520 below.)
- `0077` 2D arrays and 3D textures: layers and slices each holding all
  their levels (texture.format.sized.2d_array 102/112, .3d 102/102,
  filtering.2d_array 222/222, filtering.3d 438/438, fbo.color.tex2darray
  and tex3d 22/22). Also: a texture transfer may now span several layers
  (glTexImage3D in one go had been refused).
- `0078` (2026-11-27) depth cube maps, depth 2D arrays, depth32f_stencil8
  and shadow samplers: layered and mipmapped depth textures are twiddled
  like colour ones (Depth16Unorm 0x09, Depth32Float 0x21; Z24 and Z32F_S8
  stored as floats, converted in the transfers); the sampler word's compare
  function at bits 39-41 (less 0, greater 1, lequal 2, gequal 3, equal 4,
  notequal 5, always 6, never 7) and enable at bit 42. Depth texture
  formats, texture.shadow (2D, 2D array, cube) and fbo.depth/stencil:
  **476/486 pass**. The first run failed every depth24_stencil8 shadow
  case: reading a stored depth back as 24-bit unorm rounded in float,
  where 1.0 * 16777215 + 0.5 is 2^24, so depth 1.0 became 0 in the stencil
  byte whenever st/mesa copied level 0 into the full mipmap chain.
- The 10 left (fbo.depth.depth_write_clamp, depth_test_clamp) write
  gl_FragDepth, which the compiler cannot do yet ("fragment output",
  FRAG_RESULT_DEPTH): the A11's depth output instruction has to come from
  iOS's compiler first (a Metal fragment function with [[depth(any)]]).
  (Done since: `0081` and `0084` below.)
- `0079` (2026-11-27) transform feedback, centroid varyings, 16 vertex
  attributes. No hardware support is needed: ES 3.0 captures only
  DrawArrays of points, lines and triangles, so vertex k of a draw is
  vertex k of the buffers, and a vertex shader variant stores each captured
  component at base + vertex_id * stride + offset. A 48-byte push block
  holds the four buffers' addresses at their fill, the vertex count of the
  primitives that fit, and a spare buffer's address that the other
  vertices store to (a select, not a branch). The primitive queries are
  counted on the CPU, and the rasterizer's discard fails every fragment's
  depth test. A buffer map or a draw that reads a buffer the pass captures
  into flushes and waits first. On the phone: **transform_feedback 919
  pass, 99 fail, 302 not supported of 1320**. No regression in 2974 cases
  of vertex_arrays, draw, instanced, attribute_location, shaders.indexing,
  shaders.struct, texture.shadow and fbo.depth: the 58 failures (packed
  2_10_10_10 vertex formats, gl_FragDepth, vertex-shader samplers in
  structs, four draw.random) fail on the previous build too. The first run
  passed 519. What it took:
  - Outputs written only for capture (`no_varying`) are dropped once
    stored, or the vertex shader's varyings did not match the fragment
    shader's (every array_element case).
  - The compiler moves loads marked `ACCESS_CAN_REORDER` to their first
    use before scheduling. nir_schedule keeps every global load and store
    in program order, so attributes pulled at the top stayed live until
    the first capture store, and two captured mat4s spilled (72 halves;
    graphics jobs have no scratch memory yet). The vertex pulls and the
    uniform copy's loads are marked, because no draw writes them while it
    runs. The capture stores had been in branches, which also kept the
    scheduler from interleaving them.
  - Centroid is the pixel's centre with one sample per pixel. The
    compiler already marked such reads, so the driver now takes them.
  - 16 vertex attributes (ES 3.0's minimum, was 10): the draw block and
    attributes take 272 of the 512 push bytes.
  - Left: vec2/vec3 array elements, where the linker adds an xfb-only copy
    of the array (`v_varA@1@-xfb`) that is not marked `no_varying` and
    shifts the locations; more than 8 varyings (the random cases); and
    occlusion queries. dEQP's state reset asks for `GL_ANY_SAMPLES_PASSED`
    after every capture case, gets GL_INVALID_ENUM and restarts the
    process, so these runs take about 30 minutes. (All three done since:
    `0082`, `0080` and `0083` below.)
- `0080` (2026-11-27) 16 varyings (ES 3.0 asks for 15; was 8). Sixteen
  vec4 need vertex slots up to 68 and fragment slots up to 67, past the
  varying instructions' 6-bit slot fields. Apple's compiler on pipelines
  with 6 to 20 vec4 varyings gave the rest (`docs/G10-ISA.md` "More than
  64 slots"): slot bit 6 and register bits 7:6 in byte 3 of the vertex
  output and byte 7 of the varying read's long form, and `08 00` before
  the first store to slot 32 and to 64. The register bits also let the
  allocator keep outputs in r32 and up (16 vec4 did not fit in r0-r31).
  The varying table block grows to 0x180 bytes per draw, and the pass
  budget counts vertex output words. Also b2b32 (a bool in a struct
  varying). Checked offline: `g10gfx.py` vary16 and vary16fz match
  Apple's programs (55 of 55 pipelines). On the phone: gles-test's 16 vec4
  varyings, and 15 plus a flat vec4 with gl_FragCoord.z (flat components
  read from slots 62-65), all identical; the varying cases of dEQP
  (linkage, varying_array indexing, limits, xfb random) **208 of 219** (4
  not supported, 7 xfb random with array elements);
  **transform_feedback 1123 pass, 67 fail, 130 not supported** (was
  919/99/302: before the `08 00`, vertex shaders with more than 32 output
  slots went wrong). The 2974 regression cases fail the same 58 as before.
  The 67 xfb failures are array elements and random cases with them.
- `0081` (2026-11-27) gl_FragDepth. Apple's compiler on fragment functions
  with `[[depth(any)]]` gave the depth output, `41 fe RR 23`
  (`docs/G10-ISA.md` "Depth output"), between wait_pix 01 and 58 01,
  where a discard alone has its sample mask; with both, the discard goes
  first. The compiler does the same, the depth saturated to [0, 1], and
  the driver draws such shaders with ISPA pass type 5 (Rogue's depth
  feedback, as Mesa's PowerVR driver). Offline, `g10gfx.py` depth,
  depthdisc and depthcf match Apple's programs. On the phone:
  fbo.depth.depth_write_clamp **5 of 5**, shaders.fragdepth **4 of 18**
  (no_write and fragcoord_z), depth_test_clamp 0 of 5. The stored depth is
  the shader's, but the depth test seems to compare the interpolated
  depth: writing gl_FragCoord.z passes, constants fail. The state iOS sets
  for such pipelines is the next iOS capture (`ios-capture-set3.sh`).
  (Done since: `0084` below.)
- `0082` (2026-11-27) packed stream output. Without the cap st/mesa turned
  off xfb packing, and the linker copied each captured array element into
  an output of its own (`v_varA@1@-xfb`), which took a varying slot and
  shifted the fragment shader's. Our capture stores read each component's
  xfb info, so packed outputs need nothing else. **transform_feedback
  1212 pass, 0 fail, 108 not supported of 1320** (was 1123/67/130).
- `0083` (2026-11-27) occlusion queries, with x-droid kernel patch 0056
  (the driver's patch level 1): the render command carries a 64 KiB result
  buffer for ISP_OCLQRY_BASE. Each query owns a 32-bit slot, zeroed by the
  CPU at begin; the draws while it is active set ISPCTL's visibility test
  (bit 15), Boolean (14) for the any-samples kinds and the slot (0-13), as
  iOS's `setVisibilityResultMode` builds the word. Results wait for the
  passes that wrote the slot. Without the kernel patch nothing changes.
  **On the phone (2026-11-28, build with kernel 0056 and Mesa 0083):**
  gles-test's queries all as expected (visible, depth-failed, outside the
  target, no draw, over a glFlush either way round, conservative, two
  queries in one pass, a query begun again); **occlusion_query 62 of 62**.
  iOS captures the same ISPCTL words (`0004c002` Boolean at offset 8,
  `00048004` Counting at 16) and shows the hardware writing a 32-bit 1
  (Boolean) or the sample count (Counting: 512 for a 512-pixel triangle)
  into the slot (`docs/G10-GLES3-FACTS.md` section 4).
  **dEQP no longer restarts after every case:** its state reset queries
  `GL_ANY_SAMPLES_PASSED`, which used to fail and abort the run. The
  2974-case regression set now runs in one process in **38 s** (about an
  hour before).
- `0084` (2026-11-28) gl_FragDepth with iOS's ISP state. An iOS capture of
  a `[[depth(any)]]` pipeline (`ios-capture-set3.sh` z-hi: the triangle at
  0.25 writing 0.75, tested less against 0.5, leaves pixel and depth as
  cleared, so iOS tests the shader's depth) shows ISPA `02120f00`: pass
  type 2 (punch-through) with Rogue's `dfbztestenable` (bit 20), and
  ISPCTL `validid` 1 (`04000000`). 0081's pass type 5 without that bit
  tested the interpolated depth. **shaders.fragdepth 18 of 18,
  fbo.depth.depth_write_clamp and depth_test_clamp 10 of 10.** iOS also
  sets a per-pass word (render record `+0x4a8` = `0x01000000`, copied by
  its 3D builder into `0x15300`/`0x15308`), not needed for these cases.
- With 0080-0084: the 2974-case regression set fails **48** (the 41 packed
  2_10_10_10 vertex formats, 3 vertex-shader samplers in structs, 4
  draw.random; the 10 gl_FragDepth cases now pass); gles-test builtins,
  suite, prim, tex and uniforms all identical.
- **The whole dEQP-GLES3 main list** (2026-11-28, 0080-0084, 44768 cases,
  one dEQP process per crash: **11.6 minutes**): **40291 pass**, 2870 fail,
  1588 not supported, 18 quality warnings, 1 crash
  (negative_api.vertex_array.vertex_attrib_pointer). (This was the first
  full run. The last one, the same day, has 44570 pass and 0 fail: "The
  build with Mesa 0115/0116" below.) The failures by cause:
  - render targets the driver cannot make: dEQP's shader executor writes
    each result into its own 32-bit integer target (R32UI to RGBA32UI,
    several at once), so builtin_functions (1248, among them all of
    precision and common), fragment_out (408), the float and multisampled
    derivative cases, fbo.blit/completeness/msaa;
  - vertex-shader textures (none yet; ES 3.0 asks for 16 units):
    texture_functions (237, the vertex variants), texture.units (100),
    implementation_limits.max_vertex_texture_image_units;
  - derivatives (487) and the 2_10_10_10 vertex formats (41): 0085.
- `0085` (2026-11-28) derivatives and 2_10_10_10 vertex formats. Apple's
  compiler emits dfdx as `0a DD AA 24` and dfdy as `34` (fop 4 and 6 of
  the single-operand class, sin_pt's family; `docs/G10-ISA.md`), and reads
  the first varying without the `10` that ends helper invocations, as
  sampling programs do; ours does the same for NIR's derivative
  intrinsics. **shaders.derivate 273 of 556** (was 69): the rest render
  into float or multisampled framebuffers, and 16 texture.basic cases.
  Packed vertex channels come from their 32-bit word by shifts (the
  compiler has no bitfield extract yet), sign-extended for the signed
  formats: **2_10_10_10 54 of 54** (was 13). The 2974-case regression set
  now fails **3** (vertex-shader samplers in structs).
- `0086`-`0092` (2026-11-28), for every remaining failing or not-supported
  group. On the phone (before the iOS round): **round/roundEven** 48 of 48
  operator cases (exact |x| + 2^23 - 2^23), **wide lines** up to 16 pixels
  (ISPA's width; clipping.line and the wide rasterization cases run),
  **flat-shaded triangle strips** as lists (u_primconvert; draw, instanced,
  flatshading 970 of 970), **texture base/max levels** (21 of 24 mipmap
  cases; layered textures clamp in the sampler), **textureSize** in GL
  shaders (a per-draw size block; fragment 19 of 19), **2D-array
  gradients** (35 of 36). Not yet on the GPU (the phone was in iOS for
  capture sets 4 and 5, `docs/G10-CAPTURES-SET4.md`, and for the first
  kernel reads): the compiler's **per-attachment tile stores and reads**
  (`docs/G10-TILE-STORES.md`; 54 cases compared with Apple's compiler),
  **vertex-shader textures** (iOS's vertex state program loads, VDM counts),
  **anisotropic filtering**, a **disk shader cache** (program binaries),
  and with kernel patch 0057 (patch level 2) **client tile programs**:
  8 colour targets of every ES 3.0 format, 2 and 4 samples (resolved;
  each sample's own values are not kept between passes), separate stencil.
  `XD_DEBUG=noclient` keeps today's path, `allclient` forces the new one;
  `XD_EOT_K`, `XD_EOT_RESOLVE_K` and `XD_DEBUG=eot-r0` try the end-of-tile
  store's open fields. (All of these ran on the GPU the same day: the
  next item. Still open from this list: each sample's own values between
  passes.)
- **On the GPU (2026-11-28, kernel 0057, Mesa `0093`-`0110`):** a full
  dEQP-GLES3 run gave 44539 pass, 23 fail, 0 crash, 191 not supported, 11
  quality warnings (against 41570 / 1981 / 162 / 203 / 848 on the first
  0057 build). With the 23 fixed, the final full run (all 44768 cases of
  Android's must-pass list) gave **44556 pass, 0 fail, 0 crash, 197 not
  supported, 11 quality warnings, 4 compatibility warnings**. The 6 more
  not supported are the multisampled 32-bit float targets below. The
  warnings: acos at mediump (3 of 7785 inputs), line interpolation, fbo
  completeness alternatives, wide lines with multisampling. The fixes, by
  cause:
  - **End-of-tile K** follows the tile lane size: 2 for 32-bit components
    (they stored zeros), 1 for 16-bit lanes (RGB10A2UI); fragment_out
    520/520, builtin_functions and read_pixels on integer and float
    targets with it.
  - **Blits** on the CPU as GL defines them (pixel centres, linear filter,
    st/mesa's scissor, swizzles, depth and stencil); **depth-stencil CPU
    access** through the buffer's page table (wide shapes read the wrong
    pages); multisampled depth (samples one after another per pixel) and
    stencil after all samples' depth.
  - Helper invocations kept with derivatives; outputs past the attachments
    dropped; packing builtins lowered; gl_VertexID the vertex's index;
    texel offsets -8..7; shadow compare state; 8 KiB of uniforms;
    GL_TEXTURE_IMMUTABLE_LEVELS in ES 3.0 (a core Mesa fix).
  - **Layered textures:** a mipmapped slice holds GL's full chain;
    a view of part of the levels samples its own copy of them.
  - Cube **textureGrad** through an explicit level (NIR's
    lower_txd_cube_map).
  - **Framebuffer fetch** (EXT_shader_framebuffer_fetch,
    KHR_blend_equation_advanced through st/mesa's lowering): such draws
    are translucent. Integer targets with a colour mask of 0 drop their
    store; colour buffers past the 64-byte tile pixel clear on the CPU.
  - **Multisampled blending, sample coverage and alpha to coverage:**
    each sample read, blended and stored with its own mask.
  - No multisampled 32-bit float targets (no K resolves them).
- **Not supported, legitimately:** 8 samples (the hardware has 2 and 4,
  as Metal's A11), separate depth and stencil buffers (gallium has one
  depth-stencil attachment), transform_feedback.array_element (more than
  16 vertex attributes: Mesa's limit for every driver), multiview, 32-bit
  float multisampling (no K resolves it), EXT_debug_marker (not in Mesa).
  dEQP skips its fbo.blit cases in a multisampled config by design.
- Hardware facts for the rest, from Apple's Metal driver: `docs/G10-GLES3-FACTS.md`.

**OpenGL ES 3.0 without the override (2026-11-28, Mesa `0111`-`0114`,
kernel `0059`):** the driver now reports "OpenGL ES 3.0" and
"GLSL ES 3.00" by itself (`0111`: GLSL feature levels 130/300 and
fragment-shader texture LOD were the last items of Mesa's list); every
run before used `MESA_GLES_VERSION_OVERRIDE=3.0`, which Android's apps do
not set (snowcastle 0017: `ro.opengles.version` 196608). The phone build
has the shader cache now (zlib from dEQP's copy, `build-mesa-phone.sh`).
Everything without the override, on the build-machine kernel (0057):

| suite | pass | fail | crash | not supported | warnings |
| --- | --- | --- | --- | --- | --- |
| dEQP-GLES3 (44768) | 44569 | 0 | 0 | 183 | 11 quality, 5 compatibility |
| dEQP-GLES2 (17165) | 17051 | 0 | 0 | 110 | 4 quality |
| multisample cases in a 4x config (16 + 16) | 32 | 0 | 0 | 0 | |
| gles-test (13 suites) | all | | | | |

- program_binary 22/22 with the shader cache; GLES2's six cube-map
  failures are gone (an ES 3 context filters across faces, as they
  expect); EXT_clip_control (`0112`: z left in the hardware's 0..w, part
  of the vertex variant key) 8/8; EXT_multisampled_render_to_texture
  (`0112`: a pass takes the surface's samples) 1/1, and gles-test `msrtt`:
  an edge drawn into such a texture equals a resolved 4-sample
  renderbuffer's.
- **Skia's GMs** (945 GPU images, one round, no crash or hang) against
  softpipe found two driver bugs:
  - anisomips: CPU mipmaps read the base level while a submitted render
    still wrote it (30-38% wrong, different each run). `0113` waits:
    identical to softpipe.
  - With multisampling available Skia draws small paths through a 4x R8
    atlas (stencil, then cover). Atlases of one-pixel round caps came out
    empty (zero_length_paths_dbl_aa: red cells, "missing geometry").
    gles-test `mswedge` reproduces it: four wedges of a circle of radius
    0.55 around a pixel centre leave the pixel clear at 4 samples, set at
    1; `msspos` measures the sample positions as GL's standard ones. The
    tiler's `0x10138` was 0, where iOS's 4-sample tiler command has the
    positions (`eaa26e26`): kernel `0059` passes them.
  - The other GMs that differ from softpipe (16) are Skia's MSAA paths:
    with MSRTT hidden they equal the last ES 2 run pixel for pixel.

**The build with all of it (2026-11-28, evening: Mesa `0111`-`0114`,
kernel `0059`, snowcastle `0016`-`0017`):** `ro.opengles.version` 196608
and SurfaceFlinger's "OpenGL ES 3.0 Mesa 25.3.3" on the A11. The same
suites, the build's kernel and images:

| suite | pass | fail | crash | not supported | warnings |
| --- | --- | --- | --- | --- | --- |
| dEQP-GLES3 (44768) | 44570 | 0 | 0 | 183 | 11 quality, 4 compatibility |
| dEQP-GLES2 (17165) | 17051 | 0 | 0 | 110 | 4 quality |
| multisample cases in a 4x config (16 + 16) | 32 | 0 | 0 | 0 | |
| gles-test (15 suites, `mswedge` set at 4 samples) | all | | | | |

Skia: 945 GPU images in one round. Against the run before the build only
four GMs changed, all closer to the CPU's image: anisomips (0.00% bad,
was 30.9%), zero_length_paths_dbl_aa (no red cells; 0.02%, was 3.39%),
strokedlines and strokedlines_drawPoints (0.33%, was 0.40%). What still
differs from softpipe is Skia's GPU path and its MSAA paths (above).
The whole run needed no cooling pause: the thermal zones held the battery
at 40 C.

### The build with Mesa 0115/0116 and kernel 0060-0063/0070/0071 (2026-11-28, night)

On the build's own images and GPU module, without the override:
dEQP-GLES2 17051 and dEQP-GLES3 44570 pass, 0 fail; the 4x multisample
cases 32/32; every gles-test suite; Skia 945 GPU images, 936 identical to
the previous build's and none changed by more than 0.1%; dEQP-EGL 1829
pass, 1951 not supported (window-system features this pbuffer setup
cannot test), and the 9 known failures of `tools/deqp/egl-known-failures.txt`
(eight multisampled RGB565 pbuffers, an open driver bug; the surfaceless
platform's pixmap error). No false GPU fault (0063) in the whole run.

## Performance (2026-11-28)

**The benchmark:** `gles-test perf [NAME...]` (`tools/gles/gles-test.c`)
draws typical workloads into a 1125x2436 RGBA8 texture (the panel's size,
`PERF_SIZE=WxH` for another) with a Z24S8 renderbuffer, frame after frame:
three warm-up frames and glFinish, then frames for at least `PERF_SECONDS`
(2), then glFinish. It prints the wall time per frame (CPU and GPU
overlapping, as in an application), the thread's CPU time per frame and a
hash of the image. `draws`, `instanced` and `restart` draw the same 4096
quads three ways, so their hashes must agree. Run under Android:

```
scripts/host/gl-android.sh .cache/mesa-lineage/build-gl/gles-test perf
```

CPU profiles: `simpleperf record -e cpu-clock --call-graph fp` (the kernel
has no hardware counters) with the unstripped `libgallium` pushed.

**Before and after** (ms per frame, wall / CPU; phone at its default
devfreq governor; before: Mesa `0114`, after: `0115`):

| workload | what | before | after |
| --- | --- | --- | --- |
| clear | a pass that only clears | 1.73 / 0.89 | 1.68 / 0.19 |
| passes | 20 passes of 4 quads, each loading the last's colour and depth | 78.7 / 20.3 | 78.0 / 3.6 |
| quads | 200 textured blended 128x128 quads, a draw each | 3.31 / 1.49 | 3.06 / 1.5 |
| zsdiscard | 50 depth-tested quads, then glInvalidateFramebuffer(depth, stencil) | 3.06 / 0.83 | 1.14 / 0.49 |
| draws | 4096 small quads, a draw and two uniforms each | 13.9 / 13.7 | 9.1 / 5.3 |
| instanced | the 4096 quads, one glDrawArraysInstanced | 11.1 / 10.9 | 3.0 / 0.3 |
| restart | the 4096 quads, one strip glDrawElements with the fixed restart index | 11.6 / 11.5 | 3.0 / 0.2 |
| verts | 600K triangles in one draw | 5.62 / 1.04 | 5.77 / 0.21 |
| fill | 8 full-screen textured blended quads | 5.54 / 1.04 | 5.50 / 0.39 |
| upload | 1024x1024 RGBA8 glTexSubImage2D, drawn | 8.09 / 5.27 | 4.99 / 2.13 |
| blit | 1024x1024 render, glBlitFramebuffer to 768x768, linear | 35.2 / 30.3 | 5.18 / 0.84 |
| copytex | 1024x1024 render, glCopyTexSubImage2D | 39.1 / 34.2 | 4.81 / 0.92 |
| mipmap | 1024x1024 render, glGenerateMipmap | 27.8 / 23.0 | 9.44 / 2.05 |
| msaa | 4x MSAA target, 2 passes of 100 quads, resolve blit | 64.6 / 48.1 | 14.8 / 3.8 |

(The "after" CPU times are lower partly because the CPU now waits for
the GPU, at most 16 renders ahead, instead of queueing every frame; the
wall times are the GPU's in both cases where the GPU is the bottleneck.)

What the profiles showed and what `0115` changed:

- **A pass's own buffers** (stream and USC memory) were created, mapped,
  faulted in and zeroed by the kernel for every pass, and freed after it:
  45% of the CPU time of `draws` (`xd_bo_create` 32%, `xd_bo_free` 12%).
  Buffers now come from a cache of idle ones (sizes in buckets of a
  quarter power of two, up to 96 MiB kept for 2 s, not zeroed when
  reused). A draw's stream block holds only what its state programs load
  (it was a fixed 0xa00 bytes: 10 MiB for 4096 draws); its push constants
  and texture states wait in a per-pass array instead of a 2.5 KiB record
  copied twice. `getenv("XD_DEBUG")` on every draw took 12%: the switches
  are read once.
- **Queued renders:** the CPU ran a hundred and more passes ahead of the
  GPU, and every query of the render timeline (and the kernel adding a
  point to it) walks the chain of unsignalled points: 76% of the CPU time
  of `passes` in `drm_syncobj_query_ioctl`. At most 16 renders are queued
  now (`XD_MAX_QUEUED`).
- **Instancing** is the draw command's: iOS's index list word 2/3
  (instances - 1, `docs/G10-GLES3-FACTS.md` section 5), the hardware's
  instance index in r6 (`docs/G10-ISA.md`), which the compiler now reads
  (`load_instance_id`). The shader adds the draw's first instance (pushed:
  an instanced draw past the pass budget goes in parts of whole
  instances) and per-instance attributes read row start + id / divisor.
  While capturing (transform feedback) a draw per instance stays.
  `XD_DEBUG=noinst`: a draw per instance as before.
- **Primitive restart** in line and triangle strips with 16- and 32-bit
  indices is the hardware's: a hardware index list (`INDEX_LIST0` with
  the address and index size: `0x7e400000 | topology << 8 | size << 17`,
  B16 1, B32 2; iOS's `0x7e42....` words are B16's) after `VDM_STATE0`
  with the cut index (`0x50004000 | 0x20`, the index), as iOS writes it
  before every indexed draw. Restart in other primitives (Metal restarts
  only strips) and with 8-bit indices is still split on the CPU. Other
  indexed draws keep the vertex shader reading its index: with index
  lists the hardware also reuses shaded vertices, but pixels exactly on
  the edge two triangles share then belong to the other triangle
  (dEQP texture.mipmap.*.projected: 25 pixels on a quad's diagonal where
  the level changes, the only difference in 6761 cases). `XD_DEBUG=hwidx`
  takes index lists for every 16/32-bit indexed draw, `nohwidx` for none.
- **Blits on the GPU** (`xd_draw_blit`): a textured rectangle into the
  destination level, the source level sampled at GL's pixel centres
  (nearest or linear, edges clamped, flips by the coordinates), st/mesa's
  scissor, the context's state swapped for the draw and put back. Colour
  blits of 128x128 and more (glBlitFramebuffer, glCopyTexSubImage,
  multisample resolves, which sample the target's resolved image), and
  glGenerateMipmap of power-of-two 2D textures whose base level a render
  still writes (`util_gen_mipmap`, a linear 2:1 blit per level, no wait for
  the render). The CPU path copies same-format 1:1 blits row by row
  (it unpacked every pixel to floats); mipmaps of 8-bit unorm formats on
  the CPU are one pass over the twiddled levels (a 2x2 block is four
  consecutive texels when the level's padded size halves into the next).
  `XD_DEBUG=cpublit`: no GPU blits.
- **Uploads:** glTexSubImage twiddles straight into the texture
  (`texture_subdata`; it went through a linear staging image), each texel
  as one load and store of its size (a `memcpy` of a run-time size was a
  call per texel).
- **glInvalidateFramebuffer** of depth and stencil (and EGL's swap for a
  window's ancillary buffers): the pass does not store them and the next
  does not load them (13.7 MB a frame at the panel's size in Z24S8).

**Conformance with `0115`** (Android, ROBUSTNESS's test module `pvr_rb`
as the GPU driver, no version override): the groups the changes touch
(instanced, primitive_restart, draw, vertex_arrays, fbo.blit,
fbo.invalidate, texture.mipmap, texture.specification,
transform_feedback, fbo.color/depth/render, rasterization.primitives,
fragment_ops.depth, 6761 dEQP-GLES3 cases and 1347 dEQP-GLES2): 0 fail;
fbo.msaa, fbo.blit and multisample (775) and the 4x-config multisample
cases: 0 fail; gles-test's suites the same as with `0114` except
`tex`'s glGenerateMipmap level (1/255 off, within its tolerance: the
integer average rounds where the float one carried an error) and an
uninitialized texture `rtformats` reads after a refused upload (reused
memory). The full no-override set (`allnative.sh`'s suites, the same
test module; that script was a local helper and is not in the
repository):

| suite | pass | fail | crash | not supported | warnings |
| --- | --- | --- | --- | --- | --- |
| dEQP-GLES3 (44768) | 44570 | 0 | 0 | 183 | 11 quality, 4 compatibility |
| dEQP-GLES2 (17165) | 17051 | 0 | 0 | 110 | 4 quality |
| gles-test (14 suites) | all | | | | |

The same numbers as the build's run with `0114`. Skia: 945 GPU images in
one round, no crash or hang; against the last good run's images 936 are
identical pixel for pixel and 9 differ by at most 2/255 (mipmapped and
perspective images: the mipmaps' rounding) or 18/255
(savelayer_with_backdrop), each as close to or closer to the CPU's image
than before (`tools/skia/dm-compare.py`: 945 same). The default-framebuffer
multisample cases in the 4x config were not supported in this boot with
`0114` either (16 + 16; dEQP finds no 4-sample EGL config under the test
module), so they are not compared; the fbo-based multisample, fbo.msaa
and fbo.blit cases (775) all pass.

**Not done** (all four still open on 2026-12-07):

- Multisampled targets still keep only their resolved image between
  passes. iOS stores the samples with end-of-tile state word bit 18 into a
  dimension-4 descriptor (`docs/G10-CAPTURES-SET4.md` 5.2), but how its
  background program loads the samples back is not captured.
- Partial renders: a pass still ends after 256K vertices' worth of
  vertex output words (`XD_PASS_WORDS`).
- The GPU side of a pass: `passes` is bound by the GPU's load and store of
  the full-screen colour and depth (3.9 ms per pass), `draws` by about
  2.3 us of GPU time per draw (each draw loads its own state programs and
  constants; consecutive draws with the same state could share them).
- The kernel runs one render at a time, tiler then 3D, and waits for each
  (`pvr_apple_render`): a pass's tiling does not overlap the last one's
  3D work.

## Stages, each checked on the phone

All four stages are done (2026-11-28); what goes beyond them is in "Open"
at the top of this file.

1. **Compiler, offline:** compute shaders through `xd_compile`, compared
   with Apple's output. **Done (2026-11-23), and extended with the later
   features:** the equivalence tests (`tools/re/g10test.py`, 92 kernels
   with `0073`) and the render pipelines (`tools/re/g10gfx.py`, 55 with
   `0080`) match Apple's programs in the emulator.
2. **Compute on the phone** (phase-1 Linux, kexec loop): the kernel
   interface's buffers, VMs and compute submits on our driver; a compiled
   shader writes memory. **Done (2026-11-23):** all 86 test kernels from
   our compiler run through powervr's UAPI with Apple compute jobs and
   match the emulator, synchronous and queued (`docs/GPU-DRIVER.md` K4a,
   `scripts/host/pvr-xdtests.py`), and through Mesa's gallium driver
   (`--gallium`, the first driver slice above).
3. **Rendering:** a triangle, then the cube, through OpenGL ES on the
   display driver (phase-1 Linux). **Started (2026-11-23):** the lab's
   triangles and cube through the gallium driver, pixel-identical to
   Apple's (`0021`); OpenGL ES itself is next. **Done:** OpenGL ES 2.0 on
   2026-11-24 (every limit met, dEQP-GLES2 from 2026-11-25), OpenGL ES 3.0
   on 2026-11-28 (the sections above).
4. **Android:** the driver in the LineageOS build (`TARGET_GRAPHICS :=
   mesa` with our gallium driver), the GPU driver in the Android kernel,
   buffers shared with the display through PRIME (minigbm,
   drm_hwcomposer). **Done (2026-11-25, OpenGL ES 3.0 in the build on
   2026-11-28):** `GPU_STACK=xdroid scripts/build/build-lineage.sh`;
   SurfaceFlinger's RenderEngine and HWUI render on the GPU
   (`docs/ANDROID-GPU.md`). The device configuration sets
   `TARGET_GRAPHICS_EGL := mesa` and `BOARD_MESA3D_GALLIUM_DRIVERS :=
   xdroid` (snowcastle patch 0005).

## Build on the Mac

Homebrew's LLVM (23 when this was written), spirv-llvm-translator, meson,
ninja, pkg-config, glslang (GLSL -> SPIR-V for the test tool), and a
Python 3.12 venv with mako. `scripts/host/build-mesa-mac.sh` checks for
the tools and makes the venv as `.cache/mesa-venv`. The phone builds
(`scripts/host/build-mesa-phone.sh`), the tests and how to run them are
in `mesa/README.md`.
