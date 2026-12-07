# The A11 display pipe's layers (from iOS)

**Status (2026-12-07):** this note is a static reading of iOS's driver,
written on 2026-11-26. What it adds to K3e has not been tried on the
phone, and no work on the display layers followed it. The display driver (`apple-h10p`,
Android kernel patch 0007, last changed 2026-11-25) drives both layers on
the phone, and Android's drm_hwcomposer uses both (`docs/GPU-DRIVER.md`
K3e, `docs/ANDROID-BUILD.md`). Of what is read here it uses the two
layers with their fixed order, the single commit, the opaque and
premultiplied blend modes and the limits on base and stride. It does not
use the scaler, YCbCr layers, the per-layer colour stages, straight
alpha, active regions or the flips, and none of the four experiments at
the end has been run. The list is under
["Where the driver stands"](#where-the-driver-stands-2026-12-07).

How iOS uses the layers of the A11's display pipe (`disp0`, iOS's
`UPPipe_H10P`), read statically from the kernelcache. The goal is a
driver (`drivers/gpu/drm/h10p`, `docs/GPU-DRIVER.md` K3) that offers
drm_hwcomposer every plane the hardware has, with the right limits.

**Source.** `com.apple.driver.AppleMobileDispH10P` in the iOS 16.7.16
kernelcache (`.cache/ios/kernelcache.macho`). All addresses below are
from that file. The phone runs iOS 16.1.1 (`.cache/ios1611/kernelcache.macho`).
There the same code sits about `0x83000` higher, with the same limits and
registers (checked: the two-layer limit, the `0x4602c` commit, the
scaler RAM at `+0x5818`, the degamma RAM at `+0x4000`).

**Method.** Same as K3: the kext has no symbols. Functions are named
from the `__func__` strings they pass to the log
(`bool IOMFB::UPPipe_H10P::verify_surfaces(IOMFB::SwapRequest *)` and
others). Register offsets are the constants passed to the stream helpers
(read `0xfffffff005c6752c`, write `0xfffffff005c6755c`, bulk write
`0xfffffff005c6758c`). GenPipe registers are `0x50000 + 0x8000 * index +
reg` (the index is at object `+0x38`). No phone access was used.

**Where the driver stood (2026-11-26).** The driver already drives both
layers. Patch 0031 (Android 0007) puts GenPipe 1 on screen as a DRM overlay
above the primary (K3e), and drm_hwcomposer uses it. `docs/ANDROID-GPU.md`
("More display planes ... has one plane") is out of date. (Its entry was
corrected the same day and now lists what is left.) This note completes
K3e and corrects two of its readings: `+0x60`/`+0x70` and `+0xb0`-`+0x12c`
(see "Corrections to K3e").

## Where the driver stands (2026-12-07)

