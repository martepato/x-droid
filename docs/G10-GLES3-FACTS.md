# OpenGL ES 3.0: hardware facts from Apple's A11 Metal driver (static)

What the A11 ("G10P") needs for OpenGL ES 3.0 that `docs/MESA-G10.md`
("OpenGL ES 3.0: what is missing") lists as coming from iOS, read
statically from `AGXMetalA11` in the iOS **16.7.16** dyld shared cache
(`.cache/ios/dyld/`, `tools/re/dsc.py` with its local symbols; addresses
are cache addresses, as elsewhere in `docs/GPU.md`). The phone runs 16.1.1:
tables and encodings are expected to be the same, struct offsets may not
be. Nothing here was run on the phone when it was written (2026-11-26).

**Status (2026-12-07):** the driver has since used almost all of this,
and OpenGL ES 3.0 runs on the phone (2026-11-28: dEQP-GLES3 44570 pass, 0
fail, `docs/MESA-G10.md`). Facts the driver uses are thereby confirmed on
the hardware; dated notes at the items say which. By section:

1. **Format codes.** The texture table is in the driver (Mesa `0075`,
   `xd_texture.c`), and so are the PBE channels, types, selects and the
   sRGB bit (Mesa `0092`, `xd_rt.c`). The integer and float targets were
   also captured from iOS (`docs/G10-CAPTURES-SET4.md` section 3.1): the
   words match. The tile format codes are Apple's driver's own numbering
   (they show in iOS's captured draw-buffer words). x-droid's driver does
   not need them: the fragment shader's store takes a different format
   number (`docs/G10-TILE-STORES.md`), and the tile layout follows from
   the sizes and alignments.
2. **Image descriptors.** 2D arrays, 3D textures and depth cube maps
   work on the phone as described (Mesa `0077`, `0078`). The 3D slice
   layout, open here, was settled by dEQP. 1D textures, cube arrays and
   the multisample dimension are not used by the driver.
3. **Render targets.** One PBE descriptor per attachment, the tile pixel
   layout and the `71` store with I = the slot are confirmed by iOS
   captures and on the phone (kernel patch 0057, Mesa `0092`). K, open
   here, was measured on the phone (Mesa `0094`, `0095`). One statement
   was too wide: a multisampled target's descriptor has dimension 4, not
   2 (capture, note at the item).
4. **Occlusion queries.** Captured from iOS and running (kernel patch
   0056, Mesa `0083`); the notes of 2026-11-27 and 2026-11-28 are in the
   section.
5. **Instancing and restart.** Captured from iOS
   (`docs/G10-CAPTURES-SET4.md` section 8) and in the driver's draw
   command since Mesa `0115`: the instance count, and hardware restart in
   strips with 16- and 32-bit indices.

Still unconfirmed or open on 2026-12-07: the sRGB bits' single meanings;
RGB9E5 as a render target; image state word 2 bits 36-51; the PBE's
internal sint 16x2 mode and the flags over 64 bytes per pixel; byte 1's
low bits in the `71` store and what K Apple's own shader picks; 8-bit
hardware indices and `start_present`. Each is marked where it stands.

Each fact says where it comes from and how sure it is:

- **certain**: read directly from the code or a data table, no
  interpretation beyond what the instructions do;
- **likely**: the code is clear but the meaning of a field is inferred
  (from names, from matching values we already confirmed on the GPU, or
  from the PowerVR Rogue layouts in Mesa's `src/imagination/csbgen`, which
  `docs/GPU.md` already found G10's VDM and PPP to follow);
- **open**: not settled statically.

Cross-checks against values already confirmed on the GPU are noted; where
a decoded value reproduces a descriptor the lab or the driver already uses
successfully, that raises a "likely" to near certain.

How to repeat the reads: `dsc.Cache().local_symbols(...)` for the names,
`dsc.dis()` / capstone for the code; the format records are 96-byte
structs returned by `AGX::G10::TextureFormatTable::chooseTextureFormatOBJC`
(`0x209f54194`: index `MTLPixelFormat - 1` into a halfword jump table at
`0x209f6fda2`, each case `adrp/add x0` of a record; out-of-range and
unsupported formats return the empty record `0x209f75650`).

## 1. Texture and render-target format codes

### The format record (certain for the values, likely for the names)

`TextureFormatTable` records (96 bytes) hold everything the image-state
and PBE encoders take. Fields used below:

| offset | content | used by |
| --- | --- | --- |
| `+0x00` | **channel code** (Asahi-style layout code; the image state's word 0 bits 5-11) | texture image state |
| `+0x08` | **texture type**: 0 unorm, 1 snorm, 2 uint, 3 sint, 4 float, 5 extended range (XR) | image state word 0 bits 12-14 |
| `+0x10` | **PBE type** (same numbering) | `FramebufferGen3` passes it to `pbeState` (`0x209e9d754`) |
| `+0x18` | planes (2 for Depth32Float_Stencil8) | `pbeState` asks for a second plane address when > 1 |
| `+0x1c` | component count | tile layout (`buildDrawBufferState`) |
| `+0x20` | **tile format code** (how the colour sits in the tile buffer; table below) | `FramebufferCompilerConfigGen3::buildDrawBufferState` (`0x209e096a0`) |
| `+0x28` | **PBE channel code** (equal to `+0x00` in every record) | `pbeState` -> PBE word 0 bits 5-11 |
| `+0x30` | bytes per pixel << 8, low byte flags (5 = depth, `0x105` stencil) | |
| `+0x40` | **texture swizzle** | image state |
| `+0x44` | **PBE swizzle** | `pbeState` -> PBE channel selects |
| `+0x50` | 1 = 16-bit depth, 2 = 32-bit float depth | |
| `+0x54` | **gamma (sRGB) code**: 1 for R8 sRGB, 2 for RG8 sRGB, 3 for RGBA/BGRA sRGB | image state word 1 bits 44-45; PBE word 1 bit 42 |
| `+0x58` | bytes per block (low byte), second plane's bytes in bits 8+ | |

Swizzles are four 3-bit fields at bits 6, 9, 12, 15 (for output R, G, B,
A): 0 = constant 0, 1 = constant 1, 2-5 = memory channel 0-3. In the table
below a swizzle is written as four letters where R, G, B, A mean memory
channel 0, 1, 2, 3 (channel 0 = the lowest bits) and 0/1 the constants: so
BGRA8's texture swizzle "BGRA" means output R reads channel 2.

### The decoded table (certain: data read from the records)

Compressed formats are left out; Depth24Unorm_Stencil8 and X24_Stencil8
have no record on the A11 (empty record), X32_Stencil8 shares Stencil8's.

| MTLPixelFormat | record | channels `+0x00` | texture type `+0x08` | PBE type `+0x10` | texture swizzle `+0x40` | PBE swizzle `+0x44` | gamma `+0x54` | bytes `+0x58` | tile code `+0x20` |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A8Unorm (1) | `0x209f74140` | `0x00` (0) | 0 unorm | 0 unorm | 000R | RRRR | 0 | 1 | `0x3` |
| R8Unorm (10) | `0x209f741a0` | `0x00` (0) | 0 unorm | 0 unorm | R001 | RRRR | 0 | 1 | `0x3` |
| R8Unorm_sRGB (11) | `0x209f74260` | `0x00` (0) | 0 unorm | 0 unorm | R001 | RRRR | 1 | 1 | `0x3` |
| R8Snorm (12) | `0x209f74320` | `0x00` (0) | 1 snorm | 1 snorm | R001 | RRRR | 0 | 1 | `0x2` |
| R8Uint (13) | `0x209f74a40` | `0x00` (0) | 2 uint | 0 unorm | R001 | RRRR | 0 | 1 | `0x5` |
| R8Sint (14) | `0x209f74aa0` | `0x00` (0) | 3 sint | 0 unorm | R001 | RRRR | 0 | 1 | `0x4` |
| R16Unorm (20) | `0x209f727c0` | `0x09` (9) | 0 unorm | 0 unorm | R001 | RRRR | 0 | 2 | `0x7` |
| R16Snorm (22) | `0x209f728e0` | `0x09` (9) | 1 snorm | 1 snorm | R001 | RRRR | 0 | 2 | `0x6` |
| R16Uint (23) | `0x209f722e0` | `0x09` (9) | 2 uint | 2 uint | R001 | RRRR | 0 | 2 | `0x9` |
| R16Sint (24) | `0x209f72340` | `0x09` (9) | 3 sint | 3 sint | R001 | RRRR | 0 | 2 | `0x8` |
| R16Float (25) | `0x209f71f80` | `0x09` (9) | 4 float | 4 float | R001 | RRRR | 0 | 2 | `0xc` |
| RG8Unorm (30) | `0x209f74200` | `0x0a` (10) | 0 unorm | 0 unorm | RG01 | RGRR | 0 | 2 | `0x3` |
| RG8Unorm_sRGB (31) | `0x209f742c0` | `0x0a` (10) | 0 unorm | 0 unorm | RG01 | RGRR | 2 | 2 | `0x3` |
| RG8Snorm (32) | `0x209f74380` | `0x0a` (10) | 1 snorm | 1 snorm | RG01 | RGRR | 0 | 2 | `0x2` |
| RG8Uint (33) | `0x209f74b00` | `0x0a` (10) | 2 uint | 0 unorm | RG01 | RGRR | 0 | 2 | `0x5` |
| RG8Sint (34) | `0x209f74b60` | `0x0a` (10) | 3 sint | 0 unorm | RG01 | RGRR | 0 | 2 | `0x4` |
| B5G6R5Unorm (40) | `0x209f71d40` | `0x0b` (11) | 0 unorm | 0 unorm | BGR1 | BGRR | 0 | 2 | `0xe` |
| A1BGR5Unorm (41) | `0x209f71da0` | `0x0d` (13) | 0 unorm | 0 unorm | ABGR | ABGR | 0 | 2 | `0xe` |
| ABGR4Unorm (42) | `0x209f71e60` | `0x0c` (12) | 0 unorm | 0 unorm | ABGR | ABGR | 0 | 2 | `0xe` |
| BGR5A1Unorm (43) | `0x209f71e00` | `0x0e` (14) | 0 unorm | 0 unorm | BGRA | BGRA | 0 | 2 | `0xe` |
| R32Uint (53) | `0x209f723a0` | `0x21` (33) | 2 uint | 2 uint | R001 | RRRR | 0 | 4 | `0xb` |
| R32Sint (54) | `0x209f72400` | `0x21` (33) | 3 sint | 3 sint | R001 | RRRR | 0 | 4 | `0xa` |
| R32Float (55) | `0x209f720a0` | `0x21` (33) | 4 float | 4 float | R001 | RRRR | 0 | 4 | `0x11` |
| RG16Unorm (60) | `0x209f72820` | `0x23` (35) | 0 unorm | 0 unorm | RG01 | RGRR | 0 | 4 | `0x7` |
| RG16Snorm (62) | `0x209f72940` | `0x23` (35) | 1 snorm | 1 snorm | RG01 | RGRR | 0 | 4 | `0x6` |
| RG16Uint (63) | `0x209f72460` | `0x23` (35) | 2 uint | 2 uint | RG01 | RGRR | 0 | 4 | `0x9` |
| RG16Sint (64) | `0x209f724c0` | `0x23` (35) | 3 sint | 3 sint | RG01 | RGRR | 0 | 4 | `0x8` |
| RG16Float (65) | `0x209f71fe0` | `0x23` (35) | 4 float | 4 float | RG01 | RGRR | 0 | 4 | `0xc` |
| RGBA8Unorm (70) | `0x209f71b00` | `0x28` (40) | 0 unorm | 0 unorm | RGBA | RGBA | 0 | 4 | `0x3` |
| RGBA8Unorm_sRGB (71) | `0x209f71c20` | `0x28` (40) | 0 unorm | 0 unorm | RGBA | RGBA | 3 | 4 | `0x3` |
| RGBA8Snorm (72) | `0x209f71f20` | `0x28` (40) | 1 snorm | 1 snorm | RGBA | RGBA | 0 | 4 | `0x2` |
| RGBA8Uint (73) | `0x209f74bc0` | `0x28` (40) | 2 uint | 0 unorm | RGBA | RGBA | 0 | 4 | `0x5` |
| RGBA8Sint (74) | `0x209f74c20` | `0x28` (40) | 3 sint | 0 unorm | RGBA | RGBA | 0 | 4 | `0x4` |
| BGRA8Unorm (80) | `0x209f71b60` | `0x28` (40) | 0 unorm | 0 unorm | BGRA | BGRA | 0 | 4 | `0x3` |
| BGRA8Unorm_sRGB (81) | `0x209f71c80` | `0x28` (40) | 0 unorm | 0 unorm | BGRA | BGRA | 3 | 4 | `0x3` |
| RGB10A2Unorm (90) | `0x209f744a0` | `0x26` (38) | 0 unorm | 0 unorm | RGBA | RGBA | 0 | 4 | `0x13` |
| RGB10A2Uint (91) | `0x209f725e0` | `0x26` (38) | 2 uint | 2 uint | RGBA | RGBA | 0 | 4 | `0x12` |
| RG11B10Float (92) | `0x209f74440` | `0x25` (37) | 4 float | 4 float | RGB1 | RGBA | 0 | 4 | `0x15` |
| RGB9E5Float (93) | `0x209f743e0` | `0x27` (39) | 4 float | 4 float | RGB1 | RGBA | 0 | 4 | `0x14` |
| BGR10A2Unorm (94) | `0x209f74500` | `0x26` (38) | 0 unorm | 0 unorm | BGRA | BGRA | 0 | 4 | `0x13` |
| RG32Uint (103) | `0x209f72520` | `0x31` (49) | 2 uint | 2 uint | RG01 | RGRR | 0 | 8 | `0xb` |
| RG32Sint (104) | `0x209f72580` | `0x31` (49) | 3 sint | 3 sint | RG01 | RGRR | 0 | 8 | `0xa` |
| RG32Float (105) | `0x209f72100` | `0x31` (49) | 4 float | 4 float | RG01 | RGRR | 0 | 8 | `0x11` |
| RGBA16Unorm (110) | `0x209f72880` | `0x32` (50) | 0 unorm | 0 unorm | RGBA | RGBA | 0 | 8 | `0x7` |
| RGBA16Snorm (112) | `0x209f729a0` | `0x32` (50) | 1 snorm | 1 snorm | RGBA | RGBA | 0 | 8 | `0x6` |
| RGBA16Uint (113) | `0x209f72640` | `0x32` (50) | 2 uint | 2 uint | RGBA | RGBA | 0 | 8 | `0x9` |
| RGBA16Sint (114) | `0x209f726a0` | `0x32` (50) | 3 sint | 3 sint | RGBA | RGBA | 0 | 8 | `0x8` |
| RGBA16Float (115) | `0x209f72040` | `0x32` (50) | 4 float | 4 float | RGBA | RGBA | 0 | 8 | `0xc` |
| RGBA32Uint (123) | `0x209f72700` | `0x38` (56) | 2 uint | 2 uint | RGBA | RGBA | 0 | 16 | `0xb` |
| RGBA32Sint (124) | `0x209f72760` | `0x38` (56) | 3 sint | 3 sint | RGBA | RGBA | 0 | 16 | `0xa` |
| RGBA32Float (125) | `0x209f72160` | `0x38` (56) | 4 float | 4 float | RGBA | RGBA | 0 | 16 | `0x11` |
| Depth16Unorm (250) | `0x209f72220` | `0x09` (9) | 0 unorm | 0 unorm | RRR1 | RRRR | 0 | 2 | `0x7` |
| Depth32Float (252) | `0x209f721c0` | `0x21` (33) | 4 float | 4 float | RRR1 | RRRR | 0 | 4 | `0x11` |
| Stencil8 (253) | `0x209f749e0` | `0x00` (0) | 2 uint | 0 unorm | R001 | RRRR | 0 | 1 | `0x5` |
| Depth32Float_Stencil8 (260) | `0x209f72280` | `0x21` (33) | 4 float | 4 float | RRR1 | RGBA | 0 | 4 + 1 | `0x11` |
| BGRA10_XR (552) | `0x209f72dc0` | `0x32` (50) | 5 xr | 5 xr | BGRA | BGRA | 0 | 8 | `0xf` |
| BGRA10_XR_sRGB (553) | `0x209f72e20` | `0x32` (50) | 5 xr | 5 xr | BGRA | BGRA | 3 | 8 | `0xf` |
| BGR10_XR (554) | `0x209f72ee0` | `0x26` (38) | 5 xr | 5 xr | BGR1 | BGRR | 0 | 4 | `0xf` |
| BGR10_XR_sRGB (555) | `0x209f72e80` | `0x26` (38) | 5 xr | 5 xr | BGR1 | BGRR | 3 | 4 | `0xf` |

Cross-checks (all match): the driver's channel codes (`xd_texture.c`:
`0x28`, `0x0b`, `0x0c`, `0x0d`, `0x0e`, `0x00`, `0x0a`, depth `0x21`/type 4
and `0x09`/type 0); docs/GPU.md's "format code" in bits 5-11 (BGRA8 40 =
`0x28`, RGBA16F 50 = `0x32`, BGR10A2 38 = `0x26`); and the PBE channel
selects the lab found by hand for BGRA8 (2, 1, 0, alpha 3) and RGBA8
(0, 1, 2, 3) are exactly what `PBEStateEncoderGen4<G10>::StateFields` makes
from the records' `+0x44` swizzles (below).

So the image state's 7-bit field at word 0 bits 5-11 is the channel code
and the 3-bit field at 12-14 the type; "format code" in docs/GPU.md is
`channels` with type 0. RGBA16F's image-state low half `0x464a` = channels
`0x32` << 5 | type 4 << 12 | 2D twiddled (`0x0a`).

### Points worth noting

- **Integer formats** (certain): texture type 2 (uint) / 3 (sint) with the
  same channel code as the normalized format. In the **PBE** the 8-bit
  integer formats (R8/RG8/RGBA8 Uint/Sint, Stencil8) use **type 0**
  (unorm), the 16- and 32-bit ones and RGB10A2Uint types 2/3. Likely: the
  PBE copies 8-bit tile bytes raw, and only the wider formats need the
  integer type to pick the right width.
  Confirmed 2026-11-28: iOS's captured PBE words have type 0 for RGBA8Uint
  and types 2, 3 and 4 for the wider formats
  (`docs/G10-CAPTURES-SET4.md` section 3.1), and the driver renders into
  all of them with these types (Mesa `0092`, with the end-of-tile K of
  Mesa `0094` and `0095`). Sampling the integer textures: Mesa `0075`.
- **Half float** (certain): channel codes `0x09` (R16), `0x23` (RG16),
  `0x32` (RGBA16) with type 4. There is **no filterable flag** in the
  record or in the image state: linear filtering is entirely the sampler's
  (mag bit 23, min bit 25, mip bits 27/28, docs/GPU.md). The device
  reports `-[AGXA11FamilyDevice isFloat32FilteringSupported]` = 0
  (`0x209e22444`, `mov w0, #0`), so 32-bit float textures must not be
  linearly filtered (ES 3.0 does not require it); 16-bit float filtering is
  supported (Metal's A11 feature set; nothing in the driver gates it).
  In the driver since Mesa `0075` (2026-11-26): half floats filter
  linearly, 32-bit floats are not offered with linear filtering.
- **sRGB is not a format code** (certain): the sRGB formats have the same
  channel code and type 0 as their linear formats, plus the gamma code at
  `+0x54`. In the **image state** (`ImageStateEncoderGen3<G10>::
  ImageStateFields`, `0x209ea0d60`: table of four qwords at `0x209f70850`
  indexed by gamma - 1) word 1 bits 44-45 = **1 for gamma 3 (RGBA8/BGRA8
  sRGB)**, 3 for gamma 1 or 2 (R8/RG8 sRGB) and 4. Likely: bit 44 = decode
  R, G, B; bit 45 = decode alpha too (set only for formats without alpha,
  whose last channel is a colour). In the **PBE** (`StateFields`
  `0x209df52a0`) word 1 **bit 42 = gamma != 0** (sRGB encode on store).
  `FramebufferGen3` passes gamma 0 instead when the attachment's flag bit 8
  (attachment word `+0x530`) is set (`0x209e9d720`).
  On the phone: the driver sets word 1 bits 44-45 to 1 for RGBA8/BGRA8
  sRGB and to 3 for R8/RG8 sRGB (Mesa `0075`), and PBE word 1 bit 42 for
  sRGB targets drawn through its own tile programs (Mesa `0092`); sRGB
  textures and targets pass dEQP-GLES3. What bit 44 and bit 45 each do
  alone is still only the reading above. No sRGB target was captured from
  iOS.
- **RGB10A2** (certain): channels `0x26` for RGB10A2Unorm (type 0),
  RGB10A2Uint (type 2) and BGR10A2Unorm (type 0, BGRA swizzle). The tile
  format differs: unorm `0x13` (4 packed bytes in the tile), uint `0x12`,
  which `buildDrawBufferState` remaps to `0x9` (four uint16 in the tile, 8
  bytes; `0x209e09780`).
  Confirmed on the phone 2026-11-28: RGB10A2 unorm as 4 packed tile bytes,
  RGB10A2Uint as four uint16, which the end-of-tile store packs correctly
  only with K 1 (Mesa `0092`, `0095`).
- **RG11B10F** (certain): channels `0x25`, type 4, texture swizzle RGB1,
  tile code `0x15` (4 bytes). **RGB9E5**: channels `0x27`, type 4, tile code
  `0x14` (4 bytes). Both have a PBE swizzle, i.e. the driver can render to
  them; whether Metal exposes RGB9E5 as renderable on the A11 is not
  checked (ES 3.0 does not need it).
  Both are sampled on the phone (Mesa `0075`). The driver renders into
  RG11B10Float (Mesa `0092`); rendering into RGB9E5 is still not tried.
- **Depth** (certain): Depth32Float = channels `0x21`, type 4; Depth16 =
  `0x09`, type 0; Depth32Float_Stencil8 = the same depth plane plus a
  second plane of 1 byte per pixel (`+0x18` = 2, `+0x58` = `0x104`);
  Stencil8 (and X32_Stencil8, the stencil view of the combined format) =
  channels `0x00`, texture type 2 (uint). Depth24_Stencil8 does not exist on
  the A11. The texture swizzle for depth is RRR1 (Metal); GL ES wants
  (d, 0, 0, 1), a swizzle the driver chooses.
  On the phone since Mesa `0078` (2026-11-27): depth cube maps and 2D
  arrays with these codes; GL's 24-bit depth formats and
  DEPTH32F_STENCIL8 are stored as floats and converted in the transfers.
  A separate Stencil8 buffer as a stencil plane: Mesa `0092` with kernel
  patch 0057.
- **Per-format swizzle fields** (certain): the image state takes the
  record's `+0x40` swizzle through four tables (`0x209f707d0`, `...870`,
  `...810`, `...8b0`, index = 3-bit component ^ 4): word 0 bits 15, 18, 21,
  24 = 0-3 a channel, 4 one, 5 zero (as the driver already does). The PBE
  takes `+0x44` (below).

### Tile format codes (certain: `buildDrawBufferState` `0x209e096a0`)

`+0x20` is what the compiler is told about each colour attachment (it
decides the fragment shader's tile stores). The driver lays the
attachments out in the tile pixel from it (jump tables `0x209f6e5cb` size,
`0x209f6e5df` alignment, index code - 2):

| code | formats | bytes in the tile | alignment |
| --- | --- | --- | --- |
| 2, 3, 4, 5 | snorm8, unorm8 (only code with the sRGB bit), sint8, uint8 | 1 per component | 1 |
| 6, 7, 8, 9 | snorm16, unorm16, sint16, uint16 | 2 per component | 2 |
| `0xa`, `0xb` | sint32, uint32 | 4 per component | 4 |
| `0xc` | float16 | 2 per component | 2 |
| `0xd`, `0xe`, `0xf`, `0x10` | `0xe`: 565 / 4444 / 5551 / 1555; `0xf`: XR | 2 per component | 2 |
| `0x11` | float32 (and Depth32Float) | 4 per component | 4 |
| `0x12` | RGB10A2Uint, treated as `0x9` | (8) | (2) |
| `0x13`, `0x14`, `0x15` | RGB10A2 unorm, RGB9E5, RG11B10F | 4 packed | 4 |

## 2. Image descriptors for arrays, 3D and cube depth

`ImageStateEncoderGen3<kAGXRevG10>::ImageStateFields` (`0x209ea0b18`,
24 bytes out). Its first argument packs a layout byte (0 linear, 1
twiddled, 2/3 other tiled layouts), a texture kind byte (1 1D, 2 2D, 3 3D,
4 cube) and a flags byte (bit 0 array, bit 1 multisample, bit 2 a further
2D variant).

**Dimension, word 0 bits 0-2** (certain, jump table `0x209f6e5f3`):

| kind | flags | dimension |
| --- | --- | --- |
| 1D | - / array | 0 / 1 |
| 2D | - (or bit 2) | 2 |
| 2D | array | 3 |
| 2D | multisample | 4 |
| 3D | - | 5 |
| cube | - / array | 6 / 7 |

A linear layout allows only 2D (2) and 2D array (3).

**Word 0** (certain): bit 3 = twiddled (layout 1), channels << 5, type
<< 12, swizzle at 15/18/21/24, width - 1 at bits 27-40, height - 1 at
41-54 (14 bits each; width and height swap for rotations 1 and 3),
levels - 1 at 59-62, bit 63 = levels > 1. This is the layout the driver
already uses.

**Word 1** (certain unless noted):

- bits 2-37: address >> 2 (16-byte aligned, low 2 bits clear);
- bits 0-1: (fifth unsigned argument >> 2) & 3: open (0 in the driver so
  far). From the captures of 2026-11-28: in a multisampled texture's
  image state these bits are 0 at 2 samples and 1 at 4
  (`docs/G10-CAPTURES-SET4.md` section 5.2), which is what a sample count
  gives in this formula, so the argument is likely the sample count. The
  driver has no multisampled image states and keeps 0;
- bits 38-43: multisample fields (only for 2D with flags bit 2);
- bits 44-45: sRGB (above);
- **bits 46-61, twiddled: slices - 1, where slices = the array length when
  it is 2 or more, else the depth argument** (`0x209ea0d8c`): so a 2D array
  puts layers - 1 there and a 3D texture depth - 1 (likely; the argument
  order follows the mangled signature, which matches every other field);
  for a cube the array length is 1 (no field needed; the driver's cube
  maps already work with 0 there);
- bits 46-61, linear: row pitch / 16 - 1;
- **bit 62** (twiddled or layout 2, and array, 3D or cube): set when the
  per-slice size (first `unsigned long` argument) is 16 KiB or more:
  slices are then 16 KiB aligned, else 128 bytes (the cube-face rule the
  driver already uses, now known to apply to 2D arrays and 3D textures;
  confirmed on the phone 2026-11-27, Mesa `0077`);
- bit 63 = not twiddled; then **word 2** = an address-like value >> 4 in
  bits 0-35 and (third `unsigned long` argument - 1) in bits 36-51. The
  driver puts the layer stride / 16 there for linear textures; the 36-51
  field (likely the linear array length) is open (still open on
  2026-12-07: the driver's layered textures are all twiddled).

**There is no layer-stride field for twiddled textures**: the stride is
implied (the slice size rounded to 128 bytes or 16 KiB). What one slice
holds for a mipmapped 3D texture (each level's depth halves) is open: the
cube/array rule "each slice holds all its levels" is known, for 3D it is
not (see `InterchangeTiledMemory::getPlaneSize` `0x209f581cc`, not read).
**Settled on the phone (2026-11-27, Mesa `0077`):** each 3D slice holds
all its levels too, exactly as array layers do: dEQP-GLES3's
texture.filtering.3d (438 cases, mipmapped) and texture.format.sized.3d
(102) all pass with that layout, and 2D arrays with dimension 3 and
layers - 1 at word 1 bits 46-61 (filtering.2d_array 222/222).

**Cube depth textures** (likely): nothing special in the encoder: dimension
6 with the depth format's channel code (`0x21` float / `0x09` unorm), as
the driver's cube colour maps and 2D depth textures already do. Shadow
comparison is the sampler's (compare bits 39-42, docs/GPU.md).
Confirmed on the phone 2026-11-27, Mesa `0078`: depth cube maps and depth
2D arrays as twiddled textures with these codes, and the sampler's
compare function at bits 39-41 (less 0, greater 1, lequal 2, gequal 3,
equal 4, notequal 5, always 6, never 7) with the enable at bit 42;
dEQP-GLES3's texture.shadow cases pass for 2D, 2D arrays and cube maps.

Two more rules for layered textures came from the phone, not from this
reading (2026-11-28): the sampler finds a slice as if it held every level
of GL's full chain, however many were allocated (Mesa `0102`), and an
image state cannot start a layered texture at a base level above 0, so
such a view samples its own copy of the levels (Mesa `0108`).

## 3. Render targets (PBE) and multiple render targets

### The PBE descriptor per attachment (certain)

`AGX::FramebufferGen3::FramebufferGen3` (`0x209e9cdf8`) loops over the
colour attachment mask (`[config+0x954]`, one bit per attachment, up to 8)
and for attachment i calls `TextureGen2::pbeState` (`0x209e085b0`) with the
texture's format record (`[texture+0xc8]`):

| `pbeState` argument | value |
| --- | --- |
| channels | record `+0x28` |
| type | record `+0x10` (64-bit load, high half 0) |
| swizzle | record `+0x44` |
| gamma | record `+0x54` (0 if the attachment's flag bit 8 is set) |
| level, slice, depth plane | the attachment's `+0x48`, `+0x4c`, `+0x50` |
| planes > 1 | record `+0x18` > 1: a second plane's address (stencil) |

Exception (`0x209e9d730`): attachments whose bit is set in
`[framebuffer+0xbe8]` get channels `0x23`, type 3, swizzle RGBA, i.e. a
sint 16x2 view (an internal mode; open what for; still open on
2026-12-07, the driver has no use for it).

`PBEStateEncoderGen4<kAGXRevG10>::StateFields` (`0x209df5004`) then builds
three qwords (correcting the argument order in docs/GPU.md: as compiled,
the `_AGCDrawBuffer` and rotation arguments are gone):

- word 0: bits 0-2 dimension, bit 3 twiddled, **bits 5-11 channels, bits
  12-14 type**, bits 15-16 / 17-18 / 19-20 R, G, B selects (swizzle
  component 2 -> 0, 3 -> 1, 4 -> 2, anything else -> 3), bits 21-22 alpha
  select (table `0x209f70af0`), width - 1 at 23-36, height - 1 at 37-50,
  bit 51 samples > 1, bits 52/53 two flags, bits 54-55 the texture's colour
  space conversion (`[texture+0xb8]`, the TextureGen2 constructor's
  `eAGXColorSpaceConversion`; 0 for ordinary textures), bits 56-57 a
  2-bit field from a stack argument;
- word 1: address >> 4 (36 bits), bits 36-38 and 39-41 multisample/layout
  fields (39-41 = 4 for a plain 2D target), **bit 42 sRGB**, bits 44-59
  layers - 1 (twiddled) or row pitch / 16 - 1 (linear), bit 60 a
  compression-related flag, bit 63 = a second plane follows;
- word 2 (with bit 63): the second plane's address >> 4 and its pitch / 16
  - 1 at bit 36 (Depth32Float_Stencil8's stencil).

From the captures of 2026-11-28 (`docs/G10-CAPTURES-SET4.md` sections 3.1
and 5.2): every captured PBE word 0 is dimension 2, twiddled, channels,
type and selects as above, and word 1 has 4 at bits 39-41. For a
multisampled target word 0 has dimension 4 and bit 56 is 0 at 2 samples
and 1 at 4, so the 2-bit field at 56-57 is likely a samples code. The
driver builds its PBE descriptors from this layout (Mesa `0092`,
`xd_rt.c`).

**Render targets are always 2D descriptors** (certain): `pbeState` calls
`StateFields` with write type 0, and for write type 0 every texture kind
gets dimension 2 (arrays and 3D textures only get 3/5/6/7 with write type
1, a shader image write). The address is the selected level/slice
(`Texture::getGPUVirtualAddress` with level, slice + `[texture+0x88]` and
depth plane). So rendering to an array layer or a 3D slice is the slice's
address with a 2D descriptor of the level's size.
Confirmed on the phone for texture levels, cube faces, array layers and
3D slices (2026-11-27, Mesa `0077`: fbo.color.tex2darray and tex3d 22 of
22; Mesa `0092`). Corrected for multisampling: iOS's captured
multisampled target has a PBE descriptor (and an image state) of
dimension 4, not 2 (`docs/G10-CAPTURES-SET4.md` section 5.2), so "always
2D" holds for single-sample targets only. The driver does not use
dimension 4: it stores only the resolve, into a single-sample 2D
descriptor.

### Integer, sRGB and RGB10A2 render targets (certain, from the table)

- RGBA8/RG8/R8 Uint/Sint: PBE channels as unorm8, **PBE type 0**; tile
  code 5/4 (one byte per component). R/RG/RGBA16 Uint/Sint: type 2/3, tile
  2 bytes per component. R/RG/RGBA32 Uint/Sint: type 2/3, 4 bytes.
- RGBA8Unorm_sRGB / BGRA8Unorm_sRGB: channels `0x28`, type 0, PBE word 1
  bit 42; tile code 3 with the draw-buffer word's sRGB bit 8.
- RGB10A2Unorm: `0x26`/0, tile 4 packed bytes; RGB10A2Uint: `0x26`/2, tile
  four uint16.

### Multiple render targets (certain unless noted)

1. **One PBE descriptor (24 bytes) per attachment**, written into an
   `EndOfTileDriverArgumentTable` inside the framebuffer at
   `framebuffer + 0x180 + 0x208 + 24 * i` (colour attachment i,
   `0x209e9d79c`); resolve targets use the same slots at index `8 + i`
   (`0x209e9d8b8`). Each attachment's tile byte offset goes into the same
   table as a 32-bit value at `+0x130 + 4 * i` (= draw-buffer word bits
   12-19, modulo the tile pixel size, `0x209e9d7cc`).
2. The end-of-tile program variant (`EndOfTileProgramVariant` constructor
   `0x209ebe4f4`) lists the qwords its state program loads: for each bit i
   of its key's attachment mask, the three qword slots `(0x208 + 24 * i) /
   8`, `+1`, `+2` (`0x209ebe7d0`), in attachment order. `EndOfTileEmitter::
   emitEndOfTileArgumentsLate` (`0x209f1c8f4`) copies those qwords (image
   states first) and then the 32-bit uniforms into the end-of-tile data
   block that the state program reads with its `0x17` (image state, 24
   bytes each) and `0x03` (uniform) loads. So for N attachments the block
   holds N PBE descriptors back to back, and the `0x17` load's count covers
   all of them.
3. **The tile pixel layout** (`buildDrawBufferState`): attachments in index
   order, each at the next offset aligned to its alignment (table above),
   size = components x bytes per component (or 4 packed). Per attachment
   the driver stores a draw-buffer word (`config+0x530 + 4 * i`): bits 0-4
   tile code, bits 5-7 components, bit 8 sRGB, bits 9-11 record `+0x4c`
   (0 in every record listed), **bits 12-19 byte offset in the tile pixel**.
   The summary word (`config+0x550`) holds the total size, rounded up to 8
   and clamped to 8-64, at bits 16-24, and two spill flags (`0x400000`,
   `0x2000000`) when the total exceeds 64 bytes (offsets then continue past
   `0x40`; likely memory spill). Four RGBA8 targets = offsets 0, 4, 8, 12,
   16 bytes per pixel in all.
   Confirmed 2026-11-28 by iOS captures (the draw-buffer words and
   offsets of five multi-target passes, `docs/G10-CAPTURES-SET4.md`
   section 4) and on the phone: the driver uses the same layout (Mesa
   `0092`). Layouts over 64 bytes and the two flags are still open; the
   driver refuses them.
4. **The end-of-tile program** stores each attachment with one `71` (PBE
   emit) instruction. The single-target `agc.eot` is `02 00 04 00`, `71 01 00
   41 00 74`, `08 01` (docs/GPU.md). Apple's precompiled `eot_uber` programs
   (`ds.g10p` records 1, 34, 47, 64; 44-49 KiB) contain about 1400 `71`
   instructions of the form `71 R (I << 4) (K << 4 | 1) 00 74`: for every
   register byte R (`0x31`, `0x32`, `0x39`, `0x3a`, `0x41`, `0x42`, `0x49`,
   `0x4a`) and K (0, 1, 2, 4, 5, 6, 7, 8, `a`, `c`, `d`) all 16 values of I
   occur, chosen by binary searches on a register (`1e 00 4f NN 68 00`
   compares, `0x190..0x316` in record 34). Likely: **I = the image-state
   (PBE descriptor) index**, an immediate that is why the uber shader has to
   branch (16 = 8 colour + 8 resolve slots); R = the register holding the
   tile byte offset (the per-attachment uniform from step 1, moved into a
   register first, as `agc.eot`'s `02 00 04 00` does); K = open (a per-format
   or per-sample-count mode; `agc.eot` uses 4). So a 4-target end-of-tile
   program would be: one `0x17` load of 4 descriptors, uniforms with the 4
   tile offsets, and four `71` with I = 0..3. The field split of byte 1 and
   the meaning of K are open.
   Settled since (2026-11-28): **I is the slot**, certain from the code of
   Apple's shader (`docs/G10-CAPTURES-SET4.md` section 2), and the program
   sketched here is what the driver emits and what runs on the phone:
   per attachment a move of its tile offset into a register and one `71`
   with that register and I = the slot, 8 + i for a resolve (Mesa `0092`).
   **K was measured on the phone:** 2 for 32-bit components, 1 for 16-bit
   lanes, 4 for the rest (Mesa `0094`, `0095`). Byte 1 as the driver
   writes it is the register's half index << 2 | 1; what the low two bits
   mean (Apple's values have 1 or 2 there) and which K Apple's own shader
   derives are still open.
5. The background (load/clear) program is the same idea in reverse (the
   background descriptor block at `+0x4c0`, docs/GPU.md); a GL driver can
   keep its own clear shader writing each attachment's tile offset.
   That is what the driver does since Mesa `0091` and `0092`: a background
   program from x-droid's compiler stores each attachment's clear value,
   or loads its pixel, at its tile offset.

Open: which 3D-pass register (if any) carries the tile pixel size; the
fragment shader's tile-store encoding for integer formats and for offsets
other than 0 (both offline with Apple's compiler on the Mac: a Metal
fragment function with four `[[color(n)]]` outputs of mixed formats).

Both settled on 2026-11-28. The tile pixel size reaches the hardware in
three places: `0x11f70` (the tile buffer in 2 KiB units), the tile size
in `0x10008`, and bits of every launch word
(`docs/G10-CAPTURES-SET4.md` section 3.2; kernel patch 0057, Mesa
`0092`). The tile stores are in `docs/G10-TILE-STORES.md`.

## 4. Occlusion (visibility) queries

**Per draw: the PPP ISP control word** (certain for the bits, likely for
the word's identity). `-[AGXA11FamilyRenderContext setVisibilityResultMode:
offset:]` (`0x209f02184`) writes a 16-bit value into the low half of the
ISP state word at `context+0x5128`:

- bits 0-13 = **offset >> 2** (the byte offset in 4-byte units; Metal's
  maximum offset is `0xfff8`, `maxVisibilityQueryOffset` `0x209e5eaf8`);
- bit 14 = mode is Boolean (1);
- bit 15 = mode is not Disabled.

and marks the ISP state dirty (`0x1000_0000_0000` in `context+0xbce0`).
The same word's bits 18-19 come from the depth/stencil state
(`setDepthStencilState:` `0x209e01534`), and the following words at
`+0x512c..+0x5138` are ISPA/ISPB front and back (depth compare at 17-19,
write disable at 21, as docs/GPU.md found). So `context+0x5128` is the
word that follows the PPP ISP header in iOS's captured chunk (`0000001f
00040000 002e0f00 0e000000 ...`), i.e. **Rogue's `STATE_ISPCTL`**, whose
layout matches bit for bit: `visreg` 0-13, `visbool` 14, `vistest` 15,
`scenable` 16, `dbenable` 17, `bpres` 18 (the `0x40000` in iOS's capture:
back-face words present), `two_sided` 19, `tagwritedisable` 21, `upass`
22-25. For GL: ANY_SAMPLES_PASSED = vistest | visbool | slot, a counting
query = vistest | slot.

**Per pass: the result buffer address.** `RenderContext::beginRenderPass`
(`0x209df7ca8`) stores the visibility buffer's GPU address (`[render pass
+0x930]`, the `MTLBuffer`'s `+8`) into the render command record at
`+0x4c0` (16.7.16 user-space layout, relative to the record pointer used
there). Likely it reaches the kernel descriptor's `+0x438` ("oclqry",
docs/GPU.md) and from there **register `0x15310`** (3D builder: desc
`+0x438` & ~0xf), Rogue's/M1's ISP occlusion-query base.

**Clearing the results** (certain): Metal does not rely on the hardware to
reset slots. At the first use of an offset in a pass the PPP encoder
appends `offset >> 2` as a 16-bit index to a list (`0x209df70a8`;
`context+0x5214`), and `emitVisibilityClear` (`0x209e2290c`) puts an
**indexed draw into the pass's VDM stream** (VDM state `0x50000020 |
vertex variant bits` with cut index `0xffff`, then `INDEX_LIST0` =
`0x7e420300 | addr_hi`: 16-bit indices, topology 3 = line strip; the list,
count = number of offsets, 1 instance, split `0x1ff`) running a vertex
program with the result buffer as argument. `finalizeVisibilityClear`
(`0x209f099b4`) patches the count (a single offset is listed twice, so the
strip has two vertices), or jumps over the draw with a stream link
(`0x80000000 | addr_hi, addr_lo`) when no query was used. The precompiled `clearvertex` (`ds.g10p` record 93)
stores two 32-bit zeros per vertex (`45 09 a0 08 00 c0 12 00`, `45 09 00 08
00 c0 12 00`), which fits zeroing one 8-byte slot. Likely therefore: **the
hardware accumulates into a 32-bit counter at base + 4 x visreg** (adds
sample counts, or sets non-zero for Boolean) during the 3D pass, after the
clear ran in the tiler pass; Metal reads the slot as 64 bits with the upper
half left zero. Whether it adds or ORs, and per tile or once per pass, is
for the capture.

The "likely" items of this section were confirmed on 2026-11-27 and
2026-11-28 (the next two paragraphs): the word is ISPCTL, the buffer
address goes to `0x15310`, and the hardware writes a 32-bit value into
the slot, adding the passing samples for a counting query.

**Ours (2026-11-27):** iOS's 3D builder writes block B in the order
`0x10008, 0x15368, 0x15370, 0x10018, 0x15108, 0x15100, 0x15110, 0x15020,
0x15048, 0x15320, 0x15310, ...` (docs/GPU.md), so ISP_OCLQRY_BASE is block
B word 10, which our kernel had left 0. Phase-1 patch 0056 fills it from a
104-byte render command, and Mesa 0083 sets the ISPCTL bits above and
zeroes the slots from the CPU instead of a clear draw. Capture 3 below is
`scripts/host/ios-capture-set3.sh` (`capture --vis`), together with the
state for depth-writing pipelines (`--fragdepth`).

**Captured (2026-11-28, iOS 16.1.1, user space only):**
- The buffer after Boolean at 8, Counting at 16, Counting at 24 (a
  triangle outside the target), Disabled: `a5a5a5a5 a5a5a5a5 | 00000001
  00000000 | 00000200 00000000 | 00000000 00000000 | a5...`. The hardware
  writes a 32-bit value: 1 for Boolean, the passing sample count for
  Counting (`0x200` = 512, the triangle's 32x32/2 pixels at one sample);
  the upper halves are Metal's clear draw's zeros; a disabled draw writes
  nothing.
- The draws' ISPCTL words: `0004c002` (Boolean, slot 2), `00048004` and
  `00048006` (Counting, slots 4 and 6), bit for bit as above.
- The render record: the buffer's GPU address at `+0x4c0` (the 16.7.16
  offset, unchanged on 16.1.1).
- Ours, with kernel 0056 and Mesa 0083 on the phone: dEQP occlusion_query
  62 of 62, zeroing from the CPU and the hardware adding into the slot
  across render passes.

**Depth-writing pipelines (captured the same day):** the draw's ISPA is
`02120f00` (the plain depth-tested draw `00020f00`): pass type 2
(punch-through) and Rogue's `dfbztestenable` (bit 20); ISPCTL `04000000`
(`validid` 1, bits 26-31; plain `00000000`). The render record differs in
one word, `+0x4a8` = `0x01000000`, which the 16.1.1 3D builder copies
(descriptor `+0x710`, 8 bytes) into `0x15300`/`0x15308`. Mesa 0084 sets
the per-draw words only, and every dEQP gl_FragDepth case passes.

## 5. Instanced draws and primitive restart

**Non-indexed** (`-[AGXA11FamilyRenderContext drawPrimitives:vertexStart:
vertexCount:instanceCount:baseInstance:]`, `0x209f02ed0`; certain): 5 words

| word | value |
| --- | --- |
| 0 | `INDEX_LIST0` from `PrimitiveTypeToVDMCTRLTypeNonIndexedDraw` (`0x209f750a0`): `0x6e440000 | topology << 8` |
| 1 | vertex count |
| 2 | **instance count - 1** |
| 3 | vertex start (index offset) |
| 4 | split count (`PrimitiveTypeToSplitCount` `0x209f750c8`) |

**Indexed** (`drawIndexedPrimitives:indexCount:indexType:indexBuffer:
indexBufferOffset:instanceCount:baseVertex:baseInstance:`, `0x209f03000`;
certain): first an 8-byte VDM state word (below), then 6 words

| word | value |
| --- | --- |
| 0 | `0x7e420000 | topology << 8` (`0x209f750f0`) **+ index type << 17** (uint16 -> index size 1, uint32 -> 2) **| index address bits 32-39** |
| 1 | index address bits 0-31 (buffer + offset) |
| 2 | index count |
| 3 | **instance count - 1** |
| 4 | **base vertex** (index offset) |
| 5 | split count |

This is Rogue's `INDEX_LIST0..` exactly (`csbgen/rogue/vdm.xml`): bit 28
index address present, 27 count present, 26 **instance count present**, 25
index offset present, 22 split count present, 17-18 index size (B8 0, B16
1, B32 2), 8-11 topology, 0-7 address high bits. The non-indexed form has
no address and index size 2. Our driver's `0x6e440600, count, 0, 0, 0xaa`
is the same token with one instance.
Confirmed 2026-11-28: iOS's captured instanced draw has `4` in word 2 for
5 instances, and its restart draw is the indexed form above
(`docs/G10-CAPTURES-SET4.md` section 8). The driver puts instances - 1
into the draw command since Mesa `0115` (before: a draw per instance,
Mesa `0072`), and writes hardware index lists with index size 1 or 2 for
strips with restart.

**Topologies** (certain, tables `0x209f750a0`/`0x209f750c8`, 7 entries
though Metal has 5 primitive types): points 0 (split `0x200`), lines 1
(`0x100`), line strip 3 (`0x1ff`), triangles 6 (`0xaa`), triangle strip 9
(`0x1fe`), and two more entries only reachable from Apple's internal
callers: **5 = line loop** (`0x1ff`) and **11 = triangle fan** (`0x1fe`)
(Rogue's numbering). So GL_LINE_LOOP and GL_TRIANGLE_FAN can likely be
drawn natively.
They are: the driver has drawn line loops (5) and triangle fans (11)
natively since 2026-11-24 (Mesa `0040`, `0042`, `gles-test prim` on the
phone), with these topology numbers. One limit found on the phone (Mesa
`0086`): a triangle strip with flat varyings is drawn as a list, because
the hardware's odd strip triangles do not have GL's last vertex as the
varying table's third copy.

**Base instance is not in the VDM token** (certain): `baseInstance` (and
`baseVertex`, or `vertexStart` for non-indexed draws when a context flag is
set) go to `RenderContext::encodeDirectDrawArguments` (`0x209f09180`), which
only acts if the vertex program uses them (bits 44-46 of the program's
`+0x280 | +0x2b0`): it writes {base vertex, base instance} (8 bytes) into
the draw data buffer and puts their addresses into the vertex argument
table (`+0x380`, `+0x388`), so the vertex shader loads them as uniforms.
Likely the hardware instance index starts at 0 for every draw and the
compiler adds `base_instance` where Metal's `[[instance_id]]` needs it.
GL ES 3.0 has no base instance, so `gl_InstanceID` = the hardware index.
Rogue's `start_present` (bit 24, `INDEX_LIST5/6` start index/instance) is
never set by Apple; whether the A11 supports it is open.
Confirmed 2026-11-28: in iOS's captured instanced draw the vertex shader
adds the base instance from a uniform to r6
(`docs/G10-CAPTURES-SET4.md` section 8), and on the phone r6 starts at 0
for every draw (Mesa `0115`: the shader adds the draw's first instance).
`start_present` is still open; the driver does not set it.

**Primitive restart in hardware** (certain): before every indexed draw
the encoder writes the 64-bit VDM state `{0x50000000 | 0x20 if restart |
(vertex variant word & 0x7ffffdf), restart index}` (`0x209f0316c`): Rogue's
`VDM_STATE0` with `cut_index_present` (bit 28) and `cut_index_enable`
(bit 5), followed by `VDM_STATE1` = the cut index. The low bits come from
the vertex program variant (`[variant + 0x784 + 16 * k]`, the same kind of
flags as the `0x4000` in the `0x48004000` vertex state word: Rogue's
`cam_size`, `flatshade_control` 1-2, ...). The index is
`context+0x52a4`, clamped to `0xffff` for 16-bit indices. Enable: if the
render pass flag `[pass+0x924]` is set, restart is on for line strips and
triangle strips (Metal's fixed behaviour); otherwise it follows
`context+0x52a3`, set by the private `-[AGXA11FamilyRenderContext
setPrimitiveRestartEnabled:]` (`0x209f020f8`, index `0xffffffff`) and
`setPrimitiveRestartEnabled:index:` (`0x209f0211c`, any index), the calls
Apple's own GL uses. GL ES 3.0's PRIMITIVE_RESTART_FIXED_INDEX maps to
enable + `0xffff`/`0xffffffff`, so the CPU split can go.
Confirmed 2026-11-28 by capture (`50004020 0000ffff` before the index
list, `docs/G10-CAPTURES-SET4.md` section 8) and on the phone since Mesa
`0115`: restart in line and triangle strips with 16- and 32-bit indices
is the hardware's. The CPU split (Mesa `0074`) stays for restart in other
primitives, which Metal never restarts, and for 8-bit indices. Other
indexed draws still do not use hardware index lists: with them, pixels
exactly on an edge two triangles share go to the other triangle, which
dEQP's texture.mipmap projected cases see (Mesa `0115`).

8-bit indices: Metal has none; by Rogue's encoding index size 0 would be
B8, untested (open). Still untested on 2026-12-07.

## What still needs a live iOS capture

All in user space (`tools/ios-capture`, `scripts/host/ios-capture.sh`,
`--all` dumps), no kernel reads. Offline first: compile the shaders below
with `scripts/host/g10-compile.py` on the Mac to know the expected tile
stores and vertex code before the capture.

**What became of this list (2026-12-07).** It is kept as the plan of
2026-11-26.

1. Not captured as described. The format codes, the sRGB bits, arrays
   and 3D textures were settled by the driver on the phone instead (Mesa
   `0075`, `0077`, `0078`). Capture set 4 has the image states of integer
   and float render targets (`docs/G10-CAPTURES-SET4.md` section 3.1).
2. Captured on 2026-11-28 in another form (`ios-capture-set4.sh`,
   `-set5.sh`): one pass per format for the integer and float formats,
   and passes with 2, 4 and 8 targets (`docs/G10-CAPTURES-SET4.md`
   sections 2 to 4). No sRGB and no RGB10A2 target was captured; those run
   on the phone from the static facts.
3. Captured on 2026-11-28 (`ios-capture-set3.sh`); section 4 above has
   the result.
4. Captured on 2026-11-28 (`docs/G10-CAPTURES-SET4.md` section 8).

The tile stores were compiled offline first, as planned
(`docs/G10-TILE-STORES.md`).

1. **Image states for the new formats and kinds.** Confirms channels/type
   per format, sRGB word 1 bits 44-45, word 1 bits 46-61 and bit 62 for
   arrays and 3D, and the 3D slice layout. Metal: `newTextureWithDescriptor:`
   for RGBA8Uint, RGBA16Float, RGBA8Unorm_sRGB, RGB10A2Unorm, RGB10A2Uint,
   RG11B10Float, RGB9E5Float, R32Float, Depth32Float (each 4x4,
   `MTLTextureType2D`), plus `MTLTextureType2DArray` (RGBA8, 8x8,
   `arrayLength` 3, `mipmapLevelCount` 4), `MTLTextureType3D` (RGBA8, 8x8x4,
   mipmapped) and `MTLTextureTypeCube` with Depth32Float (16x16); fill each
   with `replaceRegion:mipmapLevel:slice:withBytes:` using a distinct byte
   per slice/level; `setFragmentTexture:atIndex:` + `setFragmentSamplerState:`
   (one comparison sampler, `compareFunction` Less, for the cube depth);
   one `drawPrimitives:` per texture. Read the fragment state program's
   `0x17` image states and the texture memory (slice/level offsets).
2. **Integer, sRGB, RGB10A2 and four render targets.** Confirms PBE word 0
   type per format, word 1 bit 42, the end-of-tile program (`0x17` count,
   uniforms, the four `71` instructions and their I/R/K fields), the tile
   offsets 0/4/8/12 and the fragment shader's tile stores. Metal: one
   `MTLRenderPassDescriptor` with `colorAttachments[0..3]` = RGBA8Unorm,
   RGBA8Uint, RGB10A2Unorm, RGBA8Unorm_sRGB (64x64, `loadAction` Clear,
   `storeAction` Store), a pipeline with matching `colorAttachments[i].
   pixelFormat` and a fragment function returning a struct with
   `[[color(0..3)]]` (float4, uint4, float4, float4); one triangle. Then
   the same pass with only attachment 1 (RGBA8Uint) and with only
   attachment 2 (RGB10A2Uint) to separate format from position.
3. **Occlusion queries.** Confirms ISPCTL bits, the record's buffer address
   (`+0x4c0` on 16.7.16; find its 16.1.1 place), the clear draw, and what
   the hardware writes. Metal: `renderPassDescriptor.visibilityResultBuffer`
   = a 64-byte shared `MTLBuffer` pre-filled with `0xa5`;
   `setVisibilityResultMode:MTLVisibilityResultModeBoolean offset:8`, draw
   a triangle; `setVisibilityResultMode:MTLVisibilityResultModeCounting
   offset:16`, draw the same triangle; `...Counting offset:24` with a
   triangle fully outside the viewport; `...Disabled offset:0`; commit,
   `waitUntilCompleted`, dump the buffer (expect 0 at 24, a sample count
   at 16, non-zero at 8, `a5` elsewhere) and the PPP ISP words of each draw.
4. **Instancing and restart.** Confirms VDM words 2/3, the restart state
   word and the base-instance uniforms. Metal:
   `drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:3 vertexCount:3
   instanceCount:5 baseInstance:2` with a vertex function using
   `[[instance_id]]` and `[[base_instance]]`; then
   `drawIndexedPrimitives:MTLPrimitiveTypeTriangleStrip indexCount:9
   indexType:MTLIndexTypeUInt16 indexBuffer:b indexBufferOffset:0
   instanceCount:5 baseVertex:1 baseInstance:2` with indices `0 1 2 3
   0xffff 4 5 6 7`. Read the VDM stream (expect `... 4` in word 3, base
   vertex 1 in word 4, `0x500000xx 0000ffff` before the index list) and the
   vertex state program's load of the {base vertex, base instance} block.
