# Capture sets 4 and 5: integer/float targets, MRT, MSAA, vertex textures, ...

Offline analysis (2026-11-28) of iOS 16.1.1 user-space captures
(`.cache/ios-capture/<name>`, made by `tools/ios-capture/capture.m` through
`scripts/host/ios-capture-set4.sh` and `-set5.sh`, plus `msaa2`). When
sections 0 to 11 were written, nothing in them had been run on the phone
and no iOS kernel memory had been read; the iOS kernel
functions were run under Unicorn (`tools/re/kemu.py`) on the captured
records. The last section ("Kernel reads") was added later the same day.
Marks: **certain** = read from the capture bytes (or the kernel code
run on them); **likely** = an interpretation the bytes support across all
captures; **open** = not settled.

**Status (2026-12-07):** the checklist of section 10 is implemented, in
another shape than planned: the kernel takes the client's background and
end-of-tile programs and the tile parameters (kernel patch 0057), and
Mesa builds the programs, descriptors and launch words (Mesa `0088`,
`0090`-`0095`, `0105`, `0109`, `0110`, `0115`). On 2026-11-28 the phone
passed dEQP-GLES3 with it (44570 pass, 0 fail, `docs/MESA-G10.md`). Dated
notes at the items say what that confirmed. In short:

- **Confirmed on the phone:** the tile pixel layout and size; `0x10008`,
  `0x11f70` and the launch-word bits; one PBE descriptor per attachment
  and the `71` store with I = the slot; the resolve as the end-of-tile
  store of slot 8 + i; the fragment state program's `58 MM`; the
  multisampled depth and stencil planes; separate stencil; textures in the
  vertex stage; the instance count and the restart state in the draw
  command; the anisotropy bits.
- **Measured on the phone, not derivable here:** the K of the `71` store
  (section 2).
- **Corrected by the kernel reads:** `0x11f70` is certain; the sample
  positions go to `0x10018` and to the tiler's `0x10138` (kernel patches
  0057 and 0059); the firmware command's multisample flag is at `+0x88c`,
  not `+0x86c` byte 3 (note in section 5.1).
- **Not used by the driver, so unconfirmed on the phone:** iOS's own data
  block and state words (section 2; the driver has its own block and its
  own short end-of-tile program instead of Apple's shader); descriptors of
  dimension 4 and stored samples (section 5.2; the driver keeps only the
  resolved image); the compressed format codes (section 9; the driver has
  no compressed formats in its table).
- **Still open:** section 11, with a note at each item.

Captures used: `draw-ref` (one green triangle, 64x64 BGRA8), `f-rgba32ui`,
`f-rg32ui`, `f-r32ui`, `f-rgba32si`, `f-rgba16ui`, `f-rgba8ui`, `f-rgba32f`,
`mrt` (RGBA8, RGBA32Uint, RGBA16Float, R32Float), `mrt4` (4x RGBA8), `mrt8`
(8x RGBA8), `mrtu4` (4x RGBA32Uint, 64 B/pixel), `mrtf2` (2x RGBA32Float),
`msaa2`, `msaa4`, `msaa4-d`, `msaa4-ds`, `zs-sep`, `tex-ref`, `vstex`,
`inst`, `restart`, `aniso16`, `astc4`, `etc2`, `eac`; references from
earlier sets `s-test-64` (Depth32Float_Stencil8, 1 sample) and `p-d32-64`
(Depth32Float).

## 0. How the captures were read (reproducible)

- **Render record**: the 16 KiB page with header `{0x10000, 0x800, 4}` in
  `pre/` (record = page + 0x18, the offsets below). The kernel-facing words
  are filled **at commit**, so always read the same page from the
  post-commit dump (top-level `region-*.bin`); in `msaa4-d`, `zs-sep`,
  `p-d32-64` the post-commit header word 1 is `0x1e0` instead of `0x800`, so
  `ios-capture-diff.py` (header match, `pre/` only) misses them.
- **Record -> descriptor -> registers** (certain, kemu on every capture):
  slot `0xe0` copier `0xfffffff006b642a0` with x1 = record + 0x658 (desc
  `+0x418..+0x420` <- record `+0x6a4..+0x6ac`), slot `0xd8`
  `0xfffffff006b64244` with x1 = record + 0x5f8, and the S copier
  `0xfffffff006b642d0` with **x1 = record + 0x1e0** (R + 0x1c0; this reproduces
  isp_ctl `0x4000`, `0x15048` `0x100000`, bgobj `1.0`/`0x300` and the program
  pairs), then the 3D builder `0xfffffff006ba0384`. Harness: a short
  script, `kchain.py`, that calls kemu with the record page as a buffer
  and x1 an address inside it. It was a scratch file and is not in the
  repository; `tools/re/kemu.py` and the addresses above are all it
  needs.
- **GPU data**: CPU = GPU - `0x15_0000_0000` + K, with K taken from the
  end-of-tile data block's self pointer (`000e0000 00000340` followed by a
  `0x15_...` qword pointing 8 bytes past itself). Only that 16 KiB chunk maps
  with this K; PPP chunks, texture states etc. were found by content
  (page offset + known first word).
- **USC programs**: the state-program page (iOS USC `0x74000`, `0x50000` in
  the MSAA captures) is found by its load words; the main programs live in
  a 64 KiB region that starts at USC 0 (fragment main at `0x40`, vertex at
  `0xc0`/`0x140`) and also holds Apple's end-of-tile uber program.

## 1. Which program is which (correction to earlier notes)

kemu on the records gives (certain):