The driver is `drivers/gpu/drm/h10p` in Android kernel patch 0007 (phase-1
patches 0024-0031, 0042 and 0045 folded in). It has not changed since
2026-11-25, so everything below that says "patch 0031" still describes
it. On the phone, under Android, drm_hwcomposer puts content on both
planes (2026-11-22 and 2026-11-23, `docs/ANDROID-BUILD.md`, "DRM display
stack on the phone"), and colours are right with iBoot's pipe-wide
ColorManager bypassed (2026-11-25, K3f).

What the driver does, and where this note confirms it from iOS:

| Driver | This note |
| --- | --- |
| Two planes: the primary on GenPipe 0, an overlay on GenPipe 1 | section 1: two layers is the hardware's limit |
| Immutable zpos 0 and 1 | section 2: the z-order is the pipe index |
| All plane registers, then one `0x4602c` write per atomic commit | section 8 |
| Blend slot modes `0x30` (opaque) and `0x20` (premultiplied), bypass off with the overlay on; DRM blend modes "None" and "Pre-multiplied" | section 7 |
| Control word `0x80000001` for 8-bit RGB | section 3 |
| `+0xb0` = 1 on the overlay: the layer's three colour stages bypassed | section 6 |
| `+0x5c` = `0x101` with the whole source in `+0x60`/`+0x70`: one active region | "Corrections to K3e" |
| Linear buffers only; base and stride multiples of 64 | section 9 |

What is read here and not used by the driver:

- **The scaler** (section 5). Both planes refuse scaled layers
  (`DRM_PLANE_NO_SCALING`). The overlay writes the four step registers as
  1.0 and never writes `+0x98`/`+0x9c` or the coefficient RAM.
- **YCbCr layers** (sections 4 and 6). Both planes offer XRGB8888,
  ARGB8888, XBGR8888 and ABGR8888, the primary also XRGB2101010 and
  ARGB2101010. No two-plane format, no matrix A.
- **The per-layer degamma and matrix B** (section 6).
- **Straight alpha**, slot mode `0x10` (section 7): the DRM "Coverage"
  blend mode is not offered.
- **Plane alpha** in blend slot bits 29:10 (inferred, section 7): written
  as all ones.
- **Active regions** beyond the single whole-source one, and the **flips
  and rotation** of the format word (section 4).
- **The 2048-pixel source width limit** (section 9) is not checked. The
  driver's own code keeps it from mattering today: without scaling a
  layer's source is as wide as its place on the 1125-pixel panel. The
  check is needed once the scaler is used.
- **The per-layer fetch latency counters** (section 10): the driver
  handles the vblank and swap-done bits only.

The driver's own comments still carry K3e's two readings that this note
corrects (`+0x60`/`+0x70` as "plane 0 origin again", `+0xb0` among the
scaler words). The values it writes there are the ones this note
explains, so nothing on the screen depends on it.

## Summary

- **Two layers, no more.** The hardware has two layer pipes,
  `UPBlock_GenPipe_v2` 0 and 1, at `disp0 + 0x50000` and `+ 0x58000`.
  iOS refuses a swap with more than two active layers. **Certain.**
- **Fixed z-order.** GenPipe 0 feeds blend slot 0 (bottom) and GenPipe 1
  feeds slot 1 (top). iOS sorts layers onto the pipes in software. It
  never swaps the slots in hardware. **Certain for iOS's use;** whether
  the slot word can swap them is open.
- **Each layer has a full set of stages:** fetch (up to 2 planes: RGB,
  YCbCr 4:2:0, 4:2:2, 4:4:4, 8/10/12-bit, packed, half float), source
  crop, a 9-tap / 32-phase scaler (1/4x to 4x per axis), up to four
  "active regions", and its own colour stages: a YCbCr->RGB matrix, a
  degamma LUT and a 3x3 matrix.
- **One commit for everything.** Both layers, the blend block and the
  colour blocks go out in one swap, latched by the same `+0x4602c = 0x1000
  | tag << 8`. No layer has its own commit or tag. **Certain.**
- **No per-layer interrupt.** Swap done (status bit 10) and vblank
  (bit 20) are pipe-wide. The per-layer state is debug only: a fetch
  latency counter per GenPipe (`0x46130`, `0x46134`, printed on
  underrun) and a CRC register per GenPipe (`+0x130`, inferred).

## 1. Number of layers

- `UPPipe_H10P::init` (`0xfffffff005c73c4c`) allocates exactly two
  `UPBlock_GenPipe_v2` (pipe object `+0x1b90` and `+0x1b98`, K3e).
- **`verify_active_surface_count`** (`0xfffffff005c76508`; on 16.1.1
  `0xfffffff005cf9490`) counts the active layers among the swap
  request's four slots. If there are 3 or more, it fails with "cannot
  blend more than %d layers", and %d is the constant 2. **Certain.**
- A layer is "active" (`0xfffffff005cae96c`) when:
  - its bit is set in the swap request's enable mask (`+0x318`, 4 bits);
  - it has a surface (`+0x888 + 8 * i`);
  - its source rectangle (`+0x11 + 16 * i`: x, y, w, h) has a non-zero
    w and h;
  - its destination rectangle (`+0x51 + 16 * i`) has a non-zero w and h.
- The swap request's four slots and the `Layer_0_CRC` .. `Layer_2_CRC`
  names in a statistics table (`0xfffffff007a67ac8`) belong to the generic
  `UPPipe` code. That code is shared with larger pipes. They do not mean
  the A11 has a third layer.

## 2. Layers onto pipes and z-order (the crossbar)

`IOMFB::UPPipe::layer_crossbar` (`0xfffffff005caf464`) runs at the start
of every swap (called from `program_swap` at `0xfffffff005c76a84`). It fills a
`LayerCrossbar`:
- `+0x0 .. +0xc`: the pipe for each of the four swap layers;
- `+0x10`: per pipe, the swap layer it shows (4 = none; all start at 4);
- `+0x18`: per pipe, a flags word;
- `+0x28`: the number of pipes (2);
- `+0x2c`: the number of pipes used.

The active layers are assigned to the pipes in a fixed order: swap layer
2 first, then 0, then 1, then 3, each to the next free pipe. If more
layers are active than there are pipes, it logs "more than %d active
layers!". Its first branch (`0xfffffff005caf31c`) handles a special case
that maps one layer alone.

`program_swap` (`0xfffffff005c7698c`) then programs GenPipe 0 and GenPipe 1
(`0xfffffff005c76ad8`-`0xfffffff005c76b48`), each with "its" swap layer
from `+0x10` (or none). After them come the Blend block (vtable `+0xd0`),
the ColorManager, AAP and the other blocks.

**The Blend block programs slot k for pipe k** (below). So **the z-order
is the pipe index**: whatever is on GenPipe 1 is drawn over GenPipe 0. K3e
saw the same on the panel. A DRM driver therefore has an immutable zpos:
primary = GenPipe 0, overlay = GenPipe 1 (as patch 0031 does). Either
plane can carry any format or size. Neither is tied to "the full-screen
one".

## 3. GenPipe registers (per layer)

Offsets are from the GenPipe base (`disp0 + 0x50000` or `+ 0x58000`).
All are double-buffered and take effect at the next commit (K3c). "Swap"
means the GenPipe swap programming, `0xfffffff005c6c6d4`. The registers
are written in this order: surface (format, planes, regions; only when
the surface changed), destination, scaler, `+0x7c`, colour stages,
`+0x128`, `+0x4c`-`+0x58`, and the control word `+0x04` last.

| Reg | Contents | Written by | Certainty |
| --- | --- | --- | --- |
| `+0x00` | `0` or `0xffffffff`. All ones only for 'w40a'-class 64-bit RGB, when a pipe capability (pipe vtable `+0x868`) is set and the surface's transfer property is not `0xc` (`0xfffffff005c6b4d8`) | scaler fn `0xfffffff005c6b554` | written: certain; meaning open |
| `+0x04` | control word (below); `0` = layer off | swap, last | certain |
| `+0x08`, `+0x14`, `+0x18`, `+0x80` | saved from the hardware at init (`0xfffffff005c6a990`, iBoot's values) and written back only when the object's restore flag (`+0x3c` bit 4) is set (`0xfffffff005c6c55c`). `+0x80` is also cleared by `0xfffffff005c6bb0c` | | certain; meaning open (fetch/DMA set-up) |
| `+0x0c` | `0` every swap | `0xfffffff005c6ae60` | certain |
| `+0x10` | `0`, except half-float 'RGhA' with a pipe capability (vtable `+0x6b0`): a 16-bit value computed from the constant `0x19999999` (0.1 in 32.32 fixed point) by `0xfffffff005ce1968` | `0xfffffff005c6ae60` | certain; meaning (extended-range scale?) inferred |
| `+0x1c` | format word (section 4) | `0xfffffff005c6ae60` | certain |
| `+0x20 + 4i` | plane i base: (bus address + surface offset) & ~0x3f | `0xfffffff005c6ae60` | certain |
| `+0x28 + 4i` | plane i stride (bytes) | `0xfffffff005c6ae60` | certain |
| `+0x30 + 4i` | plane i source origin `x << 16 \| y` (chroma divided by the format's subsampling, `0xfffffff005c6b388`) | `0xfffffff005c6ae60` | certain |
| `+0x38 + 4i` | plane i source size `w << 16 \| h` | `0xfffffff005c6ae60` | certain |
| `+0x40` | plane 0 `w << 16 \| x` (the source width and x, from the source rectangle) | `0xfffffff005c6ae60` | certain |
| `+0x44` | destination origin on the panel `x << 16 \| y` | `0xfffffff005c6b460` | certain |
| `+0x48` | destination size `w << 16 \| h` | `0xfffffff005c6b460` | certain |
| `+0x4c`, `+0x50`, `+0x54`, `+0x58` | written again from the layer parameters (`+0x18`): eight 10-bit values, two per word (`b << 16 \| a`) | `0xfffffff005c6c55c` | written: certain; meaning open (see open questions) |
| `+0x5c` | `0x100 \| mask` of the active regions programmed below (RGB layers); `0x100` for YCbCr | `0xfffffff005c6ae60` | certain |
| `+0x60 + 4j`, `+0x70 + 4j` | **active region j** (j = 0..3): origin `x << 16 \| y`, size `w << 16 \| h`, in source pixels, mirrored for the flips (`0xfffffff005c6b3c4`). With no regions given, one region = the whole source rectangle | `0xfffffff005c6ae60` | certain |
| `+0x7c` | `0` every swap | swap `0xfffffff005c6cb40` | certain; meaning open |
| `+0x88 + 4k` | plane k source x, `x << 16` | scaler | certain |
| `+0x90 + 4k` | plane k horizontal step, src_w / dst_w in 12.20 (1.0 = `0x100000`) | scaler | certain |
| `+0x98 + 4k` | plane k horizontal inverse, dst_w / src_w in 12.20 | scaler | certain |
| `+0xa0 + 4k` | plane k source y, `y << 16` | scaler | certain |
| `+0xa8 + 4k` | plane k vertical step, src_h / dst_h in 12.20 | scaler | certain |
| `+0xb0` | **colour stage control** (section 6): bit 4 matrix A bypass, bit 8 degamma bypass, bit 12 matrix B bypass, bit 0 = all three bypassed | `0xfffffff005c6c3e0` | certain (the bits); stage names inferred |
| `+0xb4`, `+0xc0`, `+0xe4` | matrix A: 3 pre-offsets, 3x3 coefficients, 3 post-offsets | `0xfffffff005c6befc` | certain |
| `+0xf0`, `+0xfc`, `+0x120` | matrix B: 3 pre-offsets, 3x3, 3 post-offsets | `0xfffffff005c6c1a0` | certain |
| `+0x128` | 1 bit from the GenPipe object's flag byte `+0x10` (bit 1), written when its bit 0 (dirty) is set | swap `0xfffffff005c6cb80` | certain; meaning open |
| `+0x12c` | the same bit, from another setter | `0xfffffff005c6c50c` | certain; meaning open |
| `+0x130` | read only, by GenPipe vtable slot 10 (`0xfffffff005c6cc98`) | | read: certain; layer CRC inferred |
| `+0x134` | never written by iOS's GenPipe code; patch 0031 copies iBoot's `0x00130010` | | open |
| `+0x4000`, `+0x4808`, `+0x5010` | degamma LUT RAM, 3 channels x `0x202` (514) words | `0xfffffff005c6c04c` | certain |
| `+0x5818`, `+0x5c98` | scaler coefficient RAM, horizontal and vertical, 288 words each (32 phases x 9 taps) | scaler | certain |

**The control word `+0x04`** (swap `0xfffffff005c6c94c`-`0xfffffff005c6cad8`).
Bit 31 is the enable. The other bits depend on the format and the pipe's
colour mode:
- **bit 24:** half-float 'RGhA' when the pipe capability (vtable
  `+0x6b0`) is set.
- **bit 16:** set when `0xfffffff005c9f6b4` holds (any format but half
  float, or half float with surface property `0xd`) and either the
  surface is RGB or its property is `0x10`.
- **bit 17:** an RGB surface, when the pipe colour mode (vtable `+0xa0`)
  is 1 or the surface's transfer property (`0xfffffff005ce1860`) is
  `0xc`. Skipped when the colour mode (vtable `+0x928`) is 1.
- **bit 30:** the 'xw'/'tw' wide-gamut YCbCr types, or 10-bit RGB with
  property `0xc`.
- **bits 0, 4, 8 and 12:** from a flags word filled by
  `0xfffffff005cac448`:
  - bit 12 = flag bit 3;
  - bit 8 = flag bit 2, for two-plane 4:2:2;
  - bit 4 = flag bit 1, unless `+0x00` is all ones;
  - bit 0 = flag bit 0, and set only when bits 16 and 17 are equal.

Patch 0031's `0x80000001` for 8-bit RGB matches this. A layer is turned
off in a swap by writing `+0x04` = 0 (`0xfffffff005c6c8e0`, and vtable
slot 5 `0xfffffff005c6c6ac`). That swap also flags it as gone (`+0x7c`
state 2).

## 4. Formats and the format word (`+0x1c`)

`0xfffffff005c6ae60` builds the word from the surface's pixel descriptor
(table `0xfffffff004f86e30`, 32-byte entries; lookup by fourcc in
`0xfffffff005c9e104`). The descriptor fields are:
- `+0`: fourcc;
- `+4`: colour model: 3 RGB, 0 YCbCr full range, 1 video range, 2
  wide ('xw'/'tw'), 4/5 with an alpha plane ('f?a8'/'v?a8'), 7 'l'/'s'
  variants;
- `+8`: layout: 2 32-bit RGB, 0 RGB565, 1 10-bit packed, 3 64-bit
  'w40a', 4 10-bit + alpha plane, 8 half float, 5 4:4:4, 6 4:2:2, 7 4:2:0;
- `+0xc`, `+0x10`: horizontal and vertical chroma subsampling divisors;
- `+0x14`: bytes per pixel (RGB) or bits per component (YCbCr: 8, 10, 12);
- `+0x18`: 0 planar, 1 packed, 2 the three '===' entries (compressed?);
- `+0x1c`: four signed bytes, the component order.

The table holds about 90 formats. They include BGRA, ARGB, RGBA, L565,
w30r, b3a8, RGhA, the 4:2:0, 4:2:2 and 4:4:4 YCbCr formats (420v, 420f,
x420, ...) and packed 'p' variants.

| Bits | Meaning | Certainty |
| --- | --- | --- |
| 0, 14-20 | from `0x001c8001` (default) or the transform tables `0xfffffff004f7d9d0` / `0xfffffff004f7d9b4`, index = layer transform 1..5 | certain |
| 1 | vertical flip: `0xfffffff005c6b3c4` mirrors the active regions vertically when it is set | certain (usage); inferred (meaning) |
| 2 | horizontal flip (as above, horizontally) | as above |
| 13-20 | component order, 2 bits per component from descriptor `+0x1c..+0x1f` (bits 13, 15, 17, 19) | certain |
| 21, 22 | set for RGB surfaces | certain |
| 23 | two planes | certain |
| 25:24 | element size: RGB 2/4/5/8 bytes from table `0xfffffff004f7d998` (0, 1, 3, 2); YCbCr 8/10/12-bit -> 0/1/3 (`0xfffffff005c6ac78`) | certain |
| 27:26 | pixel definition (`0xfffffff005c6ad24`, K3d) | certain |
| 28 | packed YCbCr (`+0x18` = 1) | certain |
| 29 | the '===' layout (`+0x18` = 2), non-RGB only | certain |

The transform values 1 and 3 also swap the scaler's width and height
(`0xfffffff005c6b5f8`), so they are most likely the 90 and 270 degree
rotations. Transform 1, 2 -> bits 0-2 set, 3 -> neither flip, 4 -> bit 1
only, 5 -> bit 2 only. How the hardware rotates is not decoded.
**Rotation: inferred, untested.**

## 5. The scaler

`0xfffffff005c6b554`, for planes k = 0, 1 (luma, chroma). The plane's
rectangle comes from `0xfffffff005c6b388`, divided by the subsampling.
- `+0x90 + 4k` = round(src_w * 2^20 / dst_w)
- `+0x98 + 4k` = round(dst_w * 2^20 / src_w)
- `+0xa8 + 4k` = round(src_h * 2^20 / dst_h)
- `+0x88 + 4k` = x << 16, `+0xa0 + 4k` = y << 16 (the source origin in
  16.16).

There is no vertical inverse register. With a 90/270 transform, w and h
are swapped. iBoot's 1:1 state is `0x100000` in `+0x90`, `+0x94`,
`+0xa8`, `+0xac` (K3e).

**Filters.** A filter index per direction comes from `0xfffffff005c6b89c`:
0 = upscale, 1 = 1:1, 2-8 = downscale buckets by ratio. When the index
changes, `0xfffffff005c6b938` rebuilds a coefficient table in floating
point. It is written in bulk: horizontal to `+0x5818`, vertical to
`+0x5c98`, `0x20 * 9` = 288 words each (counts at `0xfffffff007a5e458` /
`0xfffffff007a5e45c`).
- The kext's static downscale tables are at `0xfffffff007a5e904`, 7 x
  `0x48c` bytes: a header of threshold, ratio and taps (5 or 9), then
  288 signed 16-bit coefficients in 32-bit words, tap-major. Each phase
  sums to `0x1000` (1.0).
- Upscale and 1:1 use other data (`0xfffffff007a60d64`,
  `0xfffffff007a63680`), not decoded.
- A driver should generate its own coefficients in that format (e.g.
  bilinear or Lanczos) rather than copy Apple's tables.
- **Certain** for the registers and RAM. **Inferred** that the RAM word
  format equals the static tables' format.

**Limits** (`verify_scaling`, `0xfffffff005c75c7c`):
- Per axis, dst/src and src/dst must each give an integer quotient of
  at most 4. That accepts anything below 5x.
- iOS publishes `RGBLayer_MinScaleFraction` / `RGBLayer_MaxScale` and the
  YUV pair as 4 / 4 (`0xfffffff005c78b80`), i.e. 1/4x to 4x. Use that.
- `verify_bandwidth` (`0xfffffff005c75a38`) also rejects a layer when
  pixel clock x 2 x display width < video clock x source width ("pixel
  clock is too slow for swap"). It also checks the summed bandwidth
  against two runtime properties.
- `MaxVideoSrcDownscalingWidth` limits downscaled YCbCr sources (value
  from the pipe object `+0x178`, not resolved).
- Formats with `+0x18` = 2 cannot be scaled ("cannot scale passthrough
  formats", `0xfffffff005caea64`).

## 6. The per-layer colour stages (`+0xb0`-`+0x12c`)

Each GenPipe converts its layer to the pipe's working space before
blending. `0xfffffff005c6c3e0` builds `+0xb0` from three stage functions.
Each returns 1 when its stage is not needed:

| Stage | Bypass bit | Registers | What iOS loads |
| --- | --- | --- | --- |
| A: input matrix (`0xfffffff005c6befc`) | 4 | `+0xb4` 3 pre-offsets, `+0xc0` 3x3, `+0xe4` 3 post-offsets | a matrix picked by GenPipe vtable `+0x138` from the surface (its YCbCr matrix), converted by vtable `+0x130` with formats `0x180002` (offsets) and `0xc0004` (coefficients, 1.0 = `0x1000`): the same fixed-point formats as the ColorManager's matrix A (K3f). For RGB it is bypassed |
| B: degamma (`0xfffffff005c6c04c`) | 8 | LUT RAM `+0x4000`, `+0x4808`, `+0x5010`: 514 entries per channel, 24-bit | built by `0xfffffff005ccd504` (the K3f LUT builder) with a function from `0xfffffff004f7d930`. Bypassed unless the pipe colour mode (vtable `+0x928` or `+0xa0`) is 1, or an RGB surface has transfer property `0xc` |
| C: matrix (`0xfffffff005c6c1a0`) | 12 | `+0xf0` 3 pre-offsets, `+0xfc` 3x3, `+0x120` 3 post-offsets | a 3x3 from `0xfffffff004f7d948`, scaled by a per-layer brightness factor (`0xfffffff005cac530`, x 65536). Only when that factor is not 1.0 or the colour mode needs it |

Bit 0 of `+0xb0` is set only when all three are bypassed. GenPipe 1's
reset value `0x1111` is "all bypassed". iBoot's GenPipe 0 has `0x1`.
For plain sRGB RGB layers in colour mode 0, iOS bypasses all three. So
patch 0031's `+0xb0` = 1 already matches iOS. **Certain** for the
register layout and bypass bits. The meaning of mode 1 and of property
`0xc` (probably the extended-range / EDR transfer) is inferred.

Consequence for YCbCr overlays: the layer's own matrix A does the
YCbCr->RGB conversion before blending. The pipe-wide ColorManager (K3f,
bypassed by patch 0042) is not involved.

## 7. The Blend block (`disp0 + 0x60000`)

Reset is `0xfffffff005c6d1e0`, the swap `0xfffffff005c6d270`, and the
single-layer test `0xfffffff005c6d564`.

| Reg | Contents | Certainty |
| --- | --- | --- |
| `0x60004` | 1 = bypass: exactly one active layer, flagged full-screen (its destination equals the panel size, GenPipe flag bit 0, `0xfffffff005c6c858`), and not GenPipe flag bit 4 and not the blend object's `+0x4c`. Else 0 | certain |
| `0x60008`, `0x6000c`, `0x60010` | three 24-bit values from the blend object `+0x3c..+0x44`, written when dirty (`+0x48`); reset 0 | written: certain; background colour inferred |
| `0x60014 + 4k` | slot k (k = pipe index 0, 1): `0x3ffffc00 \| mode << 4 \| (k & 1)` | certain |
| `0x6001c` | 1 bit from the object's flag byte `+0x10` | written: certain; meaning open |
| `0x60020` | read only (`0xfffffff005c6d684`) | Blend CRC inferred |

**Slot mode, bits 5:4:**

| Mode | When iOS uses it |
| --- | --- |
| `00` | the pipe has no layer (slot off; iBoot's slot 1 = `0x01`) |
| `01` (`0x10`) | YCbCr; RGB with non-premultiplied alpha; premultiplied RGB when the crossbar flag bit 30 is set; every slot when bypassed |
| `10` (`0x20`) | RGB with premultiplied alpha (`0xfffffff005c9f924`) |
| `11` (`0x30`) | RGB without alpha (opaque, alpha ignored) |

So `0x10` is straight ("coverage") alpha, `0x20` premultiplied and
`0x30` opaque. That maps directly to DRM's "Coverage", "Pre-multiplied"
and "None" pixel blend modes. The panel confirmed `0x20` and `0x30`
(K3e). `0x10` with real alpha is untested.

Bits 29:10 are always all ones in iOS (no code path changes them). The
most likely meaning is a plane-alpha multiplier (two 10-bit fields?),
which would back DRM's per-plane "alpha" property. **Inferred.** The low
bit is always k. Whether it selects the source pipe (and so could swap
the z-order) is open.

## 8. Committing a multi-layer swap

The whole swap is built in one stream and committed once. `program_swap`
(`0xfffffff005c7698c`) runs the crossbar, both GenPipes, Blend,
ColorManager, AAP, DPB, WPC, PRC, Dither and VFTG. Then
`swap_flush_stream` (`0xfffffff005c76f78`) writes `0x4602c = 0x1000 |
(tag & 0xf) << 8` and flushes (K3c). No register is written per layer to
commit. A layer that goes away in a swap is committed by the same write
(its `+0x04` = 0, its blend slot mode 0). **Certain.** The driver does
the same: all plane registers, then one `0x4602c` write per atomic commit.

## 9. Constraints iOS enforces (`verify_*`, all `UPPipe_H10P`)

| Check | Function | Rule |
| --- | --- | --- |
| layer count | `verify_active_surface_count` `0xfffffff005c76508` | at most 2 active layers |
| tiling | `verify_surfaces` `0xfffffff005c75dd8` | "No tiled surface support": linear only |
| stride | same | every plane's bytes per row a multiple of 64 |
| base | same | every plane's base a multiple of 64; 12-bit packed YCbCr: base and stride a multiple of 128 |
| plane size | same | allocation >= stride x plane height |
| buffer size | same | plane 0: 32 <= w, h <= 65536; height >= source y + source h |
| YCbCr | same | none in overdrive (PRC) mode; with two layers, no YCbCr surface with sRGB primaries ("cannot blend with YCbCr surface using sRGB primaries") |
| source rectangle | `verify_source_dimensions` `0xfffffff005c7617c` | w or h below 32 is widened to 32 (x moved left), not refused; x + w and y + h <= 65536; **w <= 2048**; w x h <= 8388608 (2048 x 4096) |
| active regions | `verify_active_regions` `0xfffffff005c762ec` | RGB surfaces with alpha only; at most 4; each within the source, w 1..2048, h 1..4096 |
| scaling, bandwidth | section 5 | 1/4x..4x per axis; pixel clock check |

Published limits (`0xfffffff005c78d24`, `0xfffffff005c78e60`):
- `MaxSrcRectWidth` 2048, `MaxSrcRectTotal` `0x800000`;
- `MaxSrcBufferWidth` / `Height` 65536;
- `LinearX_Alignment` 64, `LinearY_Alignment` 1;
- `PlaneBaseAlignmentLinear` 64.

**The 2048-pixel source width limit matters for the driver:** a layer
can fetch at most 2048 source pixels per line. The panel is 1125 wide,
so a full-screen layer fits. A wider buffer must be cropped. Patch 0031
checks the stride (<= 32 KiB) but not the source width. Adding
`src_w <= 2048` to the atomic check matches iOS. (Not added as of
2026-12-07; see "Where the driver stands".)

## 10. Interrupts and status

The interrupt filter (`0xfffffff005c75074`, on AIC 220) and its action
(`0xfffffff005c751e8`) handle these bits of `0x45818` (enable
`0x4581c`, K3b). None of them is per layer:

| Bit | iOS's name / use |
| --- | --- |
| 3 | "underrun": logs the frame and line (`0x46034`, `frame << 16 \| line`) and latencies: **GP [`0x46130`, `0x46134`]** (one per GenPipe), BIC `0x46144`, PIODMA `0x46150`, SMMU `0x46154`, REPLAY `0x4614c`, Coord `0x46178`, ReplayDmaStatus `0x4616c`-`0x46174` |
| 10 | swap/frame done (K3d) |
| 11 | "sf_overflow" (failure) |
| 19 | traced and timestamped in the filter (role open) |
| 20 | vblank, timestamped (K3b) |
| 30 | "axi_rd_err" (failure) |
| 31 | "axi_wr_err" (failure) |

A two-layer flip completes like a one-layer flip: at the first bit 10
where the committed state is live (K3d), or when the tag in `0x46030`
bits 11:8 matches. The GP latency counters are the only per-layer status.
They say which layer was late when an underrun happens, which helps when
a large or downscaled overlay starves the fetch.

## Corrections to K3e

- **`+0x60 + 4j` / `+0x70 + 4j` are active regions, not per-plane
  copies.** They are up to four rectangles of the source that hold
  visible content, with the mask in `+0x5c` bits 3:0. They exist only
  for RGB layers with alpha. With no regions, region 0 is the whole
  source (what patch 0031 writes). A driver can keep doing that. Damage
  clips could later become regions so the pipe skips transparent areas
  (inferred benefit).
- **`+0xb0`-`+0x12c` are not the scaler.** The scaler is
  `+0x88`-`+0xac` plus the coefficient RAM at `+0x5818`/`+0x5c98`.
  `+0xb0` is the per-layer colour stage control (bypass bits) and
  `+0xb4`-`+0x12c` are the two matrices. K3e's first overlay test saw a
  stretched image until `+0x90`/`+0x94`/`+0xa8`/`+0xac` were set to 1.0.
  That fits: those are the step registers.
- `+0x98`/`+0x9c` (the horizontal inverse step) are not written by patch
  0031. They worked unscaled with whatever GenPipe 1 held. For scaling
  they must be written.

## Open questions

(All still open on 2026-12-07: no phone session on the display layers
followed this note.)

- `+0x00`, `+0x7c`, `+0x128`, `+0x12c`, `+0x134`, `0x6001c`: written
  (or, for `+0x134`, kept) by iOS, meaning unknown. Reading GenPipe 0 and
  1 in iBoot's state (read-only) would show their defaults.
- `+0x4c`-`+0x58` (eight 10-bit values from the layer parameters): their
  meaning is open (10-bit fields suggest small pixel distances, e.g.
  corner radii or an edge mask). Find who fills layer parameter `+0x18` (`0xfffffff005cbc1bc` /
  `0xfffffff005cbc30c`, called at the start of the swap).
- Blend slot bits 29:10 as plane alpha, and the low bit as source select:
  untested.
- The scaler RAM word format (same as the static tables?), and the
  upscale/1:1 filter data.
- What the transform values 1-5 do to the fetch (rotation) beyond the
  flip bits.
- `0xfffffff005cac448`'s flags (control bits 0, 4, 8, 12) and
  `0xfffffff005ce1860` / `0xfffffff005ce189c` (surface properties
  compared with `0xc`, `0xd`, `0x10`: most likely transfer function and
  colour space).
- Bit 19 of the status register.

## First driver experiments

(A plan of 2026-11-26. None of the four steps has been run as of
2026-12-07: the driver has not changed since 2026-11-25 and the test
tool `kms-flip` not since 2026-11-22. Part of step 1 was already known
from the reads of 2026-11-22 (K3e): GenPipe 0's steps of 1.0 and `+0xb0`
= 1, GenPipe 1's zeros and `+0xb0` = `0x1111`.)

The second layer works already (patch 0031). What iOS's code adds is
**scaling** and **YCbCr** on a layer, and a correct blend mode for straight
alpha. In order:

1. **Read-only first** (`regread`): dump GenPipe 0 and 1 in iBoot's
   state, to get the defaults iOS saves and restores and the scaler state.
   - `disp0 + 0x50000` and `+ 0x58000`, `0x140` bytes each: `+0x00`,
     `+0x08`, `+0x14`, `+0x18`, `+0x80`, `+0x98`/`+0x9c`, `+0xb0`,
     `+0x134`;
   - the first words of `+0x5818`, `+0x5c98` and `+0x4000` in both;
   - expected: GenPipe 0's coefficient RAM holds iBoot's 1:1 filter;
     GenPipe 1's is zero or a reset pattern.
2. **A 2x upscaled overlay** (`kms-flip overlay` with a 256 x 256 buffer
   shown at 512 x 512). On GenPipe 1, besides what patch 0031 writes
   (same order, same single commit):
   - `+0x88`, `+0x8c` = src_x << 16; `+0xa0`, `+0xa4` = src_y << 16;
   - `+0x90`, `+0x94` = `0x80000` (0.5);
   - `+0x98`, `+0x9c` = `0x200000` (2.0);
   - `+0xa8`, `+0xac` = `0x80000`;
   - `+0x48` = 512 << 16 | 512;
   - `+0x5818` and `+0x5c98`: 288 words each of our own 9-tap / 32-phase
     filter (tap-major, phase sums `0x1000`). A bilinear filter is enough
     for a first test: per phase p, taps 4 and 5 = `0x1000 * (32 - p) /
     32` and `0x1000 * p / 32`, all others 0.
   - On the panel: the square twice as large, and smooth (bilinear), not
     blocky.
   - If it shows stretched stripes, the steps are wrong.
   - If it shows ringing, noise or a black square, the coefficient
     layout differs (try phase-major, then copy GenPipe 0's RAM from
     step 1 to compare).
   - Then 1/2x downscale (steps 2.0 / 0.5, a box-like filter) and the
     4x / 1/4x limits.
3. **Straight alpha:** slot 1 mode `0x10` with a non-premultiplied
   ARGB8888 buffer (50 % green over the stripes). It should look the
   same as the premultiplied buffer K3e showed. If it looks too bright,
   `0x10` is not coverage blending.
4. **NV12 on the overlay** (video for drm_hwcomposer). Do it after 2, since
   chroma uses plane 1 of each register pair:
   - format word for '420v' by the K3d rules (bit 23 for two planes,
     bits 21/22 clear, element size 0);
   - `+0x20`/`+0x24` and `+0x28`/`+0x2c` for the Y and CbCr planes;
     `+0x30`/`+0x34` and `+0x38`/`+0x3c` with the chroma rectangle halved;
     scaler plane 1 with the halved width;
   - `+0x5c` = `0x100`;
   - matrix A with BT.601/709 coefficients in 4.12 and offsets in 2.24,
     and `+0xb0` = `0x1100` (A on, degamma and matrix B bypassed);
   - blend mode `0x10`.
   - On the panel: correct colours (a test card with known Y/Cb/Cr
     bars). A green or purple cast means the chroma order or matrix sign
     is wrong.
