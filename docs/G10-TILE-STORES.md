# A11 (G10) fragment tile stores and tile reads, every render-target format

**Status (2026-12-07):** this file is the reference for the fragment
shader's tile store (`09`) and tile read (`79`): every field, for every
render-target format and for several attachments. Sections 1 to 6 were
derived offline on 2026-11-28 from Apple's compiler for the A11, without
the phone. The section "Ours" compares x-droid's compiler with it. Since
then:

- **Confirmed in iOS's own pipelines** (2026-11-28): the fragment
  programs in the iOS captures have these stores, offsets and waits byte
  for byte (`docs/G10-CAPTURES-SET4.md` section 3.3).
- **Confirmed on the phone** (2026-11-28, kernel patch 0057, Mesa `0088`
  and `0091`-`0110`): the driver renders through these encodings. Its
  format table (`xd_rt.c`, Mesa `0092`) uses formats F 0, 1, 2, 4, 8, 10
  and 12, up to 8 attachments in a tile pixel of at most 64 bytes, the
  per-attachment waits and signals of section 2 in Apple's store order,
  tile reads for blending and framebuffer fetch (Mesa `0104`), and one
  store and read per sample with its own sample mask (Mesa `0109`,
  `0110`). With them dEQP-GLES3's fragment_out passes 520 of 520, and the
  whole list 44570 cases with no failure (`docs/MESA-G10.md`).
- **Nothing in sections 1 to 6 was found wrong.** What had to be measured
  on the phone lies outside the fragment program: the end-of-tile store's
  K per format (`docs/G10-CAPTURES-SET4.md` section 2; Mesa `0094`,
  `0095`). A multisampled 32-bit float target does not resolve correctly
  under any K (Mesa `0106`).