| register | value (draw-ref) | program |
| --- | --- | --- |
| `0x15368/0x15370` | `0xffff8212`, `0x74044` | state program: `17` x8 image states (**texture layout**) at block `+0x260`, `13` sampler `+0x320` (`000e0000 00000340`, pixel coordinates), `03` x8 uniforms `+0x328`, launch 3 chunks at USC `0x140c0`, `38 00`, jump `0x14040` |
| `0x15378/0x15380` | `0x22`, `0x74084` | state program: `17` x16 descriptors (**PBE layout**) at `+0x4c0`, `03` x6 uniforms at `+0x640`, launch 2 chunks at USC `0xdc0` (Apple's end-of-tile uber, `0xae40` bytes, ~1390 `71` instructions), stop |

So 0x15368 = background (it reads the target through texture image
states, i.e. a load) and 0x15378 = end of tile (PBE descriptors, `71`
stores), exactly our kernel's assignment; only the header words are the
other way round (iOS: `0xffff8212` with the background, `0x22` with the end
of tile; ours the opposite, and ours works; the driver's own tile programs
of Mesa `0092` keep ours: `0xffff8000 | counts` with the end of tile, the
plain count word with the background). The record's second S-shaped
block (record `+0x448`: `{0xffff8212, 0x74004}`, `{0x22, 0x74084}`) is a
variant (block `+0` instead of `+0x260`; MSAA: a different end-of-tile, see
5); the 3D builder takes the first one.

The 3D-pass programs are **the same code for every format and attachment
count** (certain): the end-of-tile uber is byte-identical in draw-ref and
mrt (`0xae40` bytes compared); its USC address only moves because the
fragment program in front of it grows. Everything per-format is data.

## 2. The data block (iOS's end-of-tile / background block)

Block base = the background state program's `17` address (e.g.
`0x15_0009_4000`). Layout, from all captures (certain for the values, likely
for the names):