- **Not used by the driver, so still unconfirmed on the phone:** formats
  F 5, 6, 7 and 13 (snorm8, unorm16, snorm16, RGB9E5); F 1 for 565, 4444,
  5551 and XR targets (the driver packs those in the shader and stores
  bytes with F 4, Mesa `0039`, `0092`); the write mask as GL's colour mask
  (the driver masks through the blend code's tile read); Apple's coverage
  read `59` and the register sample-mask mode; Apple's integer clamps and
  fp16 saturation (ours leaves them out).
- **Still open:** the list under "Still open", with a note at each item.

Derived offline, 2026-11-28, from Apple's compiler for the A11
(`scripts/host/g10-compile.py`, `-arch applegpu_g10p`, iOS 16 pipeline
scripts). Nothing in sections 1 to 6 was run on the GPU when they were
written. Method: one Metal vertex
function and small fragment functions, compiled into render pipelines that
differ in one thing at a time (a colour attachment's pixel format, the
number of attachments, a `[[color(i)]]` input, write mask, sample count),
then the fragment programs' bytes compared.

`g10-compile.py` got three options for this (backward compatible; in the
repository since 2026-11-28, committed together with this file):
`--color-format I=NAME` (attachment I's MTLPixelFormat, name
without the prefix; gaps are `Invalid`), `--color-attr I:KEY=JSON` and
`--pipeline-attr KEY=JSON` (any key of `metal-pipelines-script(5)`, e.g.
`0:write_mask="Red Alpha"`, `raster_sample_count=4`). Example:

    python3 scripts/host/g10-compile.py t.metal frag --vertex vs -o out \
        --color-format 0=RGBA8Unorm --color-format 1=RGBA32Uint

"Certain" below = seen in Apple's output and consistent across every
variant compiled (about 110 pipelines); "likely" = an interpretation the
bytes support but no variant isolates; "open" = not determined.

Test shaders (all `V` = position + one float4 varying `col`):

```metal
fragment float4 f_f(V in [[stage_in]]) { return in.col; }
fragment half4  f_h(V in [[stage_in]]) { return half4(in.col); }
fragment uint4  f_u(V in [[stage_in]]) { return uint4(in.col * 255.0); }
fragment int4   f_i(V in [[stage_in]]) { return int4(in.col * 255.0 - 128.0); }
struct F4 { float4 a [[color(0)]]; float4 b [[color(1)]]; float4 c [[color(2)]]; float4 d [[color(3)]]; };
struct FM { float4 a [[color(0)]]; uint4 b [[color(1)]]; half4 c [[color(2)]]; float d [[color(3)]]; };
fragment float4 r0(V in [[stage_in]], float4 d [[color(0)]]) { return d * 0.5 + in.col; }
fragment F4 r4(V in [[stage_in]], float4 a [[color(0)]], uint4 b [[color(1)]],
               half4 c [[color(2)]], float d [[color(3)]]) { ... }
```

## 1. The instruction (st_tile `09`, tile read `79`), 8 bytes

Bytes b0..b7, bits of the little-endian 64-bit word in brackets.

| Field | Bits | Values | |
|---|---|---|---|
| opcode | b0 bits 0-6 [0-6] | `09` store; `79` read (bits 4-6 set) | certain |
| format bit 0 | b0 bit 7 [7] | so stores are `09`/`89`, reads `79`/`f9` | certain |
| format bits 1-2 | b1 bits 0-1 [8-9] | | certain |
| register | b1 bits 2-7 [10-15] | first register as a half index (r0 = 0, r0h = 1, r1 = 2, ...): `09 02` = r0, `09 22` = r4 (32-bit), `79 20` = r4l (16-bit) | certain for r0-r31 |
| ? | b2 bits 0-3 [16-19] | always 0 | open |
| byte offset bits 0-3 | b2 bits 4-7 [20-23] | offset in the tile pixel, bytes | certain |
| ? | b3 [24-31] | 0; bit 0 set when b7 is a register (MSAA loop, below) | likely |
| byte offset bits 4-5 | b4 bits 0-1 [32-33] | `01` = +16, `02` = +32, `03` = +48 | certain (b4 bits 2-7 open, always 0) |
| ? | b5 [40-47] | always 0 | open |
| format bit 3 | b6 bit 0 [48] | | certain |
| 32-bit registers | b6 bit 1 [49] | 1: one 32-bit register per component; 0: one 16-bit half per component | certain |
| ? | b6 bit 2 [50] | always 0 | open |
| read flag | b6 bit 3 [51] | 1 on every read (`fa`, `f8`, `fb`, `1a`), 0 on every store | certain (meaning likely just "load") |
| component mask | b6 bits 4-7 [52-55] | RGBA = bits 0-3; the enabled components are **packed** in consecutive registers | certain |
| sample mask | b7 [56-63] | `ff` all samples (every single-sample program and MSAA without per-sample shading); `01`/`02`/`04`/`08` one sample | certain |

The store and the read share every field; a read writes the registers the
store would read. The known single-target bytes fit: `09 02 00 00 00 00 f2
ff` = format 4 (unorm8), r0, offset 0, 32-bit, mask RGBA, all samples; the
`02` in byte 1 is the format, not part of the register (`09 12` = r2 is
half index 4 << 2 | 2; xd_pack's `index << 2 | 2` happens to encode format 4).

**Registers above r31: open.** The field is 6 bits. Apple's compiler kept
every tile store and read in r0-r31 even under heavy register pressure (8
attachments + depth: the depth output went to r32, `41 fe 00 27`, the
stores stayed at r0-r31; programs with 48 live float4 temporaries and 4
reads/stores: all tile registers <= r23). So the compiler must allocate
tile sources/destinations in r0-r31 (32-bit: even half index).
Still open on 2026-12-07: x-droid's compiler does exactly that (tile
stores and reads are kept out of the registers above r31), so nothing
higher was ever tried on the phone.

### Format (4 bits: b0.7 | b1[1:0] << 1 | b6.0 << 3), certain

| F | b0 / b1 low / b6 bit 0 | Metal formats (as render target) | register size |
|---|---|---|---|
| 0 | `09` / 0 / 0 | R8/RG8/RGBA8 Uint and Sint | 16-bit only |
| 1 | `89` / 0 / 0 | R16/RG16/RGBA16 Float, Uint, Sint; RGB10A2Uint; B5G6R5, ABGR4, A1BGR5, BGR5A1 Unorm; BGRA10_XR | 16-bit only |
| 2 | `09` / 1 / 0 | R32/RG32/RGBA32 Float, Uint, Sint | 32-bit only |
| 4 | `09` / 2 / 0 | R8/RG8/RGBA8/BGRA8 Unorm | 16 or 32 |
| 5 | `89` / 2 / 0 | RGBA8Snorm | 32 seen |
| 6 | `09` / 3 / 0 | RGBA16Unorm | 32 seen |
| 7 | `89` / 3 / 0 | RGBA16Snorm | 32 seen |
| 8 | `09` / 0 / 1 | RGB10A2Unorm | 16 or 32 |
| 10 | `09` / 1 / 1 | R8/RG8/RGBA8/BGRA8 Unorm_sRGB | 16 or 32 |
| 12 | `09` / 2 / 1 | RG11B10Float | 16 seen |
| 13 | `89` / 2 / 1 | RGB9E5Float | 16 seen |

3, 9, 11, 14, 15 never appeared. F is not the driver's tile code
(G10-GLES3-FACTS.md section 1): tile code 3 (unorm8) -> 4, +sRGB bit -> 10,
2 (snorm8) -> 5, 4/5 (sint8/uint8) -> 0, 7 (unorm16) -> 6, 6 (snorm16) -> 7,
8/9 (sint16/uint16), `0xc` (float16), `0xd`-`0x10` (565 etc.), `0x12`
(RGB10A2Uint) -> 1, `0xa`/`0xb` (sint32/uint32), `0x11` (float32) -> 2,
`0x13` -> 8, `0x14` -> 13, `0x15` -> 12.

BGRA vs RGBA: identical bytes (`09 02 ... f2 ff` for both; the swizzle is
the PBE's). sRGB: format 10 instead of 4, nothing else changes. The
conversion to unorm8/sRGB/RGB10A2 is the store's: Apple passes fp32 or fp16
registers directly (`09 02 .. f2` / `f0`, `09 01 .. f3` / `f1`, `09 00 ..
f3` / `f1`).

On the phone (2026-11-28): the driver's table (`xd_rt.c`, Mesa `0092`)
gives F 4 to the unorm8 formats, F 10 to their sRGB forms, F 0 to the
8-bit integer formats, F 1 to the 16-bit integer and float formats and
RGB10A2Uint, F 2 to the 32-bit formats, F 8 to RGB10A2 and BGR10A2 unorm
and F 12 to RG11B10Float, for passes that take the driver's own tile
programs (several attachments, multisampling, or a format the kernel's
programs do not store). dEQP-GLES3 passes with these. F 5, 6, 7 and 13
are not in the table, and the 565, 4444 and 5551 formats are packed by
the shader into bytes stored with F 4, so those rows are as derived here
and not confirmed on the phone.

### Single attachment, `[[color(0)]]`, every format GL ES 3.0 renders to

All from `f_f`/`f_u`/`f_i` (and `f_h` where noted); the store is preceded
by `48 00 c2 00`, `48 0c 00 00` and followed by `08 01` in every case.

| Format | Store | Code before the store (Apple) |
|---|---|---|
| RGBA8Unorm, BGRA8Unorm | `09 02 00 00 00 00 f2 ff` (f_h: `f0`) | none |
| R8Unorm / RG8Unorm | `... 12 ff` / `... 32 ff` | none |
| RGBA8Unorm_sRGB, BGRA8Unorm_sRGB | `09 01 00 00 00 00 f3 ff` (f_h: `f1`) | none |
| R8 / RG8 Unorm_sRGB | `09 01 .. 13 ff` / `33 ff` | none |
| RGB10A2Unorm | `09 00 00 00 00 00 f3 ff` (f_h: `f1`) | none |
| RGBA16Float | `89 00 00 00 00 00 f0 ff` | fp32: clamp + convert to halves (below); f_h: none |
| RG16Float / R16Float | `89 00 .. 30 ff` / `10 ff` | same |
| RGBA32Float / RG32Float / R32Float | `09 01 00 00 00 00 f2 ff` / `32 ff` / `12 ff` | none (f_h: widened to fp32 first) |
| RGBA8Uint / R8Uint | `09 00 00 00 00 00 f0 ff` / `10 ff` | min(x, 255), into halves |
| RGBA8Sint | `09 00 00 00 00 00 f0 ff` | clamp to [-128, 127], into halves |
| RGBA16Uint / RG16Uint | `89 00 00 00 00 00 f0 ff` / `30 ff` | min(x, 65535), into halves |
| RGBA16Sint / R16Sint | `89 00 .. f0 ff` / `10 ff` | clamp to [-32768, 32767], into halves |
| RGBA32Uint / Sint | `09 01 00 00 00 00 f2 ff` | none |
| RG32Uint / R32Uint / R32Sint | `09 01 .. 32 ff` / `12 ff` / `12 ff` | none |
| RGB10A2Uint | `89 00 00 00 00 00 f0 ff` | as RGBA16Uint (min 65535, halves; the tile holds four uint16) |
| RGBA8Snorm / RGBA16Unorm / RGBA16Snorm | `89 02 .. f2 ff` / `09 03 .. f2 ff` / `89 03 .. f2 ff` | none (not ES 3.0 renderable; for completeness) |
| RG11B10Float / RGB9E5Float | `09 02 .. 71 ff` / `89 02 .. 71 ff` | fp16 clamp + convert (no ES 3.0 need) |
| B5G6R5 / ABGR4 / A1BGR5 / BGR5A1 / BGRA10_XR | `89 00 .. 70 ff` (565) / `f0 ff` | fp16 clamp + convert: these tiles hold halves |

**fp32 -> 16-bit-float formats** (certain, disassembled): Apple does not
let the store convert fp32 for format 1 (raw 16-bit). Per component:

    d2 0e 00 00 80 7f        mov  r7, 0x7f800000
    d2 08 00 e0 7f c7        mov  r4, 0xc77fe000          (-65504.0)
    7e 32 80 8e 87 00        and  r6, r0, r7              (exponent)
    fa 43 80 88 24 80 88 00  fcmpsel gt  r8 = max(r0, r4)
    d2 0a 00 e0 7f 47        mov  r5, 0x477fe000          (+65504.0)
    7a 43 d0 8a 24 d0 8a 00  fcmpsel lt  r8 = min(r8, r5)
    1e 03 cc 8e 27 c0 d0 00  icmpsel eq  r0 = (r6 == r7) ? r0 : r8   (inf/NaN pass)
    8a 00 c0 00 04 20        fadd32 r0l, r0, -0           (to fp16)

i.e. finite values saturate to ±65504, inf/NaN pass through, then an fp16
convert. Raw formats need the register size to match: format 0 and 1 from
16-bit halves, format 2 from 32-bit registers (a half output into
RGBA32Float is widened first). Normalised, sRGB and RGB10A2 take either.

**Integer clamps** (certain that Apple emits them; likely not required by
the hardware): before an 8/16-bit integer store Apple saturates to the
format's range with `icmpsel` (ult/slt, sgt), then moves the 32-bit results
into consecutive halves (`16 04 c6 c6 00 c6 c6 00` and `7e .. 3f 80 30`
forms). GL ES 3.0 leaves out-of-range integer outputs undefined, so the
clamp is optional for us; the move into halves is not.
Confirmed on the phone 2026-11-28 (Mesa `0088`, `0092`): our programs
store 8- and 16-bit integer targets without the clamp, and 16-bit float
targets by a plain convert without the ±65504 saturation, and
dEQP-GLES3's fragment_out and fbo.color cases pass. What the hardware
does with a value outside the format's range was not looked at.

## 2. Several attachments

### One store per attachment, offset in the instruction (certain)

Each written attachment gets its own `09`; its tile byte offset is in the
offset field (b2 bits 4-7, b4 bits 0-1), exactly the driver's layout
(attachments in index order, each aligned to its component size; 8-bit
formats align 1). Observed:

| Pipeline (attachments 0, 1, 2, 3) | Stores in program order |
|---|---|
| 4 x RGBA8Unorm (F4) | `09 62 80 00 00 00 f2 ff` (r12, off 8), `09 42 40 ..` (r8, off 4), `09 22 00 ..` (r4, off 0), `09 02 c0 ..` (r0, off 12) |
| RGBA8Unorm, RGBA32Uint, RGBA16Float, R32Float (FM) | `89 40 40 00 01 00 f0 ff` (r8l, off 20), `09 21 40 00 00 00 f2 ff` (r4, off 4), `09 02 00 00 00 00 f2 ff` (r0, off 0), `09 51 c0 00 01 00 12 ff` (r10, off 28) |
| R8Unorm, RGBA8Unorm | att 1 `09 22 10 ..` (off 1), att 0 `09 02 00 .. 12 ff` |
| R8Unorm, RGBA16Float | att 1 `89 08 20 ..` (r1l, off 2) |
| R8Unorm, R32Float | att 1 `09 09 40 .. 12 ff` (r1, off 4) |
| RGBA32Float, RGBA8Unorm | att 1 `09 22 00 00 01 ..` (off 16) |
| 3 x RGBA32Float, RGBA8Unorm | att 2 `09 61 00 00 02` (32), att 1 `09 41 00 00 01` (16), att 0 `09 21 00 00 00` (0), att 3 `09 02 00 00 03` (48) |
| 8 x RGBA8Unorm | offsets 8, 4, 0, then 28, 24, 20, 16, 12 (b4 = 1 for 16-28) |
| only color(1) written, att 0 RGBA8 | `09 02 40 ..` (off 4) |
| att 0 Invalid, color(1) RGBA8 | `09 02 00 ..` (off 0: an Invalid attachment takes no space) |
| RGBA32Float x2 + color(7) RGBA8 | `09 02 00 00 02 ..` (off 32) |

A pipeline over 64 bytes per pixel (e.g. 4 x RGBA32Float + one more) makes
Apple's compiler crash (SIGSEGV), so Metal on the A11 stops at 64 bytes
and offsets up to 48 + alignment are all we need (b4 bits 0-1 suffice;
whether b4 has more offset bits for the driver's >64-byte spill is open).
Still open on 2026-12-07. An iOS capture with exactly 64 bytes (four
RGBA32Uint) has offsets 0, 16, 32 and 48
(`docs/G10-CAPTURES-SET4.md` section 4). Our driver refuses a layout over
64 bytes and clears colour buffers that do not fit on the CPU (Mesa
`0092`, `0104`).

The offsets are confirmed on the phone (2026-11-28, Mesa `0092`): the
driver lays the tile pixel out by the same rule and renders into up to 8
attachments of mixed formats.

### Pixel ordering waits per attachment (certain for what Apple emits)

`wait_pix` = `48 MM 00 00`, `signal_pix` = `58 MM 00 00`; MM is a bit mask
of four 2-bit pairs. Every program first has `48 00 c2 00` (byte 2 `c2`,
meaning open) before its first tile access or discard. Then:

| Attachment | pair (MM bits) | read waits | store waits (no read before) | store waits (after a read) | signal after a store |
|---|---|---|---|---|---|
| 0 | `0c` | `08` | `0c` | `04` | `58 0c` |
| 1 | `30` | `20` | `30` | `10` | `58 30` |
| 2 | `c0` | `80` | `c0` | `40` | `58 c0` |
| 3, 4, 5, 6, 7 | `03` | `02` | `03` | `01` | (never seen; they come last) |

- The high bit of a pair orders reads, the low bit writes; a store that was
  not preceded by a read of the same attachment waits for both.
- Bit 0 is shared with discard and depth output: they wait `48 01`.
  With no attachment >= 3 Apple signals `58 01` right after the `c1`
  discard (disc2: `48 01, c1 fe 20 23, 58 01`); with an attachment >= 3
  it does not signal, and that attachment's store waits only `02`
  (disc4, dep4, f8z). Single target: `48 01, c1, 58 01, ..., 48 0c, 09`.
- After every store except the program's last, Apple signals the pair
  (`58 c0`, `58 30`, `58 0c`); the last store is followed by `08 01`.
  Reads are never followed by a signal.
- Store order: always attachment 2, 1, 0, then 3 (and 7, 6, 5, 4, 3 when
  more): descending pair bits. All of 3-7 follow one `48 03` with no
  signals between them (8 x RGBA8: `48 03, 09 82 c0 00 01 ..` (7), `09 62
  80 00 01` (6), `09 42 40 00 01` (5), `09 22 00 00 01` (4), `09 02 c0 00
  00` (3), `08 01`). Whether another order works is open (likely yes, as
  long as each store has its waits).
  On the phone (2026-11-28, Mesa `0088`, `0092`) our programs store in
  this same order with these waits, so the order question is still open.
  One difference does run (independent blending on several attachments,
  Mesa `0092`, `0103`): ours reads all blended attachments first, in index
  order, and then stores, where Apple reads and stores attachment 2
  before it reads the others ("Ours" below).
- Single attachment i alone: the same pair: color(0) `48 0c`, color(1)
  `48 30`, color(2) `48 c0`, color(3..7) `48 03`. The pair depends on the
  attachment index, not on the offset.

4 x RGBA8 tail, verbatim:

    48 00 c2 00 | 48 c0 00 00 | 09 62 80 00 00 00 f2 ff | 58 c0 00 00
    48 30 00 00 | 09 42 40 00 00 00 f2 ff | 58 30 00 00
    48 0c 00 00 | 09 22 00 00 00 00 f2 ff | 58 0c 00 00
    48 03 00 00 | 09 02 c0 00 00 00 f2 ff | 08 01

The registers need not be the attachment's own: Apple first moves each
output into a 4-register group (`4a .. .. .. 04 10` moves) so each store's
components are consecutive.

## 3. Tile reads (`[[color(i)]]` inputs, programmable blending)

Same fields as the store; the read writes the registers in the store's
layout. Seen (each followed later by the attachment's store):

| Input | Read |
|---|---|
| float4 from RGBA8Unorm | `48 08`, `79 02 00 00 00 00 fa ff` (r0-r3 fp32) |
| float4 from RGBA32Float | `79 01 00 00 00 00 fa ff` |
| float4 from RGBA16Float | `f9 38 00 00 00 00 f8 ff` (halves into r7l..r8h, then widened) |
| float4 from RGB10A2Unorm | `79 00 00 00 00 00 fb ff` |
| float4 from RGBA8Unorm_sRGB | `79 01 00 00 00 00 fb ff` (decode in the read) |
| float from R8Unorm / float2 RG32Float | `79 02 .. 1a ff` / `79 01 .. 3a ff` |
| half4 from RGBA8Unorm / RGBA16Float | `79 02 .. f8 ff` / `f9 00 .. f8 ff` |
| uint4 RGBA8Uint, int4 RGBA8Sint | `79 20 00 00 00 00 f8 ff` (halves r4l..r5h, then zero/sign extended) |
| uint4 RGBA16Uint, int4 RGBA16Sint | `f9 20 00 00 00 00 f8 ff` |
| uint4 RGB10A2Uint | `f9 00 .. f8 ff` (four uint16) |
| uint4/int4 RGBA32 | `79 01 00 00 00 00 fa ff` |
| uint R32Uint | `79 09 .. 1a ff` (r1) |
| color(1) RGBA8 after RGBA8 | `48 20`, `79 2a 40 00 00 00 fa ff` (r5, off 4) |
| color(1) RGBA8 after RGBA32Float | `79 2a 00 00 01 00 fa ff` (off 16) |
| color(1) RGBA16Float after R8 | `f9 38 20 00 00 00 f8 ff` (off 2) |
| color(5) RGBA8, 6 x RGBA8 | `48 02`, `79 4a 40 00 01 00 fa ff` (off 20); store waits `48 01` |

All four of FM's attachments read and written (r4):

    48 00 c2 00 | 48 80 00 00 | f9 98 40 00 01 00 f8 ff     att 2 RGBA16Float, off 20
    48 20 00 00 | 79 01 40 00 00 00 fa ff                    att 1 RGBA32Uint,  off 4
    48 08 00 00 | 79 6a 00 00 00 00 fa ff                    att 0 RGBA8Unorm,  off 0
    48 02 00 00 | 79 61 c0 00 01 00 1a ff                    att 3 R32Float,    off 28
    ... arithmetic ...
    48 40 00 00 | 89 88 40 00 01 00 f0 ff | 58 c0 00 00
    48 10 00 00 | 09 21 40 00 00 00 f2 ff | 58 30 00 00
    48 04 00 00 | 09 02 00 00 00 00 f2 ff | 58 0c 00 00
    48 01 00 00 | 09 41 c0 00 01 00 12 ff | 08 01

Fixed-function blending (`blending_enabled` with SourceAlpha /
OneMinusSourceAlpha) compiles to the same thing: a tile read of the
attachment (`48 08`, `79 22 .. fa ff`; RGBA16Float: halves, `f9 18 .. f8`),
the blend arithmetic, `48 04`, the store. Blending on attachment 1 of 2:
`48 20`, `79 22 40 ..`, ..., `48 10`, `09 22 40 ..`, `58 30`, `48 0c`, att 0's
store. (A pipeline with blending enabled but One/Zero factors only changes
the first varying read's long-form byte from `10` to `14`; open why.)

## 4. Other pipeline state that reaches the store

- **Write mask** (certain): the mask field = the attachment's write mask,
  the stored components packed: `Red Alpha` -> `09 02 .. 92 ff` from r0 = R,
  r1 = A; `Red Green Blue` -> `72 ff`; RGBA32Float `Green` -> `09 01 .. 22
  ff` from r0. `None`: no store and no wait at all. That GL's colour mask
  per channel works the same way on the GPU (the other components keep
  their tile contents) is likely, not checked.
  Still not checked on 2026-12-07: the driver applies GL's colour mask in
  the blend code (a tile read, then a store of all the format's
  components, Mesa `0030`, `0092`). On the phone the mask field only
  selects the components the format has (`12` for R8, `32` for RG8) and
  those the program wrote. A colour mask of 0 on an integer target drops
  the store, as Apple's `None` (Mesa `0103`).
- **MSAA, per-pixel shading** (`raster_sample_count=4`, no sample input):
  bytes identical to 1 sample (`.. f2 ff`): b7 `ff` broadcasts to the
  covered samples (certain).
  Confirmed in iOS's captured multisampled pass
  (`docs/G10-CAPTURES-SET4.md` section 5.1) and on the phone (2026-11-28,
  Mesa `0092`: 2 and 4 samples, the multisample cases 32 of 32).
- **Per-sample shading** (`[[sample_id]]`): the program computes all four
  samples and stores each with its own mask: `09 62 .. f2 01`, `09 42 ..
  f2 02`, `09 22 .. f2 04`, `09 02 .. f2 08`, after one `48 0c` (certain).
  Reads likewise (`79 .. fa 01` ... `fa 08`).
- **MSAA with a tile read but no sample_id**: Apple loops over the samples
  with b3 = `01` and b7 = `02`, `04`, `03`, `05` (`79 52 00 01 00 00 fa
  02`, `09 4a 00 01 00 00 f2 02`), after a `59 10 00 00 00 00 12 0f`
  (open: likely reads the coverage mask into r2l). Likely b3 bit 0 = "the
  sample mask is in the 16-bit register b7" (b7 = r1l, r2l, r1h, r2h, which
  the loop computes). Mesa (`0109`/`0110`) does without the coverage
  read: multisampled blending reads, blends and stores each sample with
  its immediate mask (`79 .. fa 01`, `09 .. f2 01`, ...); the store keeps
  to the covered samples (multisample.fbo_4_samples' common edges under
  additive blending pass, 2026-11-28).
- **`[[sample_mask]]` output, alpha-to-coverage**: not in the store; they
  use the discard form `48 01, c1 fe RR 23, 58 01` with the mask register.
  Ours does not use that form for them: sample coverage and alpha to
  coverage leave out or keep single samples in the per-sample stores
  (Mesa `0110`, on the phone 2026-11-28). A `c1` mask that keeps only
  some of a pixel's samples is not tried on the phone.
- **Depth output with several attachments**: `48 01, 41 fe RR 23, 08 00`,
  then the stores (att 3's wait reduced to `02`); with 8 attachments +
  depth the `08 00` was absent (f8z). What `08 00` does is open
  (G10-ISA.md: seen between vertex outputs).

## 5. Notes for our tools (not changed)

These are the notes of the first write-up. The same day (2026-11-28) the
tools were changed, as "Ours" below says: `g10isa.py`'s `g10_len` knows
`79`/`f9` and `59`, `g10emu.py` runs `09`/`89`/`79`/`f9` with format,
offset and mask, and Mesa's `xd_pack.c` packs every field of section 6
(Mesa `0088`; the sample mask since `0109`). The first point held until
2026-12-07: `g10dis.py` now prints `89` as "st_tile" and `79`/`f9` as
"ld_tile", with raw operand bytes.

- `tools/re/g10dis.py` names `89` "ld_tile": it is st_tile with format bit
  0 set (16-bit raw, snorm, RGB9E5). The tile read is `79`/`f9`;
  `tools/re/g10isa.py`'s `g10_len` does not know `79`/`f9` (8 bytes) nor
  `59` (8 bytes, MSAA), so splitting stops at the first read.
- `tools/re/g10emu.py` (op `09`) takes the register as `(w0 >> 10) & 0x3f`
  (correct) but ignores format, offset and sample mask, and does not
  handle `89`/`79`/`f9`.
- xd_pack.c `XD_OP_ST_TILE` / `XD_OP_LD_TILE` encode format 4 (unorm8) at
  offset 0 only; the `| 2` they add is format bits 1-2.

## 6. Encoding summary

    word = op | F0 << 7 | F12 << 8 | reg << 10 | (off & 15) << 20
         | (off >> 4) << 32 | F3 << 48 | size32 << 49 | load << 51
         | mask << 52 | smask << 56

| Field | Bits | Encode |
|---|---|---|
| op | 0-6 | `0x09` store, `0x79` read |
| F (format) | 7 (F bit 0), 8-9 (F bits 1-2), 48 (F bit 3) | table below |
| reg | 10-15 | half index of the first register, r0-r31 only (32-bit: even) |
| off | 20-23 (bits 0-3), 32-33 (bits 4-5) | attachment's byte offset in the tile pixel (driver layout: index order, aligned to component size, max 64 bytes) |
| size32 | 49 | 1 = 32-bit registers, 0 = 16-bit halves |
| load | 51 | 1 on reads, 0 on stores |
| mask | 52-55 | components written/read (write mask), packed registers |
| smask | 56-63 | `0xff` (all samples); `1 << s` for per-sample code |
| others | 16-19, 24-31, 34-47, 50 | 0 |

| GL ES 3.0 colour format | F | registers | shader-side work before the store |
|---|---|---|---|
| RGBA8, RGB8 (as RGBA8), RG8, R8, (BGRA8) | 4 | fp32 or fp16 | none |
| SRGB8_ALPHA8 | 10 | fp32 or fp16 | none (the store encodes, the read decodes) |
| RGB10_A2 | 8 | fp32 or fp16 | none |
| RGBA16F, RG16F, R16F; RGB565, RGBA4, RGB5_A1 (their tiles hold halves) | 1 | 16-bit | fp32 -> fp16 with ±65504 saturation (inf/NaN kept), unless already mediump |
| RGBA32F, RG32F, R32F | 2 | 32-bit | none |
| RGBA8UI/I, RG8UI/I, R8UI/I | 0 | 16-bit | low 16 bits of each value into halves (Apple also clamps to the range) |
| RGBA16UI/I, RG16UI/I, R16UI/I, RGB10_A2UI | 1 | 16-bit | same |
| RGBA32UI/I, RG32UI/I, R32UI/I | 2 | 32-bit | none |

Tail per attachment i (pair P = `0c`, `30`, `c0` for i = 0, 1, 2; `03`
for i >= 3): `48 00 c2 00` once, then per attachment `48 P` (or `48
P & 0x55` if it was read earlier, the read itself waiting `48 P & 0xaa`),
the store, and `58 P` unless it is the last store; Apple's order: 2, 1, 0,
then 3-7 under one `48 03`.

Note (2026-12-07): this summary is what the driver uses on the phone,
with two differences. RGB565, RGBA4 and RGB5_A1 targets are not stored
with F 1: the shader packs them and stores bytes with F 4 (Mesa `0039`,
`0092`). And a `58` is emitted only when another wait follows the store
("Ours" below). RG11B10F, which the table leaves out, is stored with F 12
from halves.

## Still open

- Encoding of registers above r31 for tile stores/reads (Apple never used
  them; constrain allocation instead).
- b2 bits 0-3, b5, b6 bit 2, b4 bits 2-7; formats 3, 9, 11, 14, 15.
- Whether the stores must be in Apple's 2, 1, 0, 3 order, and whether the
  `58` signals are needed when no later fragment touches the attachment
  (keep them).
- `48 00 c2 00`'s byte 2; the `08 00` after a depth output with MRT;
  `59` (MSAA coverage read) and the register sample-mask mode (b3 bit 0).
- Whether a raw-16 store from 32-bit registers (or an fp32 source with an
  integer format) is legal on the GPU: Apple never emits it.
- All of this is static; nothing was checked on the phone.

State of this list on 2026-12-07:

- The last point no longer holds: the stores, reads, offsets, waits and
  sample masks run on the phone since 2026-11-28 (the status at the top).
- Registers above r31: still open; our compiler keeps tile accesses in
  r0-r31.
- The unnamed bits and formats 3, 9, 11, 14, 15: still open. Ours writes
  0 in those bits.
- Store order and signals: ours follows Apple's order and Apple's signal
  rule (a `58` only when another wait follows, "Ours" below), so neither
  question was tried the other way.
- `48 00 c2 00`'s byte 2 and the `08 00` after a depth output: still
  open; ours emits both as Apple does. `59` and the register sample-mask
  mode: still open and not needed, since Mesa `0109`/`0110` give every
  sample's read and store an immediate mask.
- A raw-16 store from 32-bit registers: still open; ours never emits it
  either.

## Ours (x-droid's compiler, 2026-11-28)

What the compiler does with `xd_binary.rt_count` > 0 (xd_isel.c
`emit_rt_tail`, `select_rt_read`, `rt_convert`; xd_pack.c `pack_tile`
encodes section 6; rt_count 0 keeps the single RGBA8 tail byte for byte:
all 58 `g10gfx.py` pipelines PASS and their 116 programs are unchanged):

- one store per attachment written, mask = the components the format has
  that the program wrote (unwritten ones keep the tile's contents; GL
  leaves them undefined), registers anywhere in r0-r31, stored in place
  when already consecutive in one vector (a varying read whole), else
  moved into a new vector;
- F 2: 32-bit registers (fp16 values widened, 16-bit integers extended);
  F 0/1/12/13: halves (fp32 -> fp16 by convert, without Apple's +-65504
  saturation; integers their low half, F 0 also `& 0xff`, as Apple's sint8
  store does; no range clamp); other formats fp32 or fp16 as the values
  are;
- tail: `48 00 c2 00` once (or before the first read), discard / depth,
  then 2, 1, 0, 7..3 with the waits of section 2. Two rules found while
  comparing that the sections above did not have: a store's `58` signal is
  emitted only when another wait follows it (Apple's r3d: attachment 3 read
  and a discard leave attachment 3's store no wait, and attachment 0's
  store no `58 0c`), and after a depth output with an attachment >= 3
  stored Apple emits `08 00` (not `58 01`) in every case tried (4, 5 and
  8 attachments; section 4's f8z without it was not reproduced: 8 x RGBA8
  + depth here has the `08 00`);
- reads: one `79` per attachment, all its components, 16-bit formats into
  halves, then converted to what the program asked for. New: Apple's 8-bit
  integer reads keep only the low byte (`& 0xff`, or `<< 24` then `>> 24`
  for sint8): ours do the same;
- reads in a group (3-7) wait `48 02` once (Apple, two of them read: one
  wait, both reads after it).

Comparison: GLSL through glslang and `xd_compile --stage frag --rt
I=F,OFF,COMPS,INT [--blend I[:MASK]] [--fetch I:MASK]` against the same
pipeline from Apple's compiler (`--color-format`), tile stores, reads,
`48`/`58`/`c1`/`41`/`08 00`/`08 01` in program order, 54 cases. Results:

| Cases | Result |
|---|---|
| single attachment: BGRA8 default path, RGBA8, R8, RG8, sRGB, RGB10A2, RGBA32F, R32F; 2 x RGBA8; color(1) alone; R8 + RGBA8 (offset 1); half4 into RGBA32F | byte-identical, registers too |
| RGBA16F, RG16F, RGBA8UI, RGBA16I, RGBA32UI; 4 and 8 x RGBA8; FM (RGBA8, RGBA32UI, RGBA16F, R32F, half and float sources); RGBA8UI + RGBA16I + RG32UI; discard with 2 and 4 attachments; depth with 4; a loop (r0 reserved: stores and reads from r1 up, as Apple's r5) | identical except the register field (and `c1`/`41`'s register) |
| reads (nir_lower_blend, and colour mask only): RGBA8 default path and rt path, RGBA16F, RGBA32F, sRGB, RGB10A2, R8, RGBA8/16/32UI, RGBA8/16I, color(1) of 2, color(3) of 4 with discard, color(3) and color(4) of 5, three of FM read | identical except registers (the default path's `79 02 .. fa ff` / `09 02 .. f2 ff` from r0 byte-identical) |
| FM with all four read and blended | same instructions and waits; order differs: ours reads 0, 1, 2, 3 then stores 2, 1, 0, 3; Apple reads 2, stores 2, then reads 1, 0, 3 |
| discard + depth with 4 attachments | ours keeps the existing discard form before a depth output (`c1 fe RR 23`, then `48 01, 41, 08 00`); Apple uses `c1 RR 02 20` there; the stores and waits are identical |
| RGBA8 attachment written as .xy only | ours mask 3 (`.. 32 ff`), Apple (float2 return) stores all four |

Values: `tools/re/g10emu.py` now runs `09`/`89`/`79`/`f9` with format,
offset and mask (reads return made-up tile contents, the same for both),
and `tools/re/g10gfx.py --mrt` runs 12 of the cases (vertex + fragment,
every attachment's stored registers compared with Apple's): 12 PASS. In
the scratch comparison every store-only and colour-mask case gives equal
values, except negative values into RGBA16I: Apple's code saturates and
moves into halves (`16 04 c4 c4 ..`) and the emulator gets 0xfe00 there
for every negative input (ours: the value's low half); the emulator's,
not checked further. `tools/re/g10isa.py`'s `g10_len` knows `79`/`f9` and
`59` (8 bytes).

Not done / open: Apple's integer clamps and fp16 saturation (GL leaves
the results undefined); registers above r31 for tile accesses (kept out:
ST_TILE/LD_TILE are not high_ok); MSAA sample masks (b7 always `ff`);
nothing run on the GPU.

Since then (2026-11-28, later the same day; state on 2026-12-07):

- **Run on the GPU.** Mesa `0088` is this compiler work. With kernel
  patch 0057 and Mesa `0091`-`0095` the driver renders into up to 8
  attachments of every ES 3.0 format through these stores and reads.
  The first full dEQP-GLES3 run on that kernel had 1981 failures and 162
  crashes. The fixes that followed (`docs/MESA-G10.md`, "On the GPU")
  changed no field of sections 1 to 6. One was in this code: the store's
  in-place check read the size of a constant component and crashed (Mesa
  `0093`).
- **Sample masks** are done: with `rt_per_sample` every colour store and
  tile read is one sample's, b7 = 1 << sample (Mesa `0109`), used for
  multisampled blending, sample coverage and alpha to coverage (Mesa
  `0110`).
- **Background programs:** the same stores without any `48`/`58`
  (`rt_nowait`), as Apple's background programs have none (Mesa `0091`).
  The driver's clear and load programs are compiled this way.
- **A colour mask of 0 on an integer target** drops the attachment's
  store (Mesa `0103`); outputs past the pass's attachments are dropped
  too (Mesa `0095`).
- **Framebuffer fetch** uses the same tile read for every colour buffer
  (Mesa `0104`).
- Still not done: Apple's integer clamps and fp16 saturation, and
  registers above r31 for tile accesses.