| offset | content |
| --- | --- |
| `+0x000 + 24*i` | background: texture image state of attachment i (8 slots); the `17` count is always 8 |
| `+0x0c0` | sampler `000e0000 00000340` |
| `+0x0c8` | pointer to `+0x0d0` |
| `+0x0d0` | load ops, 2 bits per attachment (`2` = clear: draw-ref `2`, mrt4 `0xaa`, mrt8 `0xaaaa`, mrtf2 `0xa`) |
| `+0x0d4` | attachment mask (`1`, `0xf`, `0xff`, `3`) |
| `+0x0d8 + 16*i` | clear colour of attachment i, as the format's class: float (unorm/float formats) or integer (Metal's 0.25 -> 0 for uint: `0 0 0 1`) |
| `+0x150 + 24*i` | `0, 0, 1.0, 0, 0, 1.0` per attachment (open) |
| `+0x238 + 4*i` | **draw-buffer word**: tile code bits 0-4, components bits 5-7, sRGB bit 8, **tile byte offset bits 12-19** |
| `+0x258` | **summary**: attachment mask bits 0-7, samples bits 8-11 and 12-15, **tile pixel size (rounded up to 8, 8..64) bits 16-24** |
| `+0x260..+0x4bf` | the same table again (the copy 0x15368's program reads; `+0x330` = load ops bits 0-15, mask bits 24-31: `01000002`, `0f0000aa`) |
| `+0x4c0 + 24*i` | end of tile: PBE descriptor of colour attachment i; **resolve targets at slot 8 + i** (`+0x580` for attachment 0); `17` count 16 |
| `+0x640` | pointer to `+0x648` |
| `+0x648` | 0 |
| `+0x64c + 4*i` | end-of-tile **state word** per slot: components << 26, bit 17 store / bit 18 multisample store (5), tile code << 8 (8-bit integer formats use 3, raw bytes) |
| `+0x694` | end-of-tile slot mask (bit 8 + i = resolve slot) |
| `+0x698` | `0x400000 | pixel size << 4 | samples` (`0x400081`, `0x400101`, `0x400201`, `0x400401`, MSAA `0x400082`/`0x400084`) |
| `+0x69c + 4*i` | tile byte offset of slot i |
| `+0x6dc` | `0xffffffff` |

The uber reads `+0x694/+0x698` (`device_load` from the pointer, dword 19),
then per set mask bit i the state word `+0x64c + 4i` and the offset
`+0x69c + 4i`, and branches to `71 R (I << 4) K 00 74` with **I = the slot
index 0-15** (certain from the code: every 17-way binary search on `r6 & 63`
emits I = 0..15). The format decides R in `{0x39, 0x3a, 0x31, 0x32}` and K
in `{0x01, 0x11, 0x21, 0x41, 0x51, 0x61, 0x71, 0x81, 0xa1, 0xc1, 0xd1}`
(byte 3; the facts doc's `K << 4 | 1`) through a search on a value derived
from the state word. **Measured on the phone (2026-11-28, `gles-test
rtformats`, Mesa `0094`/`0095`):** K follows the tile's lane size: **K 2**
for 32-bit components (R32/RG32/RGBA32 float, uint, sint: K 4 stored
zeros), **K 1** for 16-bit lanes (RGB10A2UI's four uint16 pack correctly
only with K 1; RGBA16 takes 4 too), **K 4** for the rest. A 32-bit float
resolve (slot 8 + i) gave no correct result under any K 0-15 (fbo.msaa
r32f/rg32f/rgba32f), so the driver offers no multisampled 32-bit float
targets. Which K Apple's uber derives from the state word stays open:
`tools/re/g10emu.py` stops at the uber's 6th instruction (`ae 1a ca cc 07
80 10 00`, an integer op it does not know); with that op added, running the
uber on each capture's block (`emu_eot.py`, a scratch script that is not
in the repository) would list the `71` executed per format.

State on 2026-12-07: the driver does not run Apple's uber and does not
build this data block. Its end-of-tile program is its own: per attachment
a move of the tile offset into a register and one `71` with I = the slot
and the measured K (Mesa `0092`, `xd_rt.c`), with its own block of PBE
descriptors and offsets. So of this section the phone confirms the PBE
descriptors, the slot numbering (resolve at 8 + i) and the `71` form; the
state words, masks and size words at `+0x64c..+0x69c` are iOS's shader's
inputs and remain as read from the captures. `ae` is still not in the
emulator.

## 3. Integer and 32-bit float targets (one attachment)

### 3.1 Per format (certain; record words other than those in 3.2 are equal)

| capture | PBE word 0 (`+0x4c0`) | image state word 0 (`+0`) | draw-buffer `+0x238` | state `+0x64c` | `+0x258` | `+0x698` | clear `+0xd8` | fragment store (Apple) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| draw-ref BGRA8 | `1fe3050a` | `fb05050a` | `83` | `10020300` | `00081101` | `400081` | f32 0.25 0.5 0.75 1 | `09 02 .. f0 ff` |
| f-rgba8ui | `1ff2050a` (type 0) | `fb44250a` (type 2) | `85` | `10020300` | `00081101` | `400081` | u32 0 0 0 1 | `09 00 .. f0 ff` |
| f-rgba16ui | `1ff2264a` | `fb44264a` | `89` | `10020900` | `00081101` | `400081` | 0 0 0 1 | (8 B) |
| f-r32ui | `1f80242a` | `fcb4242a` | `2b` | `04020b00` | `00081101` | `400081` | 0 0 0 1 | |
| f-rg32ui | `1f82262a` | `fca4262a` | `4b` | `08020b00` | `00081101` | `400081` | 0 0 0 1 | |
| f-rgba32ui | `1ff2270a` | `fb44270a` | `8b` | `10020b00` | `00101101` | `400101` | 0 0 0 1 | `09 01 .. f2 ff` |
| f-rgba32si | `1ff2370a` | `fb44370a` | `8a` | `10020a00` | `00101101` | `400101` | 0 0 0 1 | |
| f-rgba32f | `1ff2470a` | `fb44470a` | `91` | `10021100` | `00101101` | `400101` | f32 | |

All PBE descriptors: word 0 high `000007e0` (height - 1 at 37), word 1 =
address >> 4 | 4 << 39 (`50000000 00000201`); image states: `00007e01`,
address >> 2 (`40000000 00000005`). PBE word 0 = dimension 2 | twiddled 8 |
channels << 5 | **PBE type** << 12 | selects (2 bits each from 15: BGRA
`c6`, RGBA `e4`, RG `04`, R `00`) | width - 1 << 23, exactly
G10-GLES3-FACTS section 1/3 (8-bit integer formats PBE type 0, wider
ones 2/3, float 4). The image state (background load) uses the **texture**
type (RGBA8Uint: 2). Our kernel's `w0 & 0x7fffff` for these formats is the
iOS word's low 23 bits: RGBA32UI `0x72270a`, RGBA32I `0x72370a`, RGBA32F
`0x72470a`, RG32UI `0x02262a`, R32UI `0x00242a` (R32F `0x00442a`), RGBA16UI
`0x72264a` (RGBA16F `0x72464a`), RGBA8UI `0x72050a` (same as RGBA8).
On the phone since 2026-11-28: the driver's PBE descriptors are built from
these channels, types and selects (Mesa `0092`, `xd_rt.c`), and it renders
into all of these formats.

### 3.2 What changes with the tile pixel size (certain)

Record words (post-commit) that differ from draw-ref, besides buffer
addresses that move with the texture sizes (`+0x20`, `+0x80`, `+0x88`,
`+0x1b0`, `+0x2b0`, `+0x2b8`) and `+0x5f8` (a per-command ID):

| record | desc | register / use | draw-ref | 16 B (rgba32*) | 32 B (mrt, mrt8, mrtf2) | 64 B (mrtu4) |
| --- | --- | --- | --- | --- | --- | --- |
| `+0x6a4` | `+0x418` | firmware 3D command `+0x728` (copied by `0xfffffff006b63500`; firmware use open) | 8 | 16 | 32 | 64 |
| `+0x6a8/+0x6ac` | `+0x41c/+0x420` | tile width/height -> `0x10008` | 32/32 | 32/32 | 32/32 | **32/16** |
| `+0x388` | `+0x6b8` | **`0x11f70`** (block A word 9) | 4 | 8 | 16 | 16 |

- `0x10008` = (tile w 32 ? 0x2000 : 0x1000) | (tile h 32 ? 0x8000 : 0x4000)
  | samples code (desc `+0x7c0`: 2 -> 1, 4 -> 2, 8 -> 3) (3D builder,
  certain): 64 B/pixel -> `0x6000`.
- **`0x11f70` = tile w x tile h x samples x pixel size (rounded to 8) /
  2048**, i.e. the tile buffer in 2 KiB units (likely; fits all 13
  combinations: 4, 4, 8, 8, 16, 16, 16, 8 (msaa2), 8 (msaa4)). Our kernel
  writes 0; that worked for <= 8 B pixels, wider pixels need it.
  Certain since the kernel reads (last section: 4, 8, `0x10` in iOS's own
  commands). Since kernel patch 0057 our kernel writes it for passes with
  the client's programs; its own programs keep 0.
- The tile halves to 32x16 when the tile buffer would exceed 32 KiB
  (mrtu4: 32x32x64 = 64 KiB) and for 4 samples (likely rule; 2 samples
  keep 32x32).
  The driver applies exactly this rule (Mesa `0092`), and passes of 2 and
  4 samples and of every pixel size up to 64 bytes run on the phone with
  it. Whether iOS's rule has other cases is still open.
- **USC launch words** (certain, background, end-of-tile and the draw's
  fragment state program alike): bits 19-21 = tile buffer size one-hot (8
  KiB `0x08`, 16 KiB `0x10`, 32 KiB `0x20` in byte 2), bits 22-23 = samples
  code (2x `0x40`, 4x `0x80` in byte 2), bits 32-35 = pixel size / 8 (1, 2,
  4, 8). draw-ref fragment `0x00000041_0009051f`, f-rgba32ui
  `0x00000042_0011051f`, mrt `0x00000064_0021052f`, mrtu4
  `0x00000068_0021052f`, msaa4 `0x00000041_0091071f`. End of tile: draw-ref
  `0x00000df1_0009012f`, f-rgba32ui `..df2_0011012f`, mrt `..e74_0021012f`,
  mrtu4 `..e78_0021012f`, msaa4 `..df1_0091012f`. Our `frag_launch()` and
  Mesa's fragment launch hard-code bit 19 and bit 32 (8 KiB, 8 B).
  Since Mesa `0092` (2026-11-28) the launch words of the driver's
  background and end-of-tile state programs and of every draw's fragment
  state program carry these bits from the pass's layout
  (`xd_rt_launch_bits`); the kernel's own programs still have the
  8 KiB, 8-byte words.
- Nothing else changes: PPP/ISP words of the draw, VDM words, isp_ctl,
  0x15048, 0x10038 are identical.

So for 16-byte pixels: `0x11f70` = 8, launch words bit 20 (instead of 19) and
bits 32-35 = 2, the summary/size words, and the fragment store
`09 01 .. f2 ff` (G10-TILE-STORES). Whether the end-of-tile `71` needs
another K for 16-byte pixels is open (section 2).
Settled on the phone 2026-11-28: K does not follow the pixel size but
the lane size of the attachment (section 2; Mesa `0094`, `0095`).

### 3.3 Fragment programs (certain, from the dumps)

`f-rgba32ui`: `48 00 c2 00, 48 0c 00 00, 09 01 00 00 00 00 f2 ff, 08 01`
(32-bit, four uint32 from r0-r3); `f-rgba8ui`: `09 00 .. f0 ff` (halves);
mrt: `89 40 40 00 01 00 f0 ff` (att 2, off 20), `09 21 40 .. f2 ff` (att 1,
off 4), `09 02 00 .. f2 ff` (att 0), `09 51 c0 00 01 00 12 ff` (att 3, off
28), with `48`/`58` pairs `c0`, `30`, `0c`, `03`: byte for byte the
G10-TILE-STORES tables, now confirmed in iOS's own pipelines.

## 4. Several targets (mrt, mrt4, mrt8, mrtu4, mrtf2)

- **PBE descriptors**: one per attachment at `+0x4c0 + 24*i` (certain),
  each a plain 2D descriptor of its own format and address (mrt:
  `1ff2050a`, `1ff2270a`, `1ff2464a`, `1f80442a`); the image states at
  `+24*i` likewise. Load counts never change: background `17` x8, end of
  tile `17` x16 (all slots, unused ones zero).
- **Tile offsets** (certain): draw-buffer words `+0x238 + 4i` and
  `+0x69c + 4i`. mrt: 0, 4, 20, 28 (`83`, `408b`, `1408c`, `1c031`), total 32;
  mrt4: 0, 4, 8, 12 (16); mrt8: 0..28 step 4 (32); mrtu4: 0, 16, 32, 48 (64);
  mrtf2: 0, 16 (32).
- **Clear colours** (certain): `+0xd8 + 16i`: mrt4 `(0.25, 0.5, 0.75, 1)`,
  `(0.125, 0.25, 0.5, 1)`, `(0.25, 0.25, 0.5, 1)`, `(0.375, 0.25, 0.5, 1)`
  as f32; mrt's RGBA32Uint slot `0 0 0 1` (integers); mrt8 slots 4-7
  `0.5, 0.625, 0.75, 0.875` red.
- **Masks**: `+0xd4` / `+0x694` = `0xf` (`0xff` mrt8, `3` mrtf2), load ops
  `0xaa` etc., summary `0x0020110f` (mrt), `0x0010110f` (mrt4),
  `0x002011ff` (mrt8), `0x0040110f` (mrtu4), `0x00201103` (mrtf2).
- **Background state words** `+0x64c + 4i` (mrt: `10020300`, `10020b00`,
  `10020c00`, `04021100`).
- **End-of-tile program**: the uber, one `71` per set mask bit, I = slot
  (section 2). There is no per-attachment-count program.
- **Fragment state program**: `58 MM 02 00` with **MM = ~(pixel-order pairs
  of the written attachments)**: `f3` (one, pair `0c`), `c3` (two: `0c`,
  `30`), `00` (four or more) (likely: the start-of-program signal for the
  attachments this shader does not write). Mesa's `FS58` hard-codes `f3`.
  Since Mesa `0092` (2026-11-28) the driver computes MM this way from the
  attachments the fragment variant stores (`xd_rt_fs58`: pairs `0c`,
  `30`, `c0`, and `03` for the fourth and later ones), and passes with
  several targets run on the phone with it. The meaning stays likely.
- Record / registers: only tile pixel size, tile size and `0x11f70`
  (3.2); mrt8 needs no other register.

On the phone since 2026-11-28 (Mesa `0092`, kernel patch 0057): one PBE
descriptor per attachment, the tile offsets and one `71` per attachment
with I = the slot are what the driver does, for up to 8 targets of mixed
formats. The driver lays the tile pixel out by its own rule (attachments
in index order, each aligned to its component size); for the five
captures above that rule gives the same offsets. The clear colours, masks
and state words of iOS's block are not used (section 2).

## 5. Multisampling (msaa2, msaa4, msaa4-d, msaa4-ds)

### 5.1 Record and registers (certain unless marked)

| record | draw-ref | msaa2 | msaa4 | -> |
| --- | --- | --- | --- | --- |
| `+0x660` | 1 | 2 | 4 | sample count (not copied by the record copiers; likely into the kernel object `+0xb8` -> desc `+0x7c0` -> `0x10008` samples code and firmware command `+0x3c`) |
| `+0x664..+0x683` | (8,8) | (12,12) (4,4) | (6,2) (14,6) (2,10) (10,14) | sample positions in 1/16 pixel (consumer open) |
| `+0x6ac` | 32 | 32 | **16** | tile height |
| `+0x388` | 4 | 8 | 8 | `0x11f70` |
| `+0x5c8` | `0x001` | `0x101` | `0x101` | byte 1 -> desc `+0x78f` -> firmware command `+0x86c` byte 3 (slot `0xf8` wrapper; firmware use open) |

So `0x10008`: draw-ref `0xa000`, msaa2 `0xa001` (likely), msaa4 `0x6002`
(likely: tile code certain, samples code from the builder formula with
desc `+0x7c0` = 4). kemu without the kernel object gives `0xa000`/`0x6000`.
The tiler's `0x10148` (same encoding in our kernel) is built from the
kernel's own object: not visible in user captures (likely the same value).

Settled since (2026-11-28, "Kernel reads" at the end, kernel patches 0057
and 0059):

- `0x10008` = `0x6002` for 4 samples and the tiler's `0x10148` = `0x6002`
  are certain: both are in iOS's own commands. `0xa001` for 2 samples is
  still likely; our kernel writes it and 2-sample passes run on the phone.
- The sample positions have two consumers. On the 3D side they are
  register `0x10018`, one byte per sample (x in the low four bits, y in
  the high four, in 1/16 pixel): `0x88` for one sample, `0xeaa26e26` for
  4 (both certain, from iOS's commands), `0x44cc` for 2 (likely, from the
  record's positions above). The tiler has the same word at `0x10138`.
  Our kernel writes both; without the tiler's word multisampled triangles
  that cover no pixel corner were dropped (`gles-test mswedge`).
- The firmware command's flag for several samples is at `+0x88c`, not at
  `+0x86c` byte 3: in iOS's own 4-sample command `+0x86c` byte 3 is 0 and
  `+0x88c` is 1 (likely the flag of record `+0x5c8` byte 1). The
  firmware's use of it is still open.
- The sample count is in the firmware command at `+0x3c` (certain: 1, 4,
  1 in the three commands read).

**Per draw nothing changes**: PPP chunks (ISPCTL, ISPA/B, OUTPUT_SEL,
viewport, W clamp, ISPDBSC) and VDM words of msaa2/msaa4 equal draw-ref's
(certain). The fragment state program's launch word gets the samples code
(bits 22-23) and **bit 9** (`1f 07 91 00` vs `1f 05 09 00`; likely the
"multisample pixel" mode). The fragment main is unchanged (`09 02 .. f0 ff`,
sample mask `ff` broadcasting to covered samples, as G10-TILE-STORES says).
The driver sets the samples code and bit 9 in every draw's launch word of
a multisampled pass (Mesa `0092`), and such passes run on the phone. What
bit 9 does alone is not tested.

### 5.2 Descriptors and the resolve (certain for the words)

- Multisampled image state / PBE: dimension 4 (`...050c` instead of
  `...050a`); image state word 1 bits 0-1 = `0` (2x) / `1` (4x); PBE word 0
  bit 56 = `0` (2x) / `1` (4x) (`010007e0` high word for 4x). The 2D-MS
  texture is 64x64 with the samples stored per pixel (its address range
  grows x samples).
- Slot 8 (`+0x580`) = the **resolve target**: an ordinary single-sample 2D
  PBE descriptor (`1fe3050a`, the resolve texture's address).
- State words: slot 0 `10040300` (bit 18 instead of 17), slot 8
  `10020300`; `+0x698` low nibble = samples; summary `00082201` /
  `00084401`.
- The MSAA pass has **two** end-of-tile state programs (`0x50080`,
  `0x500c0`) with two data copies (`+0x4c0/+0x640` and `+0x6e0/+0x860`);
  the 3D builder puts **`0x500c4`** into `0x15380` (kemu), whose data has
  slot mask `+0x8b4` = `0x100`: **the final end of tile stores only the
  resolve slot**, i.e. the resolve is the PBE store (`71`, I = 8) of the
  multisampled tile into the single-sample descriptor; the multisample
  texture itself is not written (storeAction MultisampleResolve). The other
  copy (mask 1, slot 0 with bit 18) stores the samples (likely: for
  partial renders). Which K the uber uses for a resolve is open (section 2).
- Background (`0x50044`): the image state of the MS texture (dimension 4).

On the phone since 2026-11-28 (Mesa `0092`): the driver does the resolve
exactly this way, as the end-of-tile store of slot 8 + i into a
single-sample 2D descriptor, with the K of the attachment's lane size
(section 2). That part is confirmed; a 32-bit float resolve is not
(Mesa `0106`). The driver keeps only the resolved image, so descriptors
of dimension 4, PBE bit 56, image state word 1 bits 0-1 and state-word
bit 18 are not used and remain as read from the captures; how iOS's
background program loads stored samples back is not captured
(`docs/MESA-G10.md`, "Performance", "Not done").

### 5.3 2 vs 4 samples

Only: sample count and positions (record), tile height (32 vs 16),
`0x10008` samples code (1 vs 2) and tile code (`0xa...` vs `0x6...`),
samples code in every launch word (`0x40` vs `0x80` in byte 2), image
state word 1 bits 0-1 and PBE bit 56 (0 vs 1), `+0x258`/`+0x698` sample
fields. `0x11f70` is 8 for both (32x32x2x8 = 32x16x4x8 = 16 KiB).

### 5.4 Depth and stencil with MSAA (msaa4-d, msaa4-ds)

ZLS words are **identical** to the single-sample passes (certain): ISP_ZLSCTL
`0x15318` = `0x000a2000` (Depth32Float, store) / `0xc0000000_000e2000`
(D32S8), `0x15320` = `0x001f803f` (64x64, not x samples), `0x15300/08` the
clear values. Only the planes are bigger: msaa4-ds depth `0x15_0007_8000`,
stencil `0x15_0008_8000` (64 KiB apart = 64x64x4 B x 4 samples). The
sample count reaches the ZLS through `0x10008`/the tile config.
Confirmed on the phone 2026-11-28: with the same ZLS words the planes
hold every sample (kernel patch 0057); their layout was measured
(checklist item 9; Mesa `0105`).

## 6. Separate stencil (zs-sep)

Depth32Float + Stencil8 textures: ZLSCTL `0xc0000000_000e2000`, exactly
D32S8's; depth load/store bases `0x15_0006_4000`, **stencil bases
`0x15328/30` -> `0x15338/0x15340` = the Stencil8 texture `0x15_0004_0100`**
(256-byte aligned, not page aligned) (certain, kemu). So GL's separate
stencil renderbuffer = our stencil plane address pointing at its own buffer,
nothing else.
Done on 2026-11-28: the kernel takes a stencil plane at any 256-byte
aligned address (kernel patch 0057, `PVR_APPLE_RENDER_STENCIL_SEPARATE`)
and the driver puts stencil-only buffers there (Mesa `0092`). A
framebuffer with different depth and stencil buffers is still refused,
because gallium has one depth-stencil attachment (`docs/MESA-G10.md`).

## 7. Textures in the vertex stage (vstex vs tex-ref)

- **Vertex state program** (certain): tex-ref `03 00 40 90 83 17 00 15`
  (uniforms u0-u3: the vertex buffer pointer) + launch `1f 00 01 00 40 01 00
  00`; vstex `03 00 40 b0 83 17 00 15` (u0-u3), **`17 00 10 90 83 17 00 15`**
  (one image state), **`13 00 10 a8 83 17 00 15`** (one sampler, 24 bytes
  after it), `03 04 20 20 80 00 00 15` (u2-u3 from a zero block: the LOD
  uniform), launch `2f 00 01 00 50 01 00 00` (2 chunks). Image state and
  sampler identical to tex-ref's fragment ones (`1b44050a 00000600 40007880
  5`, `000e0000 00c00780`). Same encodings as Mesa's fragment loads.
- **VDM**: the vertex state word after `48004000` = **`0x212`** (tex-ref
  `0x2`): the same resource-count layout as the fragment PDS word
  (uniform chunks << 1, textures / 8 << 4, samplers / 4 << 9). The fragment
  PDS word of vstex drops to `ffff8002`; vertex outputs 8 (pos + colour),
  varying chunk `000c0000 00000004`, OUTPUT_SEL `08010000`.
- **Vertex sample instruction**: `21 01 00 4d 0f c2 04 80 00 20` (r0-r3 =
  sample, 2D, texture 0/sampler 0, coordinates r6 (the buffer's zw), 32-bit
  results, LOD mode 2 = level from 16-bit **uniform** u2l (byte 6 `04`),
  long form). Fragment: `21 01 00 40 0f c8 00 80 00 20` (implicit LOD,
  kill bit). So a vertex `texture()` = explicit level 0 (uniform kept 0, or
  LOD mode 6 with a zero register).

In the driver since 2026-11-28 (Mesa `0090`; the textures of GL vertex
shaders counted since Mesa `0093`): the vertex state program's `17` and
`13` loads and the VDM word's counts as above, and a vertex program's
last sample without the kill bit. Confirmed on the phone the same day
(the vertex-texture groups of dEQP-GLES3, then the full pass).

## 8. Instancing and primitive restart (inst, restart)

- **inst** (certain): the draw is draw-ref's except `INDEX_LIST` word 2 =
  `4` (`6e440600 3 4 0 aa`). Base instance is **not** in the VDM: the vertex
  state program adds `03 04 20 04 80 08 00 15` (u2-u3 from a driver block,
  count 2) and the vertex shader does `mov r0, u2; iadd r0, r0, r6`
  (instance_id = hardware index r6 + base instance u2). GL ES 3.0:
  `gl_InstanceID` = r6, no uniform.
- **restart** (certain): `50004020 0000ffff` (VDM_STATE0 cut index present
  | cut enable `0x20` | the vertex variant's `0x4000`, then the index), then
  `7e420915 0001e100 7 0 0 1fe` (index list, 16-bit indices, topology 9
  strip, address `0x15_0001_e100`, 7 indices, 1 instance, base vertex 0,
  split `0x1fe`). Exactly G10-GLES3-FACTS section 5.

In the driver since 2026-11-28 (Mesa `0115`), measured on the phone
(`gles-test perf`): the draw command carries the instance count - 1 and
the vertex shader reads `gl_InstanceID` from r6; restart in strips with
16- and 32-bit indices is the hardware's, with these two words
(`0x50004000 | 0x20`, the cut index, then `0x7e400000 | topology << 8 |
index size << 17`). Other draws with restart, and 8-bit indices, are
still split on the CPU (`docs/MESA-G10.md`, "Open").

## 9. Samplers and compressed formats (aniso16, astc4, etc2, eac)

- **aniso16** sampler: `12ce0000 00c00780` vs `000e0000 00c00780`: max
  anisotropy log2 = 4 at bits 20-22, mag linear 23, min linear 25, mip
  linear 28 (certain; the documented layout).
- **Image states** (texture word 0; words 1-2 as tex-ref):
  ASTC_4x4_LDR `1b440c0a` = channels **`0x60`**, type 0, RGBA; ETC2_RGB8
  `1c440b0a` = channels **`0x58`**, type 0, swizzle RGB1; EAC_R11Unorm
  `1cb40b6a` = channels **`0x5b`**, type 0, swizzle R001. All twiddled
  (layout bit 3), width/height in texels (3 at bits 27 / 41) (certain).

State on 2026-12-07: the anisotropy bits are in the driver (Mesa `0090`,
up to 16); on the phone Skia's `anisomips` GM equals the CPU renderer's
image with them (2026-11-28, `docs/MESA-G10.md`). The three compressed
channel codes are not used: the driver's format table has no compressed
format, and st/mesa decompresses on upload (`docs/MESA-G10.md`, "Open").
They are unconfirmed on the phone.

## 10. Implementation checklist

State on 2026-12-07: the list below is kept as it was written, before
anything of it ran. What became of it:

- **Kernel 1-5 and 9:** done by kernel patch 0057 (2026-11-28) for passes
  that bring their own tile programs. The render command grew to 152
  bytes: the client's background and end-of-tile programs, the samples,
  the tile pixel's bytes, the tile height and a separate stencil address;
  the kernel derives `0x10008`, `0x10148`, `0x11f70`, `0x10018`, the
  macrotile counts and the firmware command's fields from them. Item 5's
  `+0x86c` byte 3 is wrong; the field is `+0x88c` (note in 5.1). Kernel
  patch 0059 added the tiler's sample positions (`0x10138`), which the
  list does not have.
- **Kernel 6-8 and 10:** done in Mesa instead (Mesa `0091`, `0092`,
  `xd_rt.c`). The driver builds the PBE descriptors, the end-of-tile
  program and the background program, and the kernel only launches them,
  so the render command needs no per-attachment fields. The end-of-tile
  program has the form of item 7, with the K measured on the phone
  (section 2), not always 4. The background program comes from x-droid's
  compiler; attachments that are not cleared load their target's pixel.
  The kernel's own programs remain for passes with one four-byte colour
  target (RGBA8, BGRA8 or a format the shader packs) and one sample.
- **Mesa 1-5, 7 and 9:** done (Mesa `0092` launch words and `58`; `0088`
  and `0092` tile stores; `0090` and `0093` vertex textures; `0115`
  instancing; `0090` anisotropy; `0092` multisampling). Item 9 is done
  without descriptors of dimension 4: only the resolve is stored
  (note in 5.2).
- **Mesa 6:** done for strips with 16- and 32-bit indices (Mesa `0115`);
  the CPU split stays for the other cases.
- **Mesa 8:** not done (note in section 9).

On 2026-11-28 the phone passed dEQP-GLES3 with all of this (44570 pass,
0 fail, `docs/MESA-G10.md`).

### Kernel (`kernel/powervr-t8015/xdroid-gfx-render.c`)

1. **Per render: tile pixel size P** (sum of attachments at their tile
   offsets, rounded up to 8, 8..64), samples S, tile size (32x32; 32x16
   when 32 x 32 x S x P > 32 KiB or S = 4).
2. `0x10008` (blk_b[0]) = (tw 32 ? 0x2000 : 0x1000) | (th 32 ? 0x8000 :
   0x4000) | {1: 0, 2: 1, 4: 2, 8: 3}[S]; the tiler's `0x10148` the same
   (likely). The background/end-of-tile programs and ISP_RGN/macrotile
   setup use tile counts for the new tile height (32x16 doubles the rows).
3. `0x11f70` (blk_a[9]) = tw x th x S x P / 2048 (4 for today's targets).
4. Launch words of our background and end-of-tile state programs
   (`frag_launch()`): bit 19 -> one-hot bit 19/20/21 for 8/16/32 KiB tile
   buffers, bits 22-23 = log2(S), bits 32-35 = P / 8.
5. Firmware 3D command: iOS also writes `+0x728` = P, `+0x3c` = S,
   `+0x86c` byte 3 = MSAA flag, `+0x6b8` = the `0x11f70` value (copies of
   descriptor fields; our kernel leaves them 0; firmware use open, set them
   if a wide/MSAA pass misbehaves).
6. **PBE descriptors**: one 24-byte PBE-layout descriptor per attachment at
   D + 24 i (our end-of-tile `17` load already covers 8 slots), word 0 low
   23 bits per format as in 3.1; for an MS target dimension 4 and bit 56 =
   (S == 4); resolve: a single-sample descriptor of the resolve target.
7. **End-of-tile program for N attachments** (likely, to test): per
   attachment `02 00 (4 + 2k) 00` (r0 <- uniform with attachment k's tile
   offset) then `71 01 (k << 4) 41 00 74` (I = descriptor slot k), `08 01`
   at the end; uniforms at D + 0xd0 + 4 k (raise the `03` count from 8 to
   2 + N). For a resolve: the store from the resolve slot only (iOS: slot
   8 + i, mask `0x100`). K for 16-byte pixels and for the resolve: try K = 4
   first, then the uber's values (section 2).
8. **Background clear for N attachments**: our clear shader writes each
   attachment's clear value at its tile offset with the format's tile store
   (G10-TILE-STORES: `09 01 .. f2` 32-bit, `89 00 .. f0` 16-bit, integer
   clears as integers), clear colours per attachment from the render
   command.
9. Depth/stencil with MSAA: same ZLS words, planes S times larger
   (measured 2026-11-28, `gles-test msaazs` with `XD_DUMP_ZS`: each
   pixel's samples one after another, index = the single-sample place * S
   + sample; the stencil plane after every sample's depth at the next
   16 KiB)
   (per-sample storage); separate stencil: just the stencil address
   (256-byte aligned is fine).
10. New render-command fields: attachment count, per-attachment format,
    address, pitch/twiddle, tile offset, clear value, load/store; samples;
    resolve address.

### Mesa (`src/gallium/drivers/xdroid`)

1. Fragment launch word (`0x9050f | ...`): tile-buffer bits 19-21 and
   pixel size bits 32-35 from the framebuffer's P, samples bits 22-23 and
   bit 9 for MSAA.
2. `FS58`: `58 ~pairs 02 00`: `f3` one attachment, `c3` two, `00` four+
   (pairs `0c`, `30`, `c0`, `03`).
3. Tile stores per attachment with the offset and format of
   G10-TILE-STORES (integer outputs into halves for 8/16-bit, 32-bit
   registers for 32-bit formats); order 2, 1, 0, 3+ with the waits.
4. Vertex textures: vertex state program `03` uniforms, `17` image states,
   `13` samplers (same encodings), VDM vertex word = uniform chunks << 1 |
   ceil(ntex / 8) << 4 | ceil(nsamp / 4) << 9; the vertex sample with an
   explicit LOD (mode 2 from a zero uniform, or mode 6 with a zero
   register).
5. Instancing: VDM `INDEX_LIST` word 2/3 = instances - 1 (both forms);
   `gl_InstanceID` = the hardware instance index (no base).
6. Primitive restart: `0x50000000 | 0x20 | (state word & 0x7ffffdf)`,
   restart index, before the indexed draw; drop the CPU split.
7. Anisotropic sampler: log2(max aniso) at bits 20-22 (with linear
   filters).
8. Compressed formats (ES 3.0 ETC2/EAC; ASTC via extension): channels
   `0x58` ETC2 RGB8, `0x5b` EAC R11 unorm, `0x60` ASTC 4x4 LDR, type 0,
   twiddled; other variants (ETC2 RGBA8, punch-through, sRGB, RG11, signed)
   still need their codes (the format records of AGXMetalA11, as in
   G10-GLES3-FACTS section 1).
9. MSAA renderbuffers: the PBE/texture descriptors with dimension 4 and the
   sample-code bits; resolve by the end-of-tile store (kernel), no draw.

## 11. Open

- K (and R) of the end-of-tile `71` per format class and for the resolve:
  emulate the uber (needs `ae` in `g10emu.py`) or test on the phone.
  Settled in part, 2026-11-28: K was measured on the phone (2, 1 or 4 by
  lane size, section 2; Mesa `0094`, `0095`), for the resolve too. Still
  open: R's four values, how Apple's uber derives K, and a K for a
  32-bit float resolve (none of 0-15 works, Mesa `0106`). `ae` is not in
  the emulator.
- What `+0x150 + 24 i` (two 1.0 per attachment) is for.
  Still open on 2026-12-07.
- Consumers of the sample positions (record `+0x664`) and of the firmware
  command fields `+0x728`, `+0x3c`, `+0x86c` (not referenced by an
  immediate offset in the firmware).
  Settled in part, 2026-11-28: the positions go to `0x10018` and to the
  tiler's `0x10138`; iOS's own commands have the fields at `+0x728`,
  `+0x3c` and `+0x88c` (not `+0x86c`), and our kernel writes them (kernel
  patches 0057, 0059). What the firmware does with the command fields is
  still open.
- The exact tile-height rule (only 4 samples and 64 B pixels seen).
  Still open; the kernel reads show the same two cases and no other. The
  driver uses the rule of 3.2.
- The tiler's utile config for MSAA (built from a kernel object).
  Settled 2026-11-28: `0x10148` = `0x6002`, the 3D side's value ("Kernel
  reads", the tiler command).
- Bit 9 of the MSAA fragment launch word; bit 18 of the end-of-tile state
  word (multisample store) beyond what the two MSAA copies show.
  Still open on 2026-12-07. The driver sets bit 9 with samples and does
  not use bit 18.

## Kernel reads: iOS's own firmware 3D command (2026-11-28)

With the user's OK, kernel memory was read on the jailbroken iOS 16.1.1
for the first time without a panic. The two earlier panics (docs/GPU.md)
came from reading an unbacked address and from `kscan`'s partial reads,
which make `vm_map_copyin` clip atomic kernel-map entries.
`tools/ios-capture/kscan2.m` reads only whole leaf entries of the kernel
map, with the bounds `mach_vm_region_recurse` reports
(`tools/ios-capture/krecurse.c` lists them, reading nothing). It reads
only readable, fully resident entries of at most 16 MiB, and logs each one
before reading it. Two kernel tags (118, 129) gave the reading process a
bus error, presumably device memory, and are skipped. A full pass reads
about 1212 of 1595 entries (112 MiB) in a few minutes. The kernel image is
not a map entry (one `0xfffffff000000000` placeholder without access), so
the slide is still unknown.

The search marker was a render of an unusual size (72x40), so that
`tan(15deg)/72` and `tan(15deg)/40` sit side by side only in that
render's command. Every render adds two copies, `0x370` apart, to a ring
of commands in one kernel-tag-132 entry (`0x6c000` bytes; renders `0x900`
apart). The command holds tan(15)/W, tan(15)/H, tan(60)/W, tan(60)/H,
16 W, 16 H, then the utile config, the `0xffff8212`/`0x74044` program
pair, `0x88`, and the scissor and depth-bias table addresses.

Comparing the plain clear, a 4-sample clear (resolved) and a clear of
four RGBA32Uint targets (offsets from the tan(15)/W word):

| offset | plain | msaa4 | mrtu4 | reading |
| --- | --- | --- | --- | --- |
| `+0x20` | `0000a000` | `00006002` | `00006000` | `0x10008` utile config: 32x16 tiles at 4 samples or 64-byte pixels, samples code 2 (certain) |
| `+0x38c` | 4 | 8 | `0x10` | `0x11f70` = tile w x h x samples x pixel bytes / 2048 (certain; ours writes 0) |
| `+0x388` | `00040004` | `00040008` | `00040008` | the macrotile grid, one count doubling with the halved tile |
| `-0x0c` | 1 | 4 | 1 | the sample count, in the command header (certain) |
| `-0x04`, `+0xa8` | `0x50`, `0x14` | `0xa0`, `0x28` | `0xa0`, `0x28` | tile/region counts, doubling with the smaller tiles |
| `-0x08` | `00040004` | `00040008` | `00040008` | (as `+0x388`) |
| `-0xbc` | 0 | 0 | 1 | a flag set with several attachments |
| `+0x38` | `0x88` | other | `0x88` | `0x10018` replaced for MSAA (a sample-position word, likely) |

The entries are kept in `.cache/ios-kscan2/` (git-ignored: kernel memory).

### The tiler (TA) command, plain against 4 samples (2026-11-28)

Searched with PPP_SCREEN of the 72x40 render (`00270047`, `kscan2 ... 00270047`):
a ring of tiler commands `0x5c0` apart in another kernel-tag-132 entry
(`0x48000` bytes). The screen word is followed by TE_SCREEN `00001002` and
`0010100c` twice (the macrotile words), the same for both renders: **the
tiler keeps counting in 32x32 tiles** (as patch 0057 assumes). The
4-sample command's own block has **`0x10148` = `00006002`, the same as the
3D side's `0x10008`** (patch 0057's choice, Asahi's rule), followed by the
sample positions `eaa26e26`. A tiler word goes from `0x800` to `0x1000`,
which fits the doubled TE_TPC stride for 32x16 tiles (likely). Two words
whose meaning is open change too (`1` to `3`, `0xe` to `0xb`).

What was done with these reads (state on 2026-12-07): kernel patch 0057
(2026-11-28) writes the words of the first table for passes with the
client's tile programs, and with them its commands for the three renders
equal iOS's in every tile- and sample-dependent word. The tiler's sample
positions were first left 0; kernel patch 0059 (2026-11-28) writes them
to `0x10138`, after Skia's 4-sample atlas masks came out empty
(`docs/MESA-G10.md`; `gles-test mswedge`). The two tiler words marked
open are still open.
